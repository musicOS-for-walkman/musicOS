// SPDX-License-Identifier: GPL-2.0
/*
 * hci_stp - minimal HCI transport over MediaTek STP for musicOS
 *
 * Clean-room driver: written from the public Linux HCI core API and the
 * exported MTK STP/WMT symbols only.  MediaTek's own hci_stp.c was used as
 * an interface reference, not as source; it carries a proprietary header
 * and must not be copied into this tree.
 *
 * No NVRAM or Sony /data partition is written by this driver.  It only
 * registers an HCI device and moves HCI packets through the STP channel.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/skbuff.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/init.h>
#include <linux/atomic.h>
#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>

#define HCI_STP_NAME "hci_stp"

/* Set to 1 only for bring-up; per-packet logging disturbs audio timing. */
#define HCI_STP_DEBUG 0

#if HCI_STP_DEBUG
#define hci_stp_dbg(fmt, ...) pr_info(HCI_STP_NAME ": " fmt, ##__VA_ARGS__)
#else
#define hci_stp_dbg(fmt, ...) do { } while (0)
#endif

/* Values from the MTK public headers (conn_soc / common_detect). */
#define CHIP_TYPE_SOC      0
#define WMTDRV_TYPE_BT     0
#define BT_TASK_INDX       0

/* MTK STP/WMT exported interface (chip-type variants used by this kernel). */
extern int mtk_wcn_wmt_func_on(int type, int chip);
extern int mtk_wcn_wmt_func_off(int type, int chip);
extern int mtk_wcn_stp_is_ready(int chip);
extern int mtk_wcn_stp_send_data(const unsigned char *buf, unsigned int len,
                                 unsigned char type, int chip);
extern void mtk_wcn_stp_set_bluez(int bluez, int chip);
extern int mtk_wcn_stp_register_if_rx(void (*func)(const unsigned char *data, int size), int chip);
extern int mtk_wcn_stp_register_event_cb(int type, void (*func)(void), int chip);
extern int mtk_wcn_stp_register_tx_event_cb(int type, void (*func)(void), int chip);

/*
 * The MT8590 firmware emits a continuous vendor event 0xff (243 bytes,
 * ~50/s) after the controller is opened.  BlueZ ignores it, but passing
 * every packet through the HCI core and logging it wastes CPU/STP
 * bandwidth.  Drop it by default; set filter_vendor_events=0 to observe.
 */
static bool filter_vendor_events = true;
module_param(filter_vendor_events, bool, 0444);
MODULE_PARM_DESC(filter_vendor_events, "Drop MTK vendor HCI events 0xff (default 1)");

/*
 * Without a mgmt client (BlueZ) the 2 s HCI_AUTO_OFF timer closes hci0
 * right after registration.  Keep the POC/bring-up path powered by
 * default; a production setup should let BlueZ/mgmt own this state.
 */
static bool keep_powered = true;
module_param(keep_powered, bool, 0444);
MODULE_PARM_DESC(keep_powered, "Clear HCI_AUTO_OFF in open() for standalone bring-up (default 1)");

struct hci_stp {
    struct hci_dev *hdev;
    struct sk_buff_head txq;
    spinlock_t lock;
    struct work_struct tx_work;
    atomic_t stopping;
    u64 vendor_events;
};

static struct hci_stp *g_hu;

