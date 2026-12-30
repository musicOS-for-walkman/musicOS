/* Stand-in for musicos-fx in tests/fx_test.c: speaks the same protocol, but
 * vinyl halves the sound and DSEE HX repeats each frame four times.
 * FX_STUB=crash:N / hang:N / nostart misbehaves after N audio blocks. */
#include "shared/wire/fx_proto.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv) {
    static unsigned char buf[sizeof(FxMsg) + FX_MAX_FRAMES * 8];
    static float out[FX_MAX_FRAMES * 2];
    const char *bad = getenv("FX_STUB");
    int crash = bad && sscanf(bad, "crash:%d", &crash) == 1 ? atoi(bad + 6) : -1;
    int hang = bad && !strncmp(bad, "hang:", 5) ? atoi(bad + 5) : -1;
    if (argc != 3 || (bad && !strcmp(bad, "nostart"))) return 1;
    int vinyl = !strcmp(argv[1], "vinyl"), blocks = 0, rate = 0;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, argv[2], strlen(argv[2]));
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (connect(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(argv[2]))) != 0) return 1;
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < (ssize_t)sizeof(FxMsg)) return 0;
        FxMsg m;
        memcpy(&m, buf, sizeof(m));
        size_t len = 0;
        if (m.op == FX_OP_CONFIG) { rate = m.rate; if (!vinyl) m.rate *= 4; }
        if (m.op == FX_OP_PROCESS) {
            if (blocks == crash) abort();
            if (blocks++ == hang) sleep(60);
            const float *in = (const float *)(buf + sizeof(m));
            if (m.frames != fx_block_frames(rate)) m.status = 1;
            int k = vinyl ? 1 : 4;
            for (int i = 0; i < m.frames * k; i++)
                for (int c = 0; c < 2; c++)
                    out[i * 2 + c] = in[i / k * 2 + c] * (vinyl ? 0.5f : 1.0f);
            m.frames *= k;
            len = (size_t)m.frames * 8;
        }
        memcpy(buf, &m, sizeof(m));
        memcpy(buf + sizeof(m), out, len);
        if (send(fd, buf, sizeof(m) + len, 0) < 0) return 0;
    }
}
