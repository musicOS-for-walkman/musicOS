/*
 * touch60.c - musicOS touch delivery module for Sony NW-ZX300A / NW-WM1A
 *
 * The stock Sony/ICX touch drivers add three delivery quirks that sit between
 * the touch IC and the player:
 *
 *   1. IGNORE_PERIOD: the first frame after a >= 30 ms gap is dropped, so
 *      every gesture loses its touch-down frame.
 *   2. synaptics_icx (WM1A) decimates: valid_num = ignore_num = 3 reports only
 *      3 of every 4 frames (75%), so the effective position rate is 0.75x the
 *      IC rate.
 *   3. NOTIFY_RELEASE: a 30 ms delayed work synthesises a release only when no
 *      release frame arrives (watchdog, not a normal-path delay).
 *
 * This module keeps the IC protocol and power handling but removes (1) and
 * (2), and reports releases straight from the frame.  It also replaces the
 * EINT path with a fixed-period poll ("poll_ms" > 0): EINT is the default
 * (WM1A needed the layout fix + a first read to release the IC's INT); the
 * poll remains as a fallback.  Frame reads use the stock
 * non-DMA path (mt_i2c_master_send/recv, short transfers) because the MTK
 * i2c driver rejects plain reads longer than 8 bytes.
 *
 * CAUTION: this module replaces the built-in driver.  The built-in driver's
 * remove() destroys its static workqueue without clearing the pointer, so a
 * later rebind would use a freed workqueue.  The only safe rollback is
 * "rmmod touch60 && reboot" (or reload this module).
 *
 * Derived from drivers/input/touchscreen/himax_hx8526_icx.c and
 * drivers/input/touchscreen/synaptics_icx.c, Copyright 2015-2017 Sony
 * Corporation, GPL-2.0.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/string.h>
#include <linux/dma-mapping.h>
#include <linux/earlysuspend.h>

#include <linux/input/ts_icx.h>
#include <linux/input/himax_hx8526_icx.h>
#include <linux/input/synaptics_icx.h>

#include <mach/eint.h>
#include <mach/mt_gpio.h>

#define TOUCH60_I2C_TIMING	400
#define TOUCH60_KEEPALIVE_MS	500

#define TOUCH60_VARIANT_HIMAX		0
#define TOUCH60_VARIANT_SYNAPTICS	1

/* Himax HX8526 register/command constants (see himax_hx8526_icx.c). */
#define HX_IDLE_MODE_ENABLE	0x5F
#define HX_IDLE_MODE_DISABLE	0x57
#define HX_FINGER_SIZE		480	/* 120 * 4, as the stock driver */
#define HX_ESD_SUM		0x08
#define HX_MULTI_NUM_MAX	10
#define HX_MULTI_NUM_LIMIT	5

/* Synaptics ICX constants (see synaptics_icx.c). */
#define SYN_MULTI_NUM		5
#define SYN_W_COEF		30
#define SYN_W_MAX		(15 * SYN_W_COEF)
#define SYN_DEVICE_FAILURE	0x03
#define SYN_STATUS_MASK		0x0F

struct syn_xyzw {
	u8 xh;
	u8 yh;
	u8 xyl;
	u8 w;
	u8 z;
};

struct syn_reg {
	u8 dev_stat;
	u8 int_stat;
	u8 finger[2];
	struct syn_xyzw xyzw[SYN_MULTI_NUM];
	u8 gest0;
	u8 gest1;
};

struct touch60 {
	struct i2c_client *client;
	struct input_dev *input;
	struct ts_icx_platform_data *pdata;
	struct workqueue_struct *wq;
	struct work_struct frame_work;
	struct delayed_work keepalive_work;
	struct hrtimer poll_timer;
	struct mutex lock;
	struct early_suspend es;

	int variant;
	int rot180;
	int poll_ms;

	int suspended;
	int down;
	int sleep_state;
	int layout;		/* 0 = OSS layout, 1 = WM1A layout (extra word) */
	unsigned int xrst_gpio;
	unsigned int irqflags;
	int max_x;
	int max_y;
	unsigned int eint_count;
	unsigned int frame_count;

	u8 buf[64];
	dma_addr_t buf_phys;
	void *buf_virt;
	int read_errors;

	/* Himax frame geometry, read from the IC at init. */
	u8 frame_num;		/* points the IC puts in a frame */
	u8 report_num;		/* points we report (<= HX_MULTI_NUM_LIMIT) */
	u32 coord_size;
	u32 finger_size;
	u32 finger_off;
	u32 id_off;
	u32 all_data_size;
};

