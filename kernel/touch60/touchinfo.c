/*
 * touchinfo.c - print EVIOCGABS ranges of an input event node.
 *
 * Used by deploy.sh to read the stock touch driver's raw maxima before the
 * built-in driver is unbound: touch60 must advertise the same range so the
 * player's coordinate mapping stays correct.  On WM1A the running kernel's
 * ts_icx_platform_data layout differs from the OSS header, so the module
 * cannot trust pdata->max_x/max_y and takes them as parameters instead.
 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>

int main(int argc, char **argv)
{
	int fd, i, r;
	char name[64];
	int axes[5] = { ABS_X, ABS_Y, ABS_MT_POSITION_X, ABS_MT_POSITION_Y,
			ABS_PRESSURE };
	const char *n[5] = { "ABS_X", "ABS_Y", "ABS_MT_X", "ABS_MT_Y",
			     "PRESSURE" };

	if (argc < 2)
		return 2;
	fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		perror("open");
		return 1;
	}
	memset(name, 0, sizeof(name));
	if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0)
		strcpy(name, "?");
	printf("name=%s\n", name);
	for (i = 0; i < 5; i++) {
		struct input_absinfo ai;

		memset(&ai, 0, sizeof(ai));
		r = ioctl(fd, EVIOCGABS(axes[i]), &ai);
		printf("%-10s r=%d min=%d max=%d fuzz=%d flat=%d res=%d\n",
		       n[i], r, ai.minimum, ai.maximum, ai.fuzz, ai.flat,
		       ai.resolution);
	}
	close(fd);
	return 0;
}
