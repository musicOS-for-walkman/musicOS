// SPDX-License-Identifier: GPL-2.0
/*
 * CXD3778GF tone RAM applier for musicOS.
 *
 * This is an independent GPL-2.0 implementation for the Sony NW-ZX300A.
 * The codec driver in the stock kernel only refreshes tone RAM from
 * adjust_tone_control() when board_type == TYPE_A; on TYPE_Z it updates the
 * in-memory tone table but does not push it to the codec.  This module exposes
 * a small proc file that the player can use after it has written a table to
 * /proc/icx_audio_cxd3778gf_data/tct_sg.
 *
 * Functional reference (GPL-2.0 Sony kernel source):
 *   sound/soc/codecs/cxd3778gf/cxd3778gf_control.c
 *     - adjust_tone_control()
 *     - cxd3778gf_register_modify()/write()/write_multiple()
 *   sound/soc/codecs/cxd3778gf/cxd3778gf_table.c
 *     - cxd3778gf_tone_control_table[]
 *   sound/soc/codecs/cxd3778gf/cxd3778gf_common.h
 *     - CODEC_RAM_WORD_SIZE/CODEC_RAM_SIZE
 *   sound/soc/codecs/cxd3778gf/cxd3778gf_table.h
 *     - TONE_CONTROL_TABLE_* selection
 *   include/sound/cxd3778gf.h
 *     - struct cxd3778gf_status
 *
 * No code is copied from the CC BY-NC-SA walkman-tuning-guide module.
 * The module only resolves existing kernel symbols and creates a proc node;
 * it does not patch the kernel and does not touch tone RAM at insmod time.
 */
#define pr_fmt(fmt) "cxd3778gf_tone_apply: " fmt

#include <linux/ctype.h>
#include <linux/kallsyms.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <sound/cxd3778gf.h>

/* Values from the Sony GPL driver headers listed above. */
#define CXD_TONE_WORD_BYTES 5
#define CXD_TONE_BYTES      (CXD_TONE_WORD_BYTES * 32 * 2) /* 320 */
#define CXD_TONE_BURST      (CXD_TONE_WORD_BYTES * 8)      /* 40 */
#define CXD_TONE_BURSTS     (CXD_TONE_BYTES / CXD_TONE_BURST)
#define CXD_TONE_SLOTS      9

#define CXD_REG_CLK_HALT 0x17
#define CXD_REG_CODEC_EN 0x30
#define CXD_REG_MEM_CTRL 0x70
#define CXD_REG_MEM_ADDR 0x71
#define CXD_REG_MEM_WDAT 0x72

enum cxd_output {
	CXD_OUT_NONE = 0,
	CXD_OUT_HEADPHONE = 1,
	CXD_OUT_LINE = 2,
	CXD_OUT_SPEAKER = 3,
	CXD_OUT_FIXEDLINE = 4,
};

enum cxd_amp {
	CXD_AMP_NORMAL = 0,
	CXD_AMP_SMASTER_SE = 1,
	CXD_AMP_SMASTER_BTL = 2,
};

enum cxd_nchp {
	CXD_NCHP_NW750N = 0,
	CXD_NCHP_NC31 = 1,
	CXD_NCHP_NW500N = 2,
};

#define CXD_JACK_SE_5PIN 3

enum cxd_slot {
	CXD_SLOT_NO_HP = 0,
	CXD_SLOT_NAMP_GENERAL = 1,
	CXD_SLOT_NAMP_NW500N = 2,
	CXD_SLOT_NAMP_NW750N = 3,
	CXD_SLOT_NAMP_NC31 = 4,
	CXD_SLOT_SAMP_GENERAL = 5,
	CXD_SLOT_SAMP_NW500N = 6,
	CXD_SLOT_SAMP_NW750N = 7,
	CXD_SLOT_SAMP_NC31 = 8,
};

typedef int (*cxd_modify_fn)(unsigned int address, unsigned int value,
			     unsigned int mask);
typedef int (*cxd_write_fn)(unsigned int address, unsigned int value);
typedef int (*cxd_write_many_fn)(unsigned int address, unsigned char *value,
				 int size);

struct cxd_tone {
	struct cxd3778gf_status *status;
	unsigned char (*table)[CXD_TONE_BYTES];
	cxd_modify_fn modify;
	cxd_write_fn write;
	cxd_write_many_fn write_many;
	struct work_struct *recovery;

	struct proc_dir_entry *proc;
	struct mutex lock;
	int last_slot;
	int last_error;
	unsigned int applied;
};

static struct cxd_tone cxd = {
	.last_slot = -1,
};

