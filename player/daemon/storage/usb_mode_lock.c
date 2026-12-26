/* usb_mode_lock.c - cross-process ownership of the USB gadget.
 *
 * See storage.h for the contract: one flock'ed file decides which feature owns
 * /sys/class/android_usb (UMS or USB DAC), and the recovery scripts probe it
 * with `usb-mode-busy --owner`.  It lives in its own unit because it shares no
 * state with the rest of storage.c and storage.c sits on the A10 line ratchet.
 */
#include "storage.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define USB_MODE_LOCK "/run/musicos/usb-mode.lock"

int usb_mode_lock_acquire(const char *owner) {
    if (mkdir("/run/musicos", 0755) != 0 && errno != EEXIST) return -1;
    int fd = open(USB_MODE_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    /* A release that races a late reader (`usb-mode-busy --owner` runs twice a
     * second) can lose the lock for one attempt; retry briefly instead of
     * failing the whole mode switch (2026-11-26 review P1-04). */
    int rc = 0;
    for (int attempt = 0; attempt < 3; attempt++) {
        rc = flock(fd, LOCK_EX | LOCK_NB);
        if (rc == 0) break;
        if (errno != EWOULDBLOCK && errno != EINTR) break;
        struct timespec ts = { 0, 10 * 1000 * 1000 };   /* 10 ms */
        nanosleep(&ts, NULL);
    }
    if (rc != 0) {
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0)
        (void)write(fd, owner ? owner : "usb", strlen(owner ? owner : "usb"));
    return fd;
}

void usb_mode_lock_release(int fd) {
    if (fd < 0) return;
    (void)flock(fd, LOCK_UN);
    close(fd);
}