static int poll_ms;
module_param(poll_ms, int, 0444);
MODULE_PARM_DESC(poll_ms, "Poll the touch IC every N ms; 0 = EINT (default). Use 16 as a fallback if EINT misbehaves");

static int rot180 = -1;
module_param(rot180, int, 0444);
MODULE_PARM_DESC(rot180, "Invert X/Y (auto per IC if negative)");

/* The running WM1A kernel's ts_icx_platform_data layout differs from the
 * OSS header this module was built against (one extra 4-byte field before
 * min_x), so pdata->max_x/max_y are not trustworthy on that kernel.  Pass
 * the raw touch maxima explicitly; 0 keeps the pdata value. */
static int max_x;
module_param(max_x, int, 0444);
MODULE_PARM_DESC(max_x, "Raw touch X maximum (0 = from platform data)");

static int max_y;
module_param(max_y, int, 0444);
MODULE_PARM_DESC(max_y, "Raw touch Y maximum (0 = from platform data)");

static int reset_on_probe = 1;
module_param(reset_on_probe, int, 0444);
MODULE_PARM_DESC(reset_on_probe, "Reset and wake the IC at probe (default 1)");

static int debug;
module_param(debug, int, 0444);
MODULE_PARM_DESC(debug, "Log EINT/frame activity");

/* Override the EINT trigger flags (EINTF_TRIGGER_FALLING = 2).  0 keeps
 * pdata->irqflags.  The running WM1A kernel's ts_icx_platform_data layout
 * differs from the OSS header, so the pdata value is suspect. */
static int eint_flags;
module_param(eint_flags, int, 0444);
MODULE_PARM_DESC(eint_flags, "Override EINT trigger flags (0 = pdata/auto)");

static int xrst_gpio = -1;
module_param(xrst_gpio, int, 0444);
MODULE_PARM_DESC(xrst_gpio, "Override touch reset GPIO (-1 = pdata/auto)");

static struct touch60 *g_touch60;

static ktime_t touch60_ms_to_ktime(unsigned int ms)
{
	return ktime_set(0, (u64)ms * NSEC_PER_MSEC);
}

/*
 * The running WM1A kernel's ts_icx_platform_data has one extra 4-byte field
 * between flags and xrst_gpio; the OSS header does not.  Reading the OSS
 * offsets on that kernel yields irqflags=5 (rising!) and xrst_gpio=0, so the
 * EINT never fires and the reset would hit the wrong GPIO.  Detect the layout
 * by locating the init function pointer: 10th word (OSS) vs 11th (WM1A).
 */
static int touch60_pdata_layout(struct touch60 *t)
{
	const u32 *w = (const u32 *)t->pdata;
	int i;

	for (i = 8; i < 12; i++)
		if (w[i] >= 0xc0000000u && w[i] < 0xc2000000u)
			return i >= 11 ? 1 : 0;
	/* No init pointer: the WM1A board's XRST is GPIO239, at word 2. */
	return w[2] == 239 ? 1 : 0;
}

static u32 touch60_pdata_word(const struct touch60 *t, int oss_idx)
{
	const u32 *w = (const u32 *)t->pdata;

	return w[oss_idx + t->layout];
}

/* ------------------------------------------------------------------ */
/* I2C helpers                                                        */
/* ------------------------------------------------------------------ */

static int touch60_i2c_write(struct touch60 *t, const u8 *data, int len)
{
	struct i2c_msg msg;

	msg.addr = t->client->addr;
	msg.flags = 0;
	msg.len = len;
	msg.buf = (u8 *)data;
	msg.ext_flag = 0;
	msg.timing = TOUCH60_I2C_TIMING;

	return i2c_transfer(t->client->adapter, &msg, 1);
}

/* The MTK i2c driver rejects plain (non-WRRD) reads longer than 8 bytes.
 * The stock driver therefore always reads frames through a DMA-coherent
 * buffer with I2C_DMA_FLAG; do the same for the frame reads. */
