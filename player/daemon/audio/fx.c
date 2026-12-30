/* daemon/audio/fx.c - the effect helper processes; see fx.h.
 *
 * Each helper has one slot.  Starting takes up to a second (the stock library
 * is large), so it runs on its own thread; the audio threads only ever talk to
 * a helper that is ready, with a deadline shorter than the output buffer.
 */
#define _GNU_SOURCE
#include "daemon/audio/fx.h"
#include "shared/fsutil.h"
#include "shared/log.h"
#include "shared/wire/fx_proto.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define START_MS   4000
#define CONFIG_MS  500
#define RETRY_MS   5000     /* wait this long after a failure */
#define MAX_FAILS  5        /* in a row; then only a switch-on tries again */
#define GOOD_BLOCKS 1000    /* this much audio clears the failure count */

/* Sony's library needs the stock glibc, installed with the Bluetooth stack. */
#define STOCK_LIBC "/opt3/musicOS/data/bt/lib"
#define STOCK_LIBS STOCK_LIBC ":/system/vendor/sony/lib:/system/lib"

typedef enum { SL_IDLE = 0, SL_STARTING, SL_READY, SL_FAILED } SlotState;

typedef struct {
    const char *name;
    int deadline_ms;        /* one block */
    double headroom_db;     /* effects raise peaks; see NOTES in fx_stage.c */
    pthread_mutex_t mu;
    pthread_cond_t cv;
    SlotState state;
    int want;
    int fd;
    pid_t pid;
    int rate, block;
    unsigned seq;
    int fails;
    unsigned good;
    long long failed_at;
    uint8_t packet[sizeof(FxMsg) + FX_MAX_FRAMES * 8];
} Slot;

static Slot g_slot[FX_COUNT] = {
    [FX_VINYL] = { .name = "vinyl", .deadline_ms = 60, .headroom_db = -0.5,
                   .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER,
                   .fd = -1, .pid = -1 },
    [FX_DSEE] = { .name = "dsee", .deadline_ms = 300, .headroom_db = -2.0,
                  .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER,
                  .fd = -1, .pid = -1 },
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void end_process(int fd, pid_t pid) {
    if (fd >= 0) close(fd);
    if (pid > 0) {
        kill(pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) { }
    }
}

/* Caller holds mu. */
static void drop_locked(Slot *s, SlotState next) {
    end_process(s->fd, s->pid);
    s->fd = -1;
    s->pid = -1;
    s->rate = s->block = 0;
    s->state = next;
    if (next == SL_FAILED) {
        s->fails++;
        s->good = 0;
        s->failed_at = now_ms();
    }
    pthread_cond_broadcast(&s->cv);
}

/* One request, one reply.  Returns the reply's payload bytes or -1. */
static int exchange(int fd, unsigned seq, FxMsg *m, const void *data, size_t len,
                    uint8_t *packet, size_t cap, int timeout_ms) {
    m->magic = FX_MAGIC;
    m->seq = seq;
    m->status = 0;
    struct iovec v[2] = { { m, sizeof(*m) }, { (void *)(uintptr_t)data, len } };
    struct msghdr h;
    memset(&h, 0, sizeof(h));
    h.msg_iov = v;
    h.msg_iovlen = len ? 2 : 1;
    if (sendmsg(fd, &h, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) return -1;
    long long end = now_ms() + timeout_ms;
    for (;;) {
        long long left = end - now_ms();
        if (left < 0) left = 0;
        struct pollfd p = { fd, POLLIN, 0 };
        int rc = poll(&p, 1, (int)left);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return -1;
        ssize_t n = recv(fd, packet, cap, MSG_DONTWAIT);
        if (n < (ssize_t)sizeof(*m)) return -1;
        memcpy(m, packet, sizeof(*m));
        if (m->magic != FX_MAGIC || m->seq != seq || m->status != 0) return -1;
        return (int)(n - (ssize_t)sizeof(*m));
    }
}

#ifdef MUSICOS_WASM
/* No processes in the browser: the effects are shown as unavailable. */
static int launch(const char *name, int *out_fd, pid_t *out_pid) {
    (void)name; (void)out_fd; (void)out_pid;
    return -1;
}
#else
static pid_t spawn_helper(const char *name, const char *sock) {
    /* Tests and the desktop build name their own helper. */
    const char *env = getenv("MUSICOS_FX");
    if (env && env[0]) {
        char *argv[] = { (char *)env, (char *)name, (char *)sock, NULL };
        return proc_spawn(env, argv, 0);
    }
#ifdef MUSICOS_HOST
    return -1;
#else
    char *argv[] = { STOCK_LIBC "/ld-linux-armhf.so.3", "--library-path", STOCK_LIBS,
                     "/usr/bin/musicos-fx", (char *)name, (char *)sock, NULL };
    if (access(argv[0], X_OK) != 0 || access(argv[3], R_OK) != 0 ||
        access("/system/vendor/sony/lib/libSoundServiceFw.so", R_OK) != 0) return -1;
    return proc_spawn(argv[0], argv, 0);
#endif
}

/* Start one helper and shake hands.  Holds no lock. */
static int launch(const char *name, int *out_fd, pid_t *out_pid) {
    static unsigned serial;
    struct sockaddr_un a;
    char sock[64];
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    snprintf(sock, sizeof(sock), "musicos-fx-%d-%s-%u", (int)getpid(), name,
             __sync_add_and_fetch(&serial, 1));
    memcpy(a.sun_path + 1, sock, strlen(sock));
    socklen_t alen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(sock));
    int lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (lfd < 0) return -1;
    int fd = -1;
    pid_t pid = -1;
    if (bind(lfd, (struct sockaddr *)&a, alen) != 0 || listen(lfd, 1) != 0) goto fail;
    pid = spawn_helper(name, sock);
    if (pid <= 0) goto fail;
    struct pollfd p = { lfd, POLLIN, 0 };
    if (poll(&p, 1, START_MS) <= 0) goto fail;
    fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
    struct ucred peer;
    socklen_t plen = sizeof(peer);
    if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &plen) != 0 ||
        peer.pid != pid) goto fail;
    FxMsg m = { .op = FX_OP_HELLO };
    uint8_t reply[sizeof(FxMsg)];
    if (exchange(fd, 0, &m, NULL, 0, reply, sizeof(reply), START_MS) < 0) goto fail;
    close(lfd);
    *out_fd = fd;
    *out_pid = pid;
    return 0;