static void hci_stp_tx_work(struct work_struct *work)
{
    struct hci_stp *hu = container_of(work, struct hci_stp, tx_work);
    unsigned long flags;

    if (atomic_read(&hu->stopping))
        return;

    for (;;) {
        struct sk_buff *skb;
        int sent = 0;

        spin_lock_irqsave(&hu->lock, flags);
        skb = skb_dequeue(&hu->txq);
        spin_unlock_irqrestore(&hu->lock, flags);
        if (!skb)
            return;

        if (atomic_read(&hu->stopping) ||
            !test_bit(HCI_RUNNING, &hu->hdev->flags)) {
            kfree_skb(skb);
            continue;
        }

        /*
         * hdev->send() gets an skb without the H4 type byte; the char-device
         * firmware path expects it, so prepend it into a temporary buffer.
         */
        {
            unsigned char type = bt_cb(skb)->pkt_type;
            unsigned int plen = skb->len + 1;
            unsigned char *buf = kmalloc(plen, GFP_KERNEL);

            if (!buf) {
                kfree_skb(skb);
                continue;
            }
            buf[0] = type;
            memcpy(buf + 1, skb->data, skb->len);
            sent = mtk_wcn_stp_send_data(buf, plen,
                                         (unsigned char)BT_TASK_INDX, CHIP_TYPE_SOC);
            kfree(buf);
        }

        if (sent == (int)skb->len + 1) {
            kfree_skb(skb);
            continue;
        }
        if (sent > 0 && sent < (int)skb->len + 1) {
            pr_warn(HCI_STP_NAME ": short STP write %d/%u\n", sent, skb->len + 1);
            kfree_skb(skb);
            continue;
        }

        /* No TX window: requeue and wait for the STP tx-event. */
        spin_lock_irqsave(&hu->lock, flags);
        skb_queue_head(&hu->txq, skb);
        spin_unlock_irqrestore(&hu->lock, flags);
        return;
    }
}

static void hci_stp_tx_event(void)
{
    struct hci_stp *hu = g_hu;

    if (hu && !atomic_read(&hu->stopping))
        schedule_work(&hu->tx_work);
}

static void hci_stp_rx(const unsigned char *data, int size)
{
    struct hci_stp *hu = g_hu;
    struct sk_buff *skb;

    if (!hu || size < 2 || !test_bit(HCI_RUNNING, &hu->hdev->flags))
        return;

    if (data[0] == HCI_EVENT_PKT && data[1] == 0xff && filter_vendor_events) {
        hu->vendor_events++;
        return;
    }

    skb = bt_skb_alloc(size - 1, GFP_ATOMIC);
    if (!skb) {
        pr_warn(HCI_STP_NAME ": rx alloc failed (%d)\n", size);
        return;
    }
    bt_cb(skb)->pkt_type = data[0];
    memcpy(skb_put(skb, size - 1), data + 1, size - 1);
    skb->dev = (struct net_device *)hu->hdev;
    hci_recv_frame(skb);
}

static int hci_stp_open(struct hci_dev *hdev)
{
    struct hci_stp *hu = g_hu;

    if (!hu || hu->hdev != hdev)
        return -ENODEV;

    atomic_set(&hu->stopping, 0);
    if (mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT, CHIP_TYPE_SOC) == 0) {
        pr_err(HCI_STP_NAME ": WMT BT power-on failed\n");
        return -ENODEV;
    }
    if (!mtk_wcn_stp_is_ready(CHIP_TYPE_SOC)) {
        pr_err(HCI_STP_NAME ": STP not ready\n");
        mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT, CHIP_TYPE_SOC);
        return -ENODEV;
    }

    mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL, CHIP_TYPE_SOC);
    mtk_wcn_stp_register_tx_event_cb(BT_TASK_INDX, hci_stp_tx_event, CHIP_TYPE_SOC);
    mtk_wcn_stp_register_if_rx(hci_stp_rx, CHIP_TYPE_SOC);
    mtk_wcn_stp_set_bluez(1, CHIP_TYPE_SOC);

    set_bit(HCI_RUNNING, &hdev->flags);
    if (keep_powered)
        clear_bit(HCI_AUTO_OFF, &hdev->dev_flags);

    pr_info(HCI_STP_NAME ": opened %s (keep_powered=%d)\n",
            hdev->name, keep_powered);
    return 0;
}