static const char *const cxd_slot_name[CXD_TONE_SLOTS] = {
	"no-hp",
	"namp-general",
	"namp-nw500n",
	"namp-nw750n",
	"namp-nc31",
	"samp-general",
	"samp-nw500n",
	"samp-nw750n",
	"samp-nc31",
};

static int cxd_ready(void)
{
	return cxd.status && cxd.table && cxd.modify && cxd.write &&
	       cxd.write_many;
}

static int cxd_pick_slot(const struct cxd3778gf_status *s)
{
	if (s->output_device != CXD_OUT_HEADPHONE)
		return CXD_SLOT_NO_HP;

	if (s->jack_status_se == CXD_JACK_SE_5PIN) {
		int sam = s->headphone_amp == CXD_AMP_SMASTER_SE ||
			  s->headphone_amp == CXD_AMP_SMASTER_BTL;
		if (s->headphone_type == CXD_NCHP_NC31)
			return sam ? CXD_SLOT_SAMP_NC31 : CXD_SLOT_NAMP_NC31;
		if (s->headphone_type == CXD_NCHP_NW500N)
			return sam ? CXD_SLOT_SAMP_NW500N : CXD_SLOT_NAMP_NW500N;
		if (s->headphone_type == CXD_NCHP_NW750N)
			return sam ? CXD_SLOT_SAMP_NW750N : CXD_SLOT_NAMP_NW750N;
		return sam ? CXD_SLOT_SAMP_GENERAL : CXD_SLOT_NAMP_GENERAL;
	}

	if (s->headphone_amp == CXD_AMP_SMASTER_SE ||
	    s->headphone_amp == CXD_AMP_SMASTER_BTL)
		return CXD_SLOT_SAMP_GENERAL;
	return CXD_SLOT_NAMP_GENERAL;
}

static void cxd_try_recover(void)
{
	/* Best-effort return to the normal codec clock/memory state. */
	if (!cxd.modify) return;
	cxd.modify(CXD_REG_MEM_CTRL, 0x0C, 0xDF);
	cxd.modify(CXD_REG_CLK_HALT, 0x08, 0x08);
	cxd.modify(CXD_REG_CODEC_EN, 0x02, 0x02);
}

static int cxd_flush_slot(int slot)
{
	unsigned char *buf;
	int i, ret = 0;

	if (!cxd_ready()) return -ENODEV;
	if (slot < 0 || slot >= CXD_TONE_SLOTS) return -EINVAL;

	buf = cxd.table[slot];
	mutex_lock(&cxd.lock);

	ret = cxd.modify(CXD_REG_CODEC_EN, 0x00, 0x02);
	if (ret) goto fail;
	ret = cxd.modify(CXD_REG_CLK_HALT, 0x00, 0x08);
	if (ret) goto fail;
	ret = cxd.modify(CXD_REG_MEM_CTRL, 0x4C, 0xDF);
	if (ret) goto fail;

	for (i = 0; i < CXD_TONE_BURSTS; i++) {
		ret = cxd.write(CXD_REG_MEM_ADDR, 8 * i);
		if (ret) goto fail;
		ret = cxd.write_many(CXD_REG_MEM_WDAT,
				     buf + i * CXD_TONE_BURST, CXD_TONE_BURST);
		if (ret) goto fail;
	}

	ret = cxd.modify(CXD_REG_MEM_CTRL, 0x0C, 0xDF);
	if (ret) goto fail;
	ret = cxd.modify(CXD_REG_CLK_HALT, 0x08, 0x08);
	if (ret) goto fail;
	ret = cxd.modify(CXD_REG_CODEC_EN, 0x02, 0x02);
	if (ret) goto fail;

	mutex_unlock(&cxd.lock);
	if (cxd.recovery) schedule_work(cxd.recovery);
	cxd.last_slot = slot;
	cxd.last_error = 0;
	cxd.applied++;
	pr_info("applied slot %d (%s), count=%u\n", slot,
		cxd_slot_name[slot], cxd.applied);
	return 0;

fail:
	cxd_try_recover();
	mutex_unlock(&cxd.lock);
	cxd.last_slot = slot;
	cxd.last_error = ret;
	pr_err("slot %d (%s) failed: %d; codec best-effort restored\n",
	       slot, cxd_slot_name[slot], ret);
	return ret;
}

