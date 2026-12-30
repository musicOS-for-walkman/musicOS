/* fx/musicos_fx.c - runs one of the Walkman's own sound effects for musicosd.
 *
 *   musicos-fx vinyl|dsee SOCKET
 *
 * The effect code and its tuning files are loaded from the player's stock
 * /system partition; nothing of Sony's is part of this program.  That library
 * needs the stock glibc 2.23, so the program is started through that loader
 * (see daemon/audio/fx.c) and is linked without start files: a newer
 * toolchain's crt would ask for symbols the old libc does not have.
 *
 * It is a separate process on purpose: if the library crashes or hangs,
 * musicosd drops it and the music goes on unprocessed.  It exits when the
 * socket closes.  SOCKET is a name in the abstract namespace.
 *
 * Block sizes, struct layouts and call order were worked out by disassembling
 * the stock library and confirmed on a player (RFC-0005).
 */
#include "shared/wire/fx_proto.h"
#include "fx/stock_libc.h"

#define PARAM_DIR "/system/vendor/sony/etc/effector_params"

/* Sony's 100-byte process descriptor. */
typedef struct {
    void *in[10], *out[10];
    u16 channels, in_stride, out_stride, frames;
    u8  in_bits, out_bits, in_format, out_format;
    u16 interleaved, pad;
    u32 rate;
} FxIo;
_Static_assert(sizeof(FxIo) == 100 || sizeof(void *) != 4, "descriptor layout");

typedef struct { u16 id, pad; void *work, *scratch; u32 rest[32]; } FxHandle;
typedef struct { u32 cap, len; char *text; } LibcxxString;   /* long form */

typedef int (*InitFn)(void *, void *, u32, void *, u32);
typedef int (*SetFn)(void *, const void *, u32, u32);
typedef int (*OneFn)(void *);
typedef int (*ExecFn)(void *, void *);
typedef int (*VinylLoadFn)(void *, const void *, const void *, void *, const void *);

static void *g_lib;
static int g_vinyl, g_rate, g_ready;
static FxHandle *g_handle;
static u8 *g_param;
static SetFn g_set; static OneFn g_reset; static ExecFn g_exec;
static float *g_in, *g_out;

/* EffectInitRealVinyl writes past the work size it is told about; the stock
 * service keeps other buffers behind it.  Leave the same kind of slack. */
static void *zalloc(u32 n) {
    void *p = 0;
    n += 128 * 1024;
    if (posix_memalign(&p, 64, n) != 0) _exit(4);
    return memset(p, 0, n);
}

static void *sym(const char *verb) {
    char name[64];
    snprintf(name, sizeof(name), "Effect%s%s", verb, g_vinyl ? "RealVinyl" : "DSX");
    void *p = dlsym(g_lib, name);
    if (!p) _exit(3);
    return p;
}

static int failed(int rc) { return rc & 0xffff; }

static int load_file(const char *name, void *dst, u32 want) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", PARAM_DIR, name);
    int fd = open(path, 0);
    if (fd < 0) return -1;
    u32 got = 0;
    int n;
    while (got < want && (n = read(fd, (u8 *)dst + got, want - got)) > 0) got += (u32)n;
    close(fd);
    return got == want ? 0 : -1;
}

static const LibcxxString *cxx_string(const char *text) {
    static LibcxxString pool[2];
    static char data[2][160];
    static int next;
    int i = next++ & 1;
    snprintf(data[i], sizeof(data[i]), "%s", text);
    pool[i].text = data[i];
    pool[i].len = strlen(data[i]);
    pool[i].cap = sizeof(data[i]) | 1u;
    return &pool[i];
}

static int start(void) {
    g_lib = dlopen("libSoundServiceFw.so", 1);
    if (!g_lib) return 101;
    g_handle = zalloc(sizeof(*g_handle));
    g_param = zalloc(g_vinyl ? 0x1048 : 0x648);
    g_in = zalloc(FX_MAX_FRAMES * 8);
    g_out = zalloc(FX_MAX_FRAMES * 8);
    g_set = (SetFn)sym("SetParam");
    g_reset = (OneFn)sym("Reset");
    g_exec = (ExecFn)sym("Execute");
    InitFn init = (InitFn)sym("Init");
    if (!g_vinyl) g_handle->id = 6000;
    u32 work = g_vinyl ? 0xc340 : 0x56cc, scratch = g_vinyl ? 0x14010 : 0x4000;
    return failed(init(g_handle, zalloc(work), work, zalloc(scratch), scratch));
}

static int load_vinyl(int type) {
    VinylLoadFn load = (VinylLoadFn)dlsym(g_lib,
        "_ZN3pst8services5sound6mobile16VinylParamReader15LoadEffectParam"
        "ERKNSt3__112basic_stringIcNS4_11char_traitsIcEENS4_9allocatorIcEEEE"
        "SC_R25ST_EFFECT_REALVINYL_PARAMRKb");
    static u8 reader[256], debug;
    char row[8];
    if (!load) return 102;
    snprintf(row, sizeof(row), "%d", type);
    return failed(load(reader, cxx_string(PARAM_DIR "/vinylcoeff.csv"),
                       cxx_string(row), g_param, &debug));
}