static int touch60_i2c_read_dma(struct touch60 *t, u8 cmd, u8 *buf, int len)
{
	struct i2c_msg msg[2];
	int ret;

	msg[0].addr = t->client->addr;
	msg[0].flags = 0;
	msg[0].len = 1;
	msg[0].buf = &cmd;
	msg[0].ext_flag = 0;
	msg[0].timing = TOUCH60_I2C_TIMING;

	msg[1].addr = t->client->addr;
	msg[1].flags = I2C_M_RD;
	msg[1].len = len;
	msg[1].buf = (u8 *)t->buf_phys;
	msg[1].ext_flag = I2C_DMA_FLAG;
	msg[1].timing = TOUCH60_I2C_TIMING;

	ret = i2c_transfer(t->client->adapter, msg, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;

	memcpy(buf, t->buf_virt, len);
	return 0;
}

static int touch60_i2c_read(struct touch60 *t, u8 cmd, u8 *buf, int len)
{
	struct i2c_msg msg[2];
	int ret;

	if (len > 8)
		return touch60_i2c_read_dma(t, cmd, buf, len);

	msg[0].addr = t->client->addr;
	msg[0].flags = 0;
	msg[0].len = 1;
	msg[0].buf = &cmd;
	msg[0].ext_flag = 0;
	msg[0].timing = TOUCH60_I2C_TIMING;

	msg[1].addr = t->client->addr;
	msg[1].flags = I2C_M_RD;
	msg[1].len = len;
	msg[1].buf = buf;
	msg[1].ext_flag = 0;
	msg[1].timing = TOUCH60_I2C_TIMING;

	ret = i2c_transfer(t->client->adapter, msg, 2);
	if (ret == 2)
		return 0;
	return ret < 0 ? ret : -EIO;
}

/* ------------------------------------------------------------------ */
/* Himax HX8526                                                       */
/* ------------------------------------------------------------------ */

static int hx_write1(struct touch60 *t, u8 a)
{
	return touch60_i2c_write(t, &a, 1);
}

static void hx_reset(struct touch60 *t)
{
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ZERO);
	msleep(20);
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ONE);
	msleep(20);
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ZERO);
	msleep(20);
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ONE);
	msleep(20);
}

static int hx_sleep_in(struct touch60 *t)
{
	int ret;

	if (t->sleep_state)
		return 0;

	ret = hx_write1(t, 0x82);	/* sensing off */
	if (ret < 0)
		return ret;
	msleep(50);
	ret = hx_write1(t, 0x80);	/* sleep in */
	if (ret < 0)
		return ret;
	msleep(50);

	t->sleep_state = 1;
	return 0;
}

static int hx_sleep_out(struct touch60 *t)
{
	int ret;

	if (!t->sleep_state)
		return 0;

	ret = hx_write1(t, 0x83);	/* sensing on */
	if (ret < 0)
		return ret;
	msleep(50);
	ret = hx_write1(t, 0x81);	/* sleep out */
	if (ret < 0)
		return ret;
	msleep(50);

	t->sleep_state = 0;
	return 0;
}

static int hx_set_idle(struct touch60 *t, u8 mode)
{
	u8 d[3];
	int ret;

	d[0] = 0x8C;
	d[1] = 0x14;
	ret = touch60_i2c_write(t, d, 2);
	if (ret < 0)
		return ret;
	msleep(10);

	d[0] = 0x8B;
	d[1] = 0x00;
	d[2] = 0x02;
	ret = touch60_i2c_write(t, d, 3);
	if (ret < 0)
		return ret;
	msleep(10);

	d[0] = 0x40;
	d[1] = mode;
	ret = touch60_i2c_write(t, d, 2);
	if (ret < 0)
		return ret;

	d[0] = 0x8C;
	d[1] = 0x00;
	ret = touch60_i2c_write(t, d, 2);
	if (ret < 0)
		return ret;
	msleep(10);

	return 0;
}

/*
 * Read the panel geometry (max points).  The frame length depends on the
 * IC's own point count, so this must run before any frame read.
 */
static int hx_read_info(struct touch60 *t)
{
	u8 d[12];
	u8 n;
	int ret;

	d[0] = 0x8C;
	d[1] = 0x14;
	ret = touch60_i2c_write(t, d, 2);
	if (ret < 0)
		return ret;
	msleep(10);

	d[0] = 0x8B;
	d[1] = 0x00;
	d[2] = 0x70;
	ret = touch60_i2c_write(t, d, 3);
	if (ret < 0)
		return ret;
	msleep(10);

	ret = touch60_i2c_read(t, 0x5A, d, sizeof(d));
	if (ret < 0)
		return ret;

	d[0] = 0x8C;
	d[1] = 0x00;
	ret = touch60_i2c_write(t, d, 2);
	if (ret < 0)
		return ret;
	msleep(10);

	n = d[2] >> 4;
	if (n == 0 || n > HX_MULTI_NUM_MAX) {
		dev_info(&t->client->dev,
			 "touch60: unexpected max points %u, assuming 5\n", n);
		n = HX_MULTI_NUM_LIMIT;
	}

	t->frame_num = n;
	t->report_num = n > HX_MULTI_NUM_LIMIT ? HX_MULTI_NUM_LIMIT : n;
	t->coord_size = (u32)n * 4;
	t->finger_size = (((u32)n + 3) / 4) * 4;
	t->finger_off = t->coord_size;
	t->id_off = t->coord_size + t->finger_size;
	t->all_data_size = t->id_off + 4;

	if (t->all_data_size > sizeof(t->buf)) {
		dev_err(&t->client->dev, "touch60: frame too large (%u)\n",
			t->all_data_size);
		return -EINVAL;
	}

	dev_info(&t->client->dev,
		 "touch60: himax points=%u report=%u frame=%u bytes\n",
		 t->frame_num, t->report_num, t->all_data_size);

	return 0;
}