fail:
    close(lfd);
    end_process(fd, pid);
    return -1;
}
#endif

static void *start_thread(void *arg) {
    Slot *s = (Slot *)arg;
    int fd = -1;
    pid_t pid = -1;
    long long t0 = now_ms();
    int rc = launch(s->name, &fd, &pid);
    pthread_mutex_lock(&s->mu);
    s->fd = fd;
    s->pid = pid;
    if (!s->want) {
        drop_locked(s, SL_IDLE);
    } else if (rc != 0) {
        drop_locked(s, SL_FAILED);
        LOG_I("fx", "%s helper did not start\n", s->name);
    } else {
        s->state = SL_READY;
        pthread_cond_broadcast(&s->cv);
        LOG_I("fx", "%s helper ready pid=%d in %lld ms\n", s->name, (int)pid,
              now_ms() - t0);
    }
    pthread_mutex_unlock(&s->mu);
    return NULL;
}

/* Caller holds mu. */
static void start_locked(Slot *s) {
    pthread_t t;
    s->state = SL_STARTING;
    if (pthread_create(&t, NULL, start_thread, s) != 0) {
        drop_locked(s, SL_FAILED);
        return;
    }
    pthread_detach(t);
}

void fx_client_want(FxKind kind, int on) {
    Slot *s = &g_slot[kind];
    pthread_mutex_lock(&s->mu);
    if (on && !s->want) s->fails = 0;
    s->want = on ? 1 : 0;
    if (!on) {
        if (s->state != SL_STARTING) drop_locked(s, SL_IDLE);
    } else if (s->state == SL_IDLE || (s->state == SL_FAILED && !s->fails)) {
        start_locked(s);
    }
    pthread_mutex_unlock(&s->mu);
}

int fx_client_ready(FxKind kind, int wait_ms) {
    Slot *s = &g_slot[kind];
    pthread_mutex_lock(&s->mu);
    if (s->want && s->state == SL_FAILED && s->fails < MAX_FAILS &&
        now_ms() - s->failed_at >= RETRY_MS)
        start_locked(s);
    if (wait_ms > 0 && s->state == SL_STARTING) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        long long ns = ts.tv_nsec + (long long)wait_ms * 1000000;
        ts.tv_sec += (time_t)(ns / 1000000000);
        ts.tv_nsec = (long)(ns % 1000000000);
        while (s->state == SL_STARTING &&
               pthread_cond_timedwait(&s->cv, &s->mu, &ts) == 0) { }
    }
    int ready = s->want && s->state == SL_READY;
    pthread_mutex_unlock(&s->mu);
    return ready;
}