static int cxd_proc_show(struct seq_file *m, void *unused)
{
	struct cxd3778gf_status snapshot;
	int inferred = -1;

	seq_printf(m, "ready=%d\n", cxd_ready() ? 1 : 0);
	seq_printf(m, "last_slot=%d\n", cxd.last_slot);
	seq_printf(m, "last_error=%d\n", cxd.last_error);
	seq_printf(m, "applied=%u\n", cxd.applied);

	if (!cxd.status) {
		seq_puts(m, "status=unavailable\n");
		return 0;
	}

	memcpy(&snapshot, cxd.status, sizeof(snapshot));
	inferred = cxd_pick_slot(&snapshot);
	seq_printf(m, "board_type=%u\n", snapshot.board_type);
	seq_printf(m, "output_device=%d\n", snapshot.output_device);
	seq_printf(m, "headphone_amp=%d\n", snapshot.headphone_amp);
	seq_printf(m, "headphone_type=%d\n", snapshot.headphone_type);
	seq_printf(m, "jack_status_se=%d\n", snapshot.jack_status_se);
	seq_printf(m, "inferred_slot=%d (%s)\n", inferred,
		   cxd_slot_name[inferred]);
	seq_printf(m, "table_bytes=%d\n", CXD_TONE_BYTES);
	seq_puts(m, "write 'apply', 'apply N', or 'table N' (N=0..8)\n");
	return 0;
}

static int cxd_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, cxd_proc_show, NULL);
}

static ssize_t cxd_proc_write(struct file *file, const char __user *ubuf,
			      size_t count, loff_t *ppos)
{
	char buf[40];
	char *p, *end;
	int slot = -1;
	int ret;

	if (count == 0 || count >= sizeof(buf)) return -EINVAL;
	if (copy_from_user(buf, ubuf, count)) return -EFAULT;
	buf[count] = '\0';

	p = buf;
	while (*p && isspace((unsigned char)*p)) p++;
	end = p + strlen(p);
	while (end > p && isspace((unsigned char)end[-1])) *--end = '\0';

	if (!strcmp(p, "apply")) {
		struct cxd3778gf_status snapshot;
		if (!cxd.status) return -ENODEV;
		memcpy(&snapshot, cxd.status, sizeof(snapshot));
		slot = cxd_pick_slot(&snapshot);
	} else if (!strncmp(p, "apply ", 6)) {
		int used = 0;
		if (sscanf(p + 6, "%d%n", &slot, &used) != 1 ||
		    p[6 + used] != '\0')
			return -EINVAL;
	} else if (!strncmp(p, "table ", 6)) {
		int used = 0;
		if (sscanf(p + 6, "%d%n", &slot, &used) != 1 ||
		    p[6 + used] != '\0')
			return -EINVAL;
	} else {
		return -EINVAL;
	}

	if (slot < 0 || slot >= CXD_TONE_SLOTS) return -EINVAL;
	ret = cxd_flush_slot(slot);
	if (ret) return ret;
	return count;
}

static const struct file_operations cxd_proc_fops = {
	.owner = THIS_MODULE,
	.open = cxd_proc_open,
	.read = seq_read,
	.write = cxd_proc_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init cxd_tone_init(void)
{
	mutex_init(&cxd.lock);

	cxd.status = (void *)kallsyms_lookup_name("present");
	cxd.table = (void *)kallsyms_lookup_name("cxd3778gf_tone_control_table");
	cxd.modify = (void *)kallsyms_lookup_name("cxd3778gf_register_modify");
	cxd.write = (void *)kallsyms_lookup_name("cxd3778gf_register_write");
	cxd.write_many =
		(void *)kallsyms_lookup_name("cxd3778gf_register_write_multiple");
	cxd.recovery = (void *)kallsyms_lookup_name("recovery_work");

	if (!cxd_ready()) {
		pr_err("required kernel symbols not found: status=%p table=%p modify=%p write=%p write_many=%p\n",
		       cxd.status, cxd.table, cxd.modify, cxd.write,
		       cxd.write_many);
		return -ENOENT;
	}

	cxd.proc = proc_create("cxd3778gf_tone_apply", 0644, NULL,
			       &cxd_proc_fops);
	if (!cxd.proc) return -ENOMEM;

	pr_info("ready: status=%p table=%p recovery=%p\n",
		cxd.status, cxd.table, cxd.recovery);
	return 0;
}

static void __exit cxd_tone_exit(void)
{
	if (cxd.proc) {
		remove_proc_entry("cxd3778gf_tone_apply", NULL);
		cxd.proc = NULL;
	}
	pr_info("unloaded after %u applies\n", cxd.applied);
}

module_init(cxd_tone_init);
module_exit(cxd_tone_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("musicOS");
MODULE_DESCRIPTION("CXD3778GF tone RAM apply helper for TYPE_Z Walkman");
MODULE_VERSION("0.1");