/* Full wake-up sequence, also used after an ESD reset. */
static int hx_reinit(struct touch60 *t)
{
	int ret;

	hx_reset(t);

	ret = hx_sleep_out(t);
	if (ret < 0)
		return ret;
	ret = hx_sleep_in(t);
	if (ret < 0)
		return ret;
	ret = hx_set_idle(t, HX_IDLE_MODE_DISABLE);
	if (ret < 0)
		return ret;
	ret = hx_read_info(t);
	if (ret < 0)
		return ret;

	return hx_sleep_out(t);
}

/* Read one frame into t->buf.  Returns 1 for "no data", <0 on error. */
static int hx_fetch(struct touch60 *t)
{
	u8 sum = 0;
	u8 invalid = 1;
	int i, ret;

	ret = touch60_i2c_read(t, 0x86, t->buf, t->all_data_size);
	if (ret < 0)
		return ret;

	for (i = 0; i < t->all_data_size; i++) {
		if (t->buf[i] != 0xED)
			invalid = 0;
		sum += t->buf[i];
	}
	if (invalid)
		return 1;
	if (sum != 0)
		return -EIO;
	return 0;
}

static int hx_read_frame(struct touch60 *t)
{
	u8 *buf = t->buf;
	u8 point_count, id1, id2;
	u16 id_info;
	int i, active = 0;
	int ret;

	ret = hx_fetch(t);
	if (ret > 0)
		return 0;	/* no touch data, not an error */
	if (ret < 0)
		return ret;

	point_count = buf[t->id_off];
	id1 = buf[t->id_off + 1];
	id2 = buf[t->id_off + 2];
	if (point_count == 0x0F)
		goto release;

	if (id1 == 0xFF && id2 == 0xFF)
		id_info = 0;
	else
		id_info = (((u16)id2 & 0x03) << 8) | id1;

	for (i = 0; i < t->report_num; i++) {
		u8 *c;
		int x, y, w;

		if (!((id_info >> i) & 1))
			continue;

		c = buf + i * 4;
		x = ((c[0] << 8) | c[1]) * 2;
		y = ((c[2] << 8) | c[3]) * 2;
		w = buf[t->finger_off + i] * 4;

		if (t->rot180) {
			x = t->max_x - x;
			y = t->max_y - y;
		}

		input_report_abs(t->input, ABS_MT_POSITION_X, x);
		input_report_abs(t->input, ABS_MT_POSITION_Y, y);
		input_report_abs(t->input, ABS_MT_WIDTH_MAJOR, w);
		input_report_abs(t->input, ABS_MT_WIDTH_MINOR, w);
		input_report_abs(t->input, ABS_MT_TOUCH_MAJOR, w);
		input_report_abs(t->input, ABS_PRESSURE, 1);
		input_mt_sync(t->input);
		active++;
	}

	if (active) {
		input_report_key(t->input, BTN_TOUCH, 1);
		t->down = 1;
		input_sync(t->input);
		return 0;
	}

release:
	if (!t->down)
		return 0;
	input_report_abs(t->input, ABS_PRESSURE, 0);
	input_report_key(t->input, BTN_TOUCH, 0);
	input_sync(t->input);
	t->down = 0;

	return 0;
}

/* ------------------------------------------------------------------ */
/* Synaptics ICX                                                      */
/* ------------------------------------------------------------------ */

static void syn_reset(struct touch60 *t)
{
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ZERO);
	msleep(35);
	mt_set_gpio_out(t->xrst_gpio, GPIO_OUT_ONE);
	msleep(100);
}

static int syn_sleep(struct touch60 *t, int en)
{
	int val;

	val = i2c_smbus_read_byte_data(t->client, 0x3b);	/* F01_RMI_CTRL0 */
	if (val < 0)
		return val;
	val &= ~0x7;
	val |= en ? 0x1 : 0x4;

	return i2c_smbus_write_byte_data(t->client, 0x3b, val);
}