static int hci_stp_close(struct hci_dev *hdev)
{
    struct hci_stp *hu = g_hu;
    unsigned long flags;

    if (!hu || hu->hdev != hdev)
        return -ENODEV;

    /* Stop new tx_event scheduling before cancel_work_sync(); otherwise a
     * callback already running in the STP thread can requeue tx_work after
     * the cancel and touch hdev after hci_unregister_dev(). */
    atomic_set(&hu->stopping, 1);
    clear_bit(HCI_RUNNING, &hdev->flags);
    mtk_wcn_stp_register_if_rx(NULL, CHIP_TYPE_SOC);
    mtk_wcn_stp_register_tx_event_cb(BT_TASK_INDX, NULL, CHIP_TYPE_SOC);
    mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL, CHIP_TYPE_SOC);
    cancel_work_sync(&hu->tx_work);
    spin_lock_irqsave(&hu->lock, flags);
    skb_queue_purge(&hu->txq);
    spin_unlock_irqrestore(&hu->lock, flags);

    mtk_wcn_stp_set_bluez(0, CHIP_TYPE_SOC);
    mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT, CHIP_TYPE_SOC);

    pr_info(HCI_STP_NAME ": closed %s, filtered %llu vendor events\n",
            hdev->name, hu->vendor_events);
    return 0;
}

static int hci_stp_send_frame(struct sk_buff *skb)
{
    struct hci_stp *hu = g_hu;
    struct hci_dev *hdev;
    unsigned long flags;

    if (!hu)
        return -ENODEV;
    hdev = hu->hdev;
    if (atomic_read(&hu->stopping) ||
        !test_bit(HCI_RUNNING, &hdev->flags)) {
        kfree_skb(skb);
        return -ENODEV;
    }

    spin_lock_irqsave(&hu->lock, flags);
    skb_queue_tail(&hu->txq, skb);
    spin_unlock_irqrestore(&hu->lock, flags);
    schedule_work(&hu->tx_work);
    return 0;
}

static int hci_stp_flush(struct hci_dev *hdev)
{
    struct hci_stp *hu = g_hu;
    unsigned long flags;

    if (!hu || hu->hdev != hdev)
        return -ENODEV;
    cancel_work_sync(&hu->tx_work);
    spin_lock_irqsave(&hu->lock, flags);
    skb_queue_purge(&hu->txq);
    spin_unlock_irqrestore(&hu->lock, flags);
    return 0;
}

static int hci_stp_probe(void)
{
    struct hci_stp *hu;
    struct hci_dev *hdev;
    int err;

    hu = kzalloc(sizeof(*hu), GFP_KERNEL);
    if (!hu)
        return -ENOMEM;

    hdev = hci_alloc_dev();
    if (!hdev) {
        kfree(hu);
        return -ENOMEM;
    }

    hu->hdev = hdev;
    atomic_set(&hu->stopping, 0);
    spin_lock_init(&hu->lock);
    skb_queue_head_init(&hu->txq);
    INIT_WORK(&hu->tx_work, hci_stp_tx_work);

    hdev->bus = HCI_UART;
    hdev->dev_type = HCI_BREDR;
    hdev->open = hci_stp_open;
    hdev->close = hci_stp_close;
    hdev->send = hci_stp_send_frame;
    hdev->flush = hci_stp_flush;

    /* hci_register_dev() queues power_on; make g_hu visible first. */
    g_hu = hu;
    err = hci_register_dev(hdev);
    if (err < 0) {
        pr_err(HCI_STP_NAME ": hci_register_dev failed %d\n", err);
        g_hu = NULL;
        hci_free_dev(hdev);
        kfree(hu);
        return err;
    }

    hci_stp_dbg("registered %s (id %d)\n", hdev->name, hdev->id);
    return 0;
}

static void hci_stp_remove(void)
{
    struct hci_stp *hu = g_hu;
    unsigned long flags;

    if (!hu)
        return;
    hci_unregister_dev(hu->hdev);
    /* hci_unregister_dev() closes the device, but an in-flight tx_event may
     * still have queued work.  Cancel again after unregister, before free. */
    atomic_set(&hu->stopping, 1);
    cancel_work_sync(&hu->tx_work);
    spin_lock_irqsave(&hu->lock, flags);
    skb_queue_purge(&hu->txq);
    spin_unlock_irqrestore(&hu->lock, flags);
    hci_free_dev(hu->hdev);
    g_hu = NULL;
    kfree(hu);
}

static int __init hci_stp_init(void)
{
    return hci_stp_probe();
}

static void __exit hci_stp_exit(void)
{
    hci_stp_remove();
}

module_init(hci_stp_init);
module_exit(hci_stp_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("musicOS");
MODULE_DESCRIPTION("Minimal HCI transport over MediaTek STP (clean-room)");