static int load_dsee(int mode, int rate) {
    char name[40];
    int32_t *p = (int32_t *)g_param, tune[5];
    snprintf(name, sizeof(name), "DseeHxCustom_Mode_%d.bin", mode);
    if (load_file("DseeHxCustom_HP_ICX1280.dcfg", tune, sizeof(tune)) != 0) return 103;
    if (load_file(name, p + 18, 1536) != 0) return 104;
    p[0] = 3; p[1] = 2; p[2] = rate; p[3] = rate * 4;
    p[4] = 16; p[5] = rate; p[6] = -1; p[7] = -1;
    p[8] = tune[0]; p[9] = tune[1]; p[10] = tune[2]; p[11] = 0;
    p[12] = tune[3]; p[13] = tune[4];
    return 0;
}

static int configure(FxMsg *m) {
    int variant = m->variant, rate = m->rate;
    g_ready = 0;
    if (!fx_block_frames(rate)) return 105;
    if (g_vinyl ? (variant < 1 || variant > 4)
                : (variant < 0 || variant > 4 || rate > 48000)) return 106;
    int rc = g_vinyl ? load_vinyl(variant) : load_dsee(variant, rate);
    if (rc) return rc;
    if ((rc = failed(g_set(g_handle, g_param, g_vinyl ? 0x1048 : 0x648, 1)))) return rc;
    if ((rc = failed(g_reset(g_handle)))) return rc;
    g_rate = rate;
    m->rate = g_vinyl ? rate : rate * 4;
    g_ready = 1;
    return 0;
}

static int process(FxMsg *m, u32 bytes) {
    int n = m->frames;
    if (!g_ready || n != fx_block_frames(g_rate) || bytes != (u32)n * 8) return 107;
    FxIo io;
    memset(&io, 0, sizeof(io));
    io.in[0] = g_in; io.out[0] = g_out;
    io.channels = 2; io.in_stride = (u16)(n * 4); io.frames = (u16)n;
    io.in_bits = io.out_bits = 32; io.out_format = 1;   /* 32-bit float */
    io.interleaved = 1; io.rate = (u32)g_rate;
    int rc = failed(g_exec(g_handle, &io));
    if (!rc && !g_vinyl) m->frames = n * 4;
    return rc;
}

typedef struct { void *base; u32 len; } IoVec;
typedef struct { void *name; u32 namelen; IoVec *iov; u32 iovlen; void *ctl; u32 ctllen; int flags; } MsgHdr;

static void serve(int fd) {
    static u8 packet[sizeof(FxMsg) + FX_MAX_FRAMES * 8];
    int hello = 0, broken = 0;
    for (;;) {
        int got = recv(fd, packet, sizeof(packet), 0);
        if (got < (int)sizeof(FxMsg)) _exit(0);     /* musicosd closed it */
        FxMsg *m = (FxMsg *)packet;
        u32 payload = 0;
        if (m->magic != FX_MAGIC) _exit(5);
        if (m->op == FX_OP_HELLO) {
            if (!hello) { hello = 1; broken = start(); }
            m->status = broken;
        } else if (!hello || broken) {
            m->status = 108;
        } else if (m->op == FX_OP_CONFIG) {
            m->status = configure(m);
        } else if (m->op == FX_OP_RESET) {
            m->status = g_ready ? failed(g_reset(g_handle)) : 107;
        } else if (m->op == FX_OP_PROCESS) {
            u32 bytes = (u32)got - (u32)sizeof(FxMsg);
            memcpy(g_in, packet + sizeof(FxMsg), bytes);
            m->status = process(m, bytes);
            if (!m->status) payload = (u32)m->frames * 8;
        } else {
            m->status = 109;
        }
        IoVec v[2] = { { m, sizeof(FxMsg) }, { g_out, payload } };
        MsgHdr h;
        memset(&h, 0, sizeof(h));
        h.iov = v; h.iovlen = payload ? 2 : 1;
        if (sendmsg(fd, &h, 0x4000 /* MSG_NOSIGNAL */) < 0) _exit(0);
    }
}

__attribute__((used)) static void run(u32 *sp) {
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1);
    struct { u16 family; char path[108]; } addr;
    if (argc != 3 || strlen(argv[2]) > 100) _exit(2);
    g_vinyl = !strcmp(argv[1], "vinyl");
    if (!g_vinyl && strcmp(argv[1], "dsee")) _exit(2);
    /* The library prints to stderr/stdout; musicosd's log is not the place. */
    int null = open("/dev/null", 2);
    if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 2) close(null); }
    setpriority(0, 0, -10);     /* the output buffer is only ~100 ms deep */
    memset(&addr, 0, sizeof(addr));
    addr.family = 1;
    memcpy(addr.path + 1, argv[2], strlen(argv[2]));
    int fd = socket(1, 5, 0);   /* AF_UNIX, SOCK_SEQPACKET */
    if (fd < 0 || connect(fd, &addr, 3 + strlen(argv[2])) != 0) _exit(6);
    serve(fd);
}

__attribute__((naked, used)) void _start(void) {
    __asm__("mov r0, sp\n bic sp, sp, #7\n bl run\n");
}