int fx_client_failed(FxKind kind) {
    Slot *s = &g_slot[kind];
    pthread_mutex_lock(&s->mu);
    int failed = s->state == SL_FAILED;
    pthread_mutex_unlock(&s->mu);
    return failed;
}

static int control(FxKind kind, FxMsg *m) {
    Slot *s = &g_slot[kind];
    pthread_mutex_lock(&s->mu);
    int rc = -1;
    if (s->state == SL_READY) {
        int variant = m->variant, rate = m->rate;
        rc = exchange(s->fd, ++s->seq, m, NULL, 0, s->packet, sizeof(s->packet),
                      CONFIG_MS) < 0 ? -1 : 0;
        if (rc != 0) {
            LOG_I("fx", "%s control %u failed (status %d)\n", s->name, m->op, m->status);
            drop_locked(s, SL_FAILED);
        } else if (m->op == FX_OP_CONFIG) {
            s->rate = rate;
            s->block = fx_block_frames(rate);
            LOG_I("fx", "%s type %d, %d -> %d Hz\n", s->name, variant, rate, m->rate);
        }
    }
    pthread_mutex_unlock(&s->mu);
    return rc;
}

int fx_client_config(FxKind kind, int variant, int rate) {
    FxMsg m = { .op = FX_OP_CONFIG, .variant = variant, .rate = rate };
    return control(kind, &m);
}

int fx_client_reset(FxKind kind) {
    FxMsg m = { .op = FX_OP_RESET };
    return control(kind, &m);
}

static int32_t to_s32(float v) {
    if (!(v > -1.0f)) return v == v ? INT32_MIN : 0;    /* NaN becomes silence */
    if (v >= 1.0f) return INT32_MAX;
    return (int32_t)(v * 2147483648.0f);
}

int fx_client_process(FxKind kind, const int32_t *in, int32_t *out) {
    /* 10^(headroom/20) / 2^31, filled on first use; both writers agree. */
    static float gain[FX_COUNT];
    Slot *s = &g_slot[kind];
    if (gain[kind] == 0.0f)
        gain[kind] = (float)(__builtin_pow(10.0, s->headroom_db / 20.0) / 2147483648.0);
    float g = gain[kind];
    float data[FX_MAX_FRAMES * 2];
    pthread_mutex_lock(&s->mu);
    int frames = -1;
    if (s->state == SL_READY && s->block > 0) {
        int n = s->block * 2;
        for (int i = 0; i < n; i++) data[i] = (float)in[i] * g;
        FxMsg m = { .op = FX_OP_PROCESS, .frames = s->block };
        int bytes = exchange(s->fd, ++s->seq, &m, data, (size_t)n * sizeof(float),
                             s->packet, sizeof(s->packet), s->deadline_ms);
        if (bytes > 0 && m.frames > 0 && m.frames <= FX_MAX_FRAMES &&
            bytes == m.frames * 8) {
            const uint8_t *src = s->packet + sizeof(FxMsg);
            memcpy(data, src, (size_t)bytes);
            for (int i = 0; i < m.frames * 2; i++) out[i] = to_s32(data[i]);
            frames = m.frames;
            if (++s->good >= GOOD_BLOCKS) s->fails = 0;
        } else {
            LOG_I("fx", "%s helper lost (status %d); playing without it\n", s->name,
                  m.status);
            drop_locked(s, SL_FAILED);
        }
    }
    pthread_mutex_unlock(&s->mu);
    return frames;
}

void fx_client_shutdown(void) {
    for (int k = 0; k < FX_COUNT; k++) fx_client_want((FxKind)k, 0);
    for (int k = 0; k < FX_COUNT; k++) {
        Slot *s = &g_slot[k];
        for (int i = 0; i < 100; i++) {     /* a helper that is still starting */
            pthread_mutex_lock(&s->mu);
            int busy = s->state == SL_STARTING;
            pthread_mutex_unlock(&s->mu);
            if (!busy) break;
            usleep(50000);
        }
    }
}
