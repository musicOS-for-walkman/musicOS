// SPDX-License-Identifier: GPL-2.0
/*
 * wmt_setup - configure the MediaTek WMT/STP BT interface for musicOS.
 *
 * The stock Sony userspace does this before loading the patch; the open
 * hci_stp POC needs the same HIF info (STP_BTIF_FULL + WMT_FM_COMM) and the
 * patch directory.  /dev/stpwmtA is a kernel char device, not Sony code.
 *
 * This is a temporary POC helper; it does not write NVRAM or /data.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>

#define WMT_IOC_MAGIC 0xa0
#define WMT_IOCTL_SET_PATCH_NAME  _IOW(WMT_IOC_MAGIC, 4, char *)
#define WMT_IOCTL_SET_STP_MODE    _IOW(WMT_IOC_MAGIC, 5, int)
#define WMT_IOCTL_WMT_CFG_NAME    _IOWR(WMT_IOC_MAGIC, 21, char *)

#define WMT_HIF_BT_FULL 0x23 /* STP_BTIF_FULL | (WMT_FM_COMM << 4) */

int main(int argc, char **argv)
{
	const char *patch_dir = argc > 1 ? argv[1] : "/system/etc/firmware/";
	const char *dev = "/dev/stpwmtA";
	char cfg[256];
	int fd, ret;

	fd = open(dev, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "wmt_setup: open %s: %s\n", dev, strerror(errno));
		return 2;
	}

	ret = ioctl(fd, WMT_IOCTL_SET_STP_MODE, WMT_HIF_BT_FULL);
	printf("wmt_setup: SET_STP_MODE(0x%x) = %d (%s)\n",
	       WMT_HIF_BT_FULL, ret, ret < 0 ? strerror(errno) : "ok");
	if (ret < 0) {
		close(fd);
		return 1;
	}

	ret = ioctl(fd, WMT_IOCTL_SET_PATCH_NAME, (char *)patch_dir);
	printf("wmt_setup: SET_PATCH_NAME(%s) = %d (%s)\n",
	       patch_dir, ret, ret < 0 ? strerror(errno) : "ok");

	snprintf(cfg, sizeof(cfg), "%sWMT_SOC.cfg", patch_dir);
	ret = ioctl(fd, WMT_IOCTL_WMT_CFG_NAME, cfg);
	printf("wmt_setup: SET_CFG_NAME(%s) = %d (%s)\n",
	       cfg, ret, ret < 0 ? strerror(errno) : "ok");

	close(fd);
	return 0;
}
