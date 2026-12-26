/* daemon/rpc/rpc_region.c - timezone, clock format, manual time and NTP sync.
 *
 * The daemon owns region.conf so frontends never touch the data directory
 * directly.  On device, rootfs is read-only so timezone changes persist in
 * /opt3/musicOS/data/region.conf and take effect via TZ + tzset() in both the
 * daemon and frontends.  Manual clock stepping and BusyBox ntpd are guarded
 * out of MUSICOS_HOST builds so desktop tests never alter the host OS clock.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "daemon/rpc/rpc_internal.h"
#include "shared/fsutil.h"
#include "shared/i18n.h"
#include "shared/log.h"
#include "shared/pathcfg.h"
#include "shared/region_config.h"

/* Sane epoch bounds: 2020-01-01 00:00:00 UTC .. 2100-01-01 00:00:00 UTC. */
#define REGION_EPOCH_MIN 1577836800LL
#define REGION_EPOCH_MAX 4102444800LL
#define REGION_NTP_TIMEOUT_MS 12000

static pthread_mutex_t g_ntp_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_ntp_syncing;
static long long g_ntp_last_ok;
static char g_ntp_error[96];

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

static void conf_path(char *out, size_t cap) {
    snprintf(out, cap, "%s/region.conf", music_config_dir());
}

static void load_cfg(RegionConfig *cfg) {
    char path[320];
    region_config_defaults(cfg);
    conf_path(path, sizeof(path));
    (void)region_config_load(path, cfg);
    region_config_clamp(cfg);
}

static void write_region(JsonWriter *out, const RegionConfig *c) {
    int syncing = 0;
    long long last_ok = 0;
    char err[96];
    pthread_mutex_lock(&g_ntp_mu);
    syncing = g_ntp_syncing;
    last_ok = g_ntp_last_ok;
    snprintf(err, sizeof(err), "%s", g_ntp_error);
    pthread_mutex_unlock(&g_ntp_mu);

    json_obj_open(out, NULL);
    json_str(out, "timezone", c->timezone);
    json_str(out, "locale", c->locale);
    json_int(out, "clock_24h", c->clock_24h);
    json_int(out, "ntp_auto", c->ntp_auto);
    json_int(out, "epoch_s", (long long)time(NULL));
    json_int(out, "ntp_syncing", syncing);
    json_int(out, "ntp_last_ok", last_ok);
    json_str(out, "ntp_error", err);
    json_obj_close(out);
}

#ifndef MUSICOS_HOST
static void sync_hwclock(void) {
    static char *const hw_argv[] = { "hwclock", "-w", NULL };
    if (access("/sbin/hwclock", X_OK) == 0)
        (void)proc_run("/sbin/hwclock", hw_argv, PROC_SPAWN_QUIET);
    else if (access("/usr/sbin/hwclock", X_OK) == 0)
        (void)proc_run("/usr/sbin/hwclock", hw_argv, PROC_SPAWN_QUIET);
}

static int run_ntpd_with_timeout(void) {
    const char *bin = NULL;
    char *argv_ntpd[] = {
        "ntpd", "-n", "-q",
        "-p", "ntp.aliyun.com",
        "-p", "pool.ntp.org",
        "-p", "time.cloudflare.com",
        NULL
    };
    char *argv_bb[] = {
        "busybox", "ntpd", "-n", "-q",
        "-p", "ntp.aliyun.com",
        "-p", "pool.ntp.org",
        "-p", "time.cloudflare.com",
        NULL
    };
    char *const *argv = argv_ntpd;
    if (access("/usr/sbin/ntpd", X_OK) == 0) bin = "/usr/sbin/ntpd";
    else if (access("/sbin/ntpd", X_OK) == 0) bin = "/sbin/ntpd";
    else if (access("/usr/bin/ntpd", X_OK) == 0) bin = "/usr/bin/ntpd";
    else if (access("/bin/busybox", X_OK) == 0) {
        bin = "/bin/busybox";
        argv = argv_bb;
    } else {
        return -2;
    }

    pid_t pid = proc_spawn(bin, argv, PROC_SPAWN_QUIET);
    if (pid <= 0) return -1;

    int elapsed = 0;
    int status = 0;
    while (elapsed < REGION_NTP_TIMEOUT_MS) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
        }
        if (r < 0 && errno != EINTR) return -1;
        usleep(100000);
        elapsed += 100;
    }
    (void)kill(pid, SIGTERM);
    for (int i = 0; i < 10; i++) {
        if (waitpid(pid, &status, WNOHANG) == pid) return -3;
        usleep(50000);
    }
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, &status, 0);
    return -3;
}
#endif

static void *ntp_worker(void *arg) {
    (void)arg;
    int ok = 0;
    const char *err = "";
#ifdef MUSICOS_HOST
    /* Desktop builds never step the host OS clock; simulate a quick sync. */
    ok = 1;
#else
    int rc = run_ntpd_with_timeout();
    if (rc == 0) {
        sync_hwclock();
        ok = 1;
    } else if (rc == -2) {
        err = "@i18n:NTP_NO_TOOL";
    } else if (rc == -3) {
        err = "@i18n:NTP_TIMEOUT";
    } else {
        err = "@i18n:NTP_FAILED";
    }
#endif
    pthread_mutex_lock(&g_ntp_mu);
    if (ok) {
        g_ntp_last_ok = (long long)time(NULL);
        g_ntp_error[0] = 0;
    } else {
        snprintf(g_ntp_error, sizeof(g_ntp_error), "%s", err);
    }
    g_ntp_syncing = 0;
    pthread_mutex_unlock(&g_ntp_mu);
    LOG_I("region", "ntp sync finished ok=%d err=%s\n", ok, err);
    return NULL;
}

