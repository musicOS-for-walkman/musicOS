#ifndef MUSICOS_HOST
#include "daemon/usbdac/uac_state.h"
#include "daemon/audio/audio.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef MUSICOS_HOST
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <linux/netlink.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif


int netlink_open(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC,
                    NETLINK_UAC2);
    if (fd < 0) {
        uac_log("netlink socket: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    sa.nl_pid = (unsigned)getpid();
    sa.nl_groups = 1;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        uac_log("netlink bind pid=%u: %s", (unsigned)getpid(), strerror(errno));
        sa.nl_pid = 0;
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
            uac_log("netlink bind auto: %s", strerror(errno));
            close(fd);
            return -1;
        }
    }
    uac_log("netlink up fd=%d", fd);
    return fd;
}

void netlink_close(void) {
    if (g.netlink >= 0) {
        close(g.netlink);
        g.netlink = -1;
    }
}

void handle_uac_event(const char *action, const char *format,
                             int freq, int bits) {
    if (!action[0]) return;
    if (!strcmp(action, "STOP")) {
        if (g.streaming) {
            close_stream();
            uac_log("host stop");
        }
        pthread_mutex_lock(&g.mu);
        if (g.st.state == USB_DAC_STREAMING || g.st.state == USB_DAC_ERROR)
            g.st.state = USB_DAC_READY;
        g.st.error[0] = 0;
        pthread_mutex_unlock(&g.mu);
        return;
    }
    if (strcmp(action, "PLAY")) return;
    if (strcmp(format, "PCM")) {
        if (g.streaming) close_stream();
        char msg[96];
        snprintf(msg, sizeof(msg), "@i18n:UAC_NON_PCM_FMT|%s",
                 format[0] ? format : "@i18n:UAC_NON_PCM");
        stream_error(msg);
        return;
    }
    if (freq <= 0) {
        stream_error("@i18n:UAC_NO_RATE");
        return;
    }
    if (g.streaming && g.rate == freq && g.host_bits == bits) {
        /* Duplicate PLAY; keep the current stream. */
        return;
    }
    enter_stream(freq, bits);
}

void netlink_drain(void) {
    char buf[2048];
    for (;;) {
        ssize_t r = recv(g.netlink, buf, sizeof(buf), MSG_DONTWAIT);
        if (r == 0) break;
        if (r < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            uac_log("netlink recv: %s", strerror(errno));
            break;
        }
        for (struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
             NLMSG_OK(nlh, (int)r); nlh = NLMSG_NEXT(nlh, r)) {
            int len = (int)nlh->nlmsg_len - NLMSG_HDRLEN;
            if (len <= 0 || len > 1024) continue;
            char text[1025];
            memcpy(text, NLMSG_DATA(nlh), (size_t)len);
            text[len] = 0;

            char action[16] = "", format[16] = "";
            int freq = 0, bits = 0;
            char *save = NULL;
            for (char *line = strtok_r(text, "\n", &save); line;
                 line = strtok_r(NULL, "\n", &save)) {
                size_t l = strlen(line);
                while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == ' '))
                    line[--l] = 0;
                if (!strncmp(line, "ACTION=", 7))
                    snprintf(action, sizeof(action), "%s", line + 7);
                else if (!strncmp(line, "FORMAT=", 7))
                    snprintf(format, sizeof(format), "%s", line + 7);
                else if (!strncmp(line, "FREQ=", 5))
                    freq = atoi(line + 5);
                else if (!strncmp(line, "BITWIDTH=", 9))
                    bits = atoi(line + 9);
            }
            handle_uac_event(action, format, freq, bits);
        }
    }
}

#endif /* !MUSICOS_HOST */