/*
 * Read one frame into reg without reporting it.
 *
 * Use the MTK fallback path (mt_i2c_master_send/recv, 1..5 byte reads)
 * instead of a 31-byte i2c_transfer: the MTK i2c driver rejects plain
 * transfers longer than 8 bytes, and the DMA path is not worth the risk for
 * a frame read.  This is the sequence the stock driver uses when
 * SYNAPTICS_ICX_TP_USE_I2C_TRANSFER is off.  It starts at 0x14 (int_stat),
 * so dev_stat is only checked by the keepalive work.
 */
static int syn_fetch(struct touch60 *t, struct syn_reg *reg)
{
	u8 start = 0x14;
	int i, ret;

	memset(reg, 0, sizeof(*reg));
	ret = mt_i2c_master_send(t->client, (const char *)&start, 1, 0);
	if (ret < 0)
		return ret;
	ret = mt_i2c_master_recv(t->client, (char *)&reg->int_stat,
				 sizeof(reg->int_stat), 0);
	if (ret < 0)
		return ret;
	ret = mt_i2c_master_recv(t->client, (char *)reg->finger,
				 sizeof(reg->finger), 0);
	if (ret < 0)
		return ret;
	for (i = 0; i < SYN_MULTI_NUM; i++) {
		ret = mt_i2c_master_recv(t->client, (char *)&reg->xyzw[i],
					 sizeof(reg->xyzw[i]), 0);
		if (ret < 0)
			return ret;
	}
	return 0;
}