static int start_ntp_sync(void) {
    pthread_mutex_lock(&g_ntp_mu);
    if (g_ntp_syncing) {
        pthread_mutex_unlock(&g_ntp_mu);
        return 0;
    }
    g_ntp_syncing = 1;
    g_ntp_error[0] = 0;
    pthread_mutex_unlock(&g_ntp_mu);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, ntp_worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_lock(&g_ntp_mu);
        g_ntp_syncing = 0;
        snprintf(g_ntp_error, sizeof(g_ntp_error), "@i18n:NTP_THREAD_ERR");
        pthread_mutex_unlock(&g_ntp_mu);
        return -1;
    }
    return 1;
}

void rpc_region_init(void) {
    RegionConfig cfg;
    load_cfg(&cfg);
    region_config_set_active(&cfg);
    region_config_apply_tz(cfg.timezone);
}

void rpc_region_trigger_ntp_auto(void) {
    RegionConfig cfg;
    load_cfg(&cfg);
    if (!cfg.ntp_auto) return;
    (void)start_ntp_sync();
}

static int rpc_m_region_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code,
                            const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    RegionConfig cfg;
    load_cfg(&cfg);
    write_region(out, &cfg);
    return 0;
}

static int rpc_m_region_set(RpcServer *srv, RpcClient *c, const JsonVal *params,
                            JsonWriter *out, const char **code,
                            const char **msg) {
    (void)srv; (void)c;
    RegionConfig cfg;
    load_cfg(&cfg);

    const JsonVal *tzv = params ? json_get(params, "timezone") : NULL;
    if (tzv) {
        char tz[REGION_TZ_MAX];
        if (!json_str_to(tzv, tz, sizeof(tz)) || !region_config_tz_valid(tz)) {
            fail(code, msg, "BAD_PARAMS", "invalid timezone");
            return -1;
        }
        snprintf(cfg.timezone, sizeof(cfg.timezone), "%s", tz);
    }

    const JsonVal *locv = params ? json_get(params, "locale") : NULL;
    if (locv) {
        char loc[REGION_LOCALE_MAX];
        I18nLang lang = I18N_LANG_ZH_CN;
        if (!json_str_to(locv, loc, sizeof(loc)) ||
            i18n_parse_lang(loc, &lang) != 0) {
            fail(code, msg, "BAD_PARAMS", "invalid locale");
            return -1;
        }
        snprintf(cfg.locale, sizeof(cfg.locale), "%s", i18n_lang_code(lang));
    }

    const JsonVal *c24 = params ? json_get(params, "clock_24h") : NULL;
    if (c24) {
        if (c24->type != JSON_NUM && c24->type != JSON_BOOL) {
            fail(code, msg, "BAD_PARAMS", "clock_24h");
            return -1;
        }
        cfg.clock_24h = (c24->type == JSON_BOOL ? c24->bval : (int)c24->num) ? 1 : 0;
    }

    const JsonVal *ntp = params ? json_get(params, "ntp_auto") : NULL;
    if (ntp) {
        if (ntp->type != JSON_NUM && ntp->type != JSON_BOOL) {
            fail(code, msg, "BAD_PARAMS", "ntp_auto");
            return -1;
        }
        cfg.ntp_auto = (ntp->type == JSON_BOOL ? ntp->bval : (int)ntp->num) ? 1 : 0;
    }

    region_config_clamp(&cfg);
    char path[320];
    conf_path(path, sizeof(path));
    if (region_config_save(path, &cfg) != 0) {
        fail(code, msg, "IO_ERROR", "cannot write region.conf");
        return -1;
    }
    region_config_set_active(&cfg);
    region_config_apply_tz(cfg.timezone);
    write_region(out, &cfg);
    return 0;
}

static int rpc_m_region_set_time(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *ev = params ? json_get(params, "epoch_s") : NULL;
    if (!ev || ev->type != JSON_NUM) {
        fail(code, msg, "BAD_PARAMS", "epoch_s is required");
        return -1;
    }
    long long epoch = (long long)ev->num;
    if (epoch < REGION_EPOCH_MIN || epoch > REGION_EPOCH_MAX) {
        fail(code, msg, "BAD_PARAMS", "epoch_s out of range (2020..2100)");
        return -1;
    }
#ifdef MUSICOS_HOST
    (void)out;
    fail(code, msg, "NOT_SUPPORTED", "cannot set host system clock");
    return -1;
#else
    struct timespec ts;
    ts.tv_sec = (time_t)epoch;
    ts.tv_nsec = 0;
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) {
        fail(code, msg, "IO_ERROR", "clock_settime failed");
        return -1;
    }
    sync_hwclock();
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_int(out, "epoch_s", (long long)time(NULL));
    json_obj_close(out);
    return 0;
#endif
}

static int rpc_m_region_ntp_sync(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg) {
    (void)srv; (void)c; (void)params;
    int rc = start_ntp_sync();
    if (rc == 0) {
        fail(code, msg, "BUSY", "NTP sync already in progress");
        return -1;
    }
    if (rc < 0) {
        fail(code, msg, "INTERNAL", "cannot start NTP sync");
        return -1;
    }
    json_obj_open(out, NULL);
    json_bool(out, "ok", 1);
    json_bool(out, "syncing", 1);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_region_methods[] = {
    { "region.get", rpc_m_region_get },
    { "region.set", rpc_m_region_set },
    { "region.set_time", rpc_m_region_set_time },
    { "region.ntp_sync", rpc_m_region_ntp_sync },
    { NULL, NULL }
};