static int syn_read_frame(struct touch60 *t)
{
	struct syn_reg reg;
	int i, active = 0;
	int ret;

	ret = syn_fetch(t, &reg);
	if (ret < 0)
		return ret;

	if (debug && (++t->frame_count % 50) == 1)
		dev_info(&t->client->dev,
			 "touch60: frame int=%02x f=%02x %02x xy0=%02x%02x%02x\n",
			 reg.int_stat, reg.finger[0], reg.finger[1],
			 reg.xyzw[0].xh, reg.xyzw[0].yh, reg.xyzw[0].xyl);

	for (i = 0; i < SYN_MULTI_NUM; i++) {
		int finger, x, y, wx, wy, z;

		finger = (reg.finger[i / 4] >> ((i % 4) * 2)) & 0x3;
		if (!finger)
			continue;

		z = reg.xyzw[i].z;
		if (!z)
			continue;

		x = (reg.xyzw[i].xh << 4) | (reg.xyzw[i].xyl & 0xf);
		y = (reg.xyzw[i].yh << 4) | ((reg.xyzw[i].xyl >> 4) & 0xf);
		wx = (reg.xyzw[i].w & 0xf) * SYN_W_COEF;
		wy = ((reg.xyzw[i].w >> 4) & 0xf) * SYN_W_COEF;

		if (t->rot180) {
			x = t->max_x - x;
			y = t->max_y - y;
		}

		input_report_abs(t->input, ABS_MT_POSITION_X, x);
		input_report_abs(t->input, ABS_MT_POSITION_Y, y);
		input_report_abs(t->input, ABS_MT_WIDTH_MAJOR, wy);
		input_report_abs(t->input, ABS_MT_WIDTH_MINOR, wx);
		input_report_abs(t->input, ABS_MT_TOUCH_MAJOR, wx);
		input_report_abs(t->input, ABS_PRESSURE, z);
		input_mt_sync(t->input);
		active++;
	}

	if (active) {
		input_report_key(t->input, BTN_TOUCH, 1);
		t->down = 1;
		input_sync(t->input);
		return 0;
	}

	if (t->down) {
		input_report_abs(t->input, ABS_PRESSURE, 0);
		input_report_key(t->input, BTN_TOUCH, 0);
		input_sync(t->input);
		t->down = 0;
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* Common delivery                                                    */
/* ------------------------------------------------------------------ */

/*
 * Read and discard one frame.  The synaptics/himax IC keeps INT asserted
 * until its data register is read; EINT registration ACKs the pending edge
 * but does not release the IC, so without this first read the line stays low
 * and no further falling edge ever arrives.  Must be called with t->lock held.
 */
static void touch60_flush(struct touch60 *t)
{
	if (t->variant == TOUCH60_VARIANT_HIMAX) {
		(void)hx_fetch(t);
	} else {
		struct syn_reg reg;
		(void)syn_fetch(t, &reg);
	}
}

static void touch60_report_release(struct touch60 *t)
{
	if (!t->down)
		return;

	input_report_abs(t->input, ABS_PRESSURE, 0);
	input_report_key(t->input, BTN_TOUCH, 0);
	input_sync(t->input);
	t->down = 0;
}

static void touch60_frame_work(struct work_struct *work)
{
	struct touch60 *t = container_of(work, struct touch60, frame_work);
	int ret;

	mutex_lock(&t->lock);

	if (t->suspended)
		goto out;

	if (t->variant == TOUCH60_VARIANT_HIMAX)
		ret = hx_read_frame(t);
	else
		ret = syn_read_frame(t);

	if (ret < 0) {
		t->read_errors++;
		if (t->read_errors < 3) {
			dev_warn(&t->client->dev,
				 "touch60: frame error %d (%d/3)\n",
				 ret, t->read_errors);
			goto out;
		}
		dev_warn(&t->client->dev, "touch60: frame error %d, reinit\n", ret);
		t->read_errors = 0;
		touch60_report_release(t);
		if (t->variant == TOUCH60_VARIANT_HIMAX)
			hx_reinit(t);
		else
			syn_reset(t);
	} else {
		t->read_errors = 0;
	}

out:
	mutex_unlock(&t->lock);
}

static void touch60_keepalive_work(struct work_struct *work)
{
	struct touch60 *t = container_of(work, struct touch60,
					 keepalive_work.work);

	mutex_lock(&t->lock);

	if (!t->suspended) {
		u8 v = 0;
		int ret = 0;
		int bad = 0;

		if (t->variant == TOUCH60_VARIANT_HIMAX) {
			ret = touch60_i2c_read(t, 0xDC, &v, 1);
			bad = (ret < 0) || !(v & HX_ESD_SUM);
		} else {
			ret = touch60_i2c_read(t, 0x13, &v, 1);
			bad = (ret < 0) ||
			      ((v & SYN_STATUS_MASK) == SYN_DEVICE_FAILURE);
		}

		if (bad) {
			dev_warn(&t->client->dev,
				 "touch60: ESD (ret=%d val=%02x), reinit\n",
				 ret, v);
			touch60_report_release(t);
			if (t->variant == TOUCH60_VARIANT_HIMAX)
				hx_reinit(t);
			else
				syn_reset(t);
		}

		queue_delayed_work(t->wq, &t->keepalive_work,
				   msecs_to_jiffies(TOUCH60_KEEPALIVE_MS));
	}

	mutex_unlock(&t->lock);
}

static void touch60_eint_handler(void)
{
	struct touch60 *t = g_touch60;

	if (!t)
		return;
	t->eint_count++;
	if (debug && (t->eint_count % 50) == 1)
		pr_info("touch60: eint %u\n", t->eint_count);
	queue_work(t->wq, &t->frame_work);
}

static enum hrtimer_restart touch60_poll_timer(struct hrtimer *timer)
{
	struct touch60 *t = container_of(timer, struct touch60, poll_timer);

	if (t && !t->suspended)
		queue_work(t->wq, &t->frame_work);

	hrtimer_forward_now(timer, touch60_ms_to_ktime(t->poll_ms));
	return HRTIMER_RESTART;
}

static void touch60_early_suspend(struct early_suspend *h)
{
	struct touch60 *t = container_of(h, struct touch60, es);

	mt_eint_mask(t->client->irq);
	cancel_work_sync(&t->frame_work);
	cancel_delayed_work_sync(&t->keepalive_work);
	hrtimer_cancel(&t->poll_timer);

	mutex_lock(&t->lock);
	touch60_report_release(t);
	t->suspended = 1;
	if (debug)
		dev_info(&t->client->dev, "touch60: suspend\n");
	if (t->variant == TOUCH60_VARIANT_HIMAX)
		hx_sleep_in(t);
	else
		syn_sleep(t, 1);
	mutex_unlock(&t->lock);
}

static void touch60_late_resume(struct early_suspend *h)
{
	struct touch60 *t = container_of(h, struct touch60, es);

	mutex_lock(&t->lock);
	if (t->variant == TOUCH60_VARIANT_HIMAX)
		hx_sleep_out(t);
	else
		syn_sleep(t, 0);
	t->suspended = 0;
	if (debug)
		dev_info(&t->client->dev, "touch60: resume\n");
	/* Consume the frame the IC buffered while suspended and release its
	 * INT; otherwise the EINT line stays low after resume. */
	touch60_flush(t);
	mutex_unlock(&t->lock);

	queue_delayed_work(t->wq, &t->keepalive_work,
			   msecs_to_jiffies(TOUCH60_KEEPALIVE_MS));

	if (t->poll_ms > 0)
		hrtimer_start(&t->poll_timer, touch60_ms_to_ktime(t->poll_ms),
			      HRTIMER_MODE_REL);
	else
		queue_work(t->wq, &t->frame_work);

	if (t->poll_ms <= 0)
		mt_eint_unmask(t->client->irq);
}

/* ------------------------------------------------------------------ */
/* Probe / remove                                                     */
/* ------------------------------------------------------------------ */

static int touch60_setup_input(struct touch60 *t)
{
	int abs_max = t->variant == TOUCH60_VARIANT_HIMAX ? HX_FINGER_SIZE
							  : SYN_W_MAX;
	int press_max = t->variant == TOUCH60_VARIANT_HIMAX ? 1 : 255;
	int ret;

	t->input = input_allocate_device();
	if (!t->input)
		return -ENOMEM;

	t->input->name = t->variant == TOUCH60_VARIANT_HIMAX ?
			 HIMAX_HX8526_ICX_NAME : SYNAPTICS_ICX_NAME;
	set_bit(EV_SYN, t->input->evbit);
	set_bit(EV_ABS, t->input->evbit);
	set_bit(EV_KEY, t->input->evbit);
	set_bit(BTN_TOUCH, t->input->keybit);

	input_set_abs_params(t->input, ABS_X,
			     (int)touch60_pdata_word(t, 6), t->max_x, 0, 0);
	input_set_abs_params(t->input, ABS_Y,
			     (int)touch60_pdata_word(t, 7), t->max_y, 0, 0);
	input_set_abs_params(t->input, ABS_MT_POSITION_X,
			     (int)touch60_pdata_word(t, 6), t->max_x, 0, 0);
	input_set_abs_params(t->input, ABS_MT_POSITION_Y,
			     (int)touch60_pdata_word(t, 7), t->max_y, 0, 0);
	input_set_abs_params(t->input, ABS_MT_TOUCH_MAJOR, 0, abs_max, 0, 0);
	input_set_abs_params(t->input, ABS_MT_WIDTH_MAJOR, 0, abs_max, 0, 0);
	input_set_abs_params(t->input, ABS_MT_WIDTH_MINOR, 0, abs_max, 0, 0);
	input_set_abs_params(t->input, ABS_PRESSURE, 0, press_max, 0, 0);

	input_set_events_per_packet(t->input, 37);

	ret = input_register_device(t->input);
	if (ret < 0)
		input_free_device(t->input);
	return ret;
}

static int touch60_probe(struct i2c_client *client,
			 const struct i2c_device_id *id)
{
	struct touch60 *t;
	int ret;

	if (!client->dev.platform_data)
		return -EINVAL;
	if (!client->irq)
		return -EINVAL;

	t = kzalloc(sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;

	t->client = client;
	t->pdata = client->dev.platform_data;
	t->variant = !strcmp(client->name, HIMAX_HX8526_ICX_NAME) ?
		     TOUCH60_VARIANT_HIMAX : TOUCH60_VARIANT_SYNAPTICS;
	t->rot180 = rot180 < 0 ?
		    (t->variant == TOUCH60_VARIANT_HIMAX) : !!rot180;
	t->poll_ms = poll_ms < 0 ? 0 : poll_ms;
	t->layout = touch60_pdata_layout(t);
	t->xrst_gpio = xrst_gpio >= 0 ? (unsigned int)xrst_gpio :
		       touch60_pdata_word(t, 1);
	t->irqflags = eint_flags > 0 ? (unsigned int)eint_flags :
		      touch60_pdata_word(t, 4);
	t->max_x = max_x > 0 ? max_x : (int)touch60_pdata_word(t, 8);
	t->max_y = max_y > 0 ? max_y : (int)touch60_pdata_word(t, 9);

	mutex_init(&t->lock);
	INIT_WORK(&t->frame_work, touch60_frame_work);
	INIT_DELAYED_WORK(&t->keepalive_work, touch60_keepalive_work);
	hrtimer_init(&t->poll_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	t->poll_timer.function = touch60_poll_timer;

	t->wq = create_singlethread_workqueue("touch60_wq");
	if (!t->wq) {
		ret = -ENOMEM;
		goto err_free;
	}

	i2c_set_clientdata(client, t);

	t->buf_virt = dma_alloc_coherent(NULL, sizeof(t->buf), &t->buf_phys, 0);
	if (!t->buf_virt) {
		dev_err(&client->dev, "touch60: dma buffer alloc failed\n");
		ret = -ENOMEM;
		goto err_wq;
	}

	if (debug) {
		const unsigned int *w = (const unsigned int *)t->pdata;
		dev_info(&client->dev,
			 "touch60: pdata raw %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
			 w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7],
			 w[8], w[9], w[10], w[11]);
	}

	if (t->variant == TOUCH60_VARIANT_HIMAX) {
		ret = hx_reinit(t);
		if (ret < 0) {
			dev_err(&client->dev, "touch60: himax init failed %d\n",
				ret);
			goto err_wq;
		}
	} else if (reset_on_probe) {
		syn_reset(t);
		ret = syn_sleep(t, 0);
		if (ret < 0)
			dev_warn(&client->dev,
				 "touch60: wake failed %d (continuing)\n", ret);
	}

	ret = touch60_setup_input(t);
	if (ret < 0) {
		dev_err(&client->dev, "touch60: input setup failed %d\n", ret);
		goto err_wq;
	}

	t->es.level = EARLY_SUSPEND_LEVEL_BLANK_SCREEN + 1;
	t->es.suspend = touch60_early_suspend;
	t->es.resume = touch60_late_resume;

	g_touch60 = t;

	if (t->poll_ms > 0) {
		mt_eint_mask(client->irq);
		hrtimer_start(&t->poll_timer, touch60_ms_to_ktime(t->poll_ms),
			      HRTIMER_MODE_REL);
	} else {
		mt_eint_set_sens(client->irq, MT_EDGE_SENSITIVE);
		mt_eint_registration(client->irq, t->irqflags,
				     touch60_eint_handler, 1);
		if (debug)
			dev_info(&client->dev,
				 "touch60: eint flags=0x%x (layout=%d)\n",
				 t->irqflags, t->layout);
		/* Release the IC's pending INT; registration ACK alone leaves
		 * the line low and no new falling edge would follow. */
		mutex_lock(&t->lock);
		touch60_flush(t);
		mutex_unlock(&t->lock);
	}

	queue_delayed_work(t->wq, &t->keepalive_work,
			   msecs_to_jiffies(TOUCH60_KEEPALIVE_MS));
	register_early_suspend(&t->es);

	dev_info(&client->dev,
		 "touch60: %s rot180=%d irq=%d poll_ms=%d mode=%s abs=%d..%d x %d..%d layout=%d xrst=%u flags=0x%x\n",
		 t->variant == TOUCH60_VARIANT_HIMAX ? "himax" : "synaptics",
		 t->rot180, client->irq, t->poll_ms,
		 t->poll_ms > 0 ? "poll" : "eint",
		 (int)touch60_pdata_word(t, 6), t->max_x,
		 (int)touch60_pdata_word(t, 7), t->max_y,
		 t->layout, t->xrst_gpio, t->irqflags);

	return 0;

err_wq:
	destroy_workqueue(t->wq);
	if (t->buf_virt)
		dma_free_coherent(NULL, sizeof(t->buf), t->buf_virt,
				  t->buf_phys);
	i2c_set_clientdata(client, NULL);
err_free:
	kfree(t);
	return ret;
}

static int touch60_remove(struct i2c_client *client)
{
	struct touch60 *t = i2c_get_clientdata(client);

	mt_eint_mask(client->irq);
	g_touch60 = NULL;
	cancel_work_sync(&t->frame_work);
	cancel_delayed_work_sync(&t->keepalive_work);
	hrtimer_cancel(&t->poll_timer);
	unregister_early_suspend(&t->es);
	mt_eint_registration(client->irq, t->irqflags, NULL, 0);
	input_unregister_device(t->input);
	destroy_workqueue(t->wq);
	if (t->buf_virt)
		dma_free_coherent(NULL, sizeof(t->buf), t->buf_virt,
				  t->buf_phys);
	kfree(t);

	return 0;
}

static const struct i2c_device_id touch60_id[] = {
	{ HIMAX_HX8526_ICX_NAME, 0 },
	{ SYNAPTICS_ICX_NAME, 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, touch60_id);

static struct i2c_driver touch60_driver = {
	.probe = touch60_probe,
	.remove = touch60_remove,
	.id_table = touch60_id,
	.driver = {
		.name = "touch60",
	},
};

module_i2c_driver(touch60_driver);

MODULE_AUTHOR("musicOS");
MODULE_DESCRIPTION("musicOS touch delivery module (ICX)");
MODULE_LICENSE("GPL");
MODULE_VERSION("0.1");
