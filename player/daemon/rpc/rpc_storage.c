/* core/rpc_storage.c - SD card and USB mass-storage control (ADR-0098 2b).
 *
 * The daemon owns the mount points and the gadget stack, so the settings page
 * asks here instead of calling storage_* itself: the shell has no business
 * running mount(2) or writing /sys/kernel/config.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>

#include "daemon/audio/audio.h"
#include "daemon/core/playback.h"
#include "daemon/core/queue.h"
#include "daemon/rpc/rpc_internal.h"
#include "daemon/library/library.h"
#include "shared/pathcfg.h"
#include "daemon/storage/storage.h"
#include "daemon/web/backend.h"

/* Mounting/unmounting changes what the library can see; the daemon owns both
 * sides of that transaction now (2026-12-03 review P1-07). */
static void rescan_if_idle(void) {
    if (!library_scanning()) library_rescan();
}

static void remount_and_rescan(void) {
    if (storage_sd_present() && !storage_sd_mounted()) (void)storage_sd_mount();
    rescan_if_idle();
}

static void fail(const char **code, const char **msg, const char *c,
                 const char *m) {
    if (code) *code = c;
    if (msg) *msg = m;
}

int rpc_m_storage_get(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c; (void)params; (void)code; (void)msg;
    unsigned long long iused = 0, itotal = 0;
    unsigned long long sused = 0, stotal = 0;
    storage_usage(0, &iused, &itotal);
    storage_usage(1, &sused, &stotal);
    json_obj_open(out, NULL);
    json_bool(out, "sd_present", storage_sd_present() != 0);
    json_bool(out, "sd_mounted", storage_sd_mounted() != 0);
    json_int(out, "auto_mount", storage_auto_mount_get());
    json_bool(out, "adbd_running", storage_adbd_running() != 0);
    json_bool(out, "usb_present", storage_usb_present() != 0);
    json_bool(out, "ums_supported", storage_ums_supported() != 0);
    json_bool(out, "ums_active", storage_ums_active() != 0);
    json_obj_open(out, "internal");
    json_num(out, "used", (double)iused);
    json_num(out, "total", (double)itotal);
    json_obj_close(out);
    json_obj_open(out, "sd");
    json_num(out, "used", (double)sused);
    json_num(out, "total", (double)stotal);
    json_obj_close(out);
    json_obj_close(out);
    return 0;
}

int rpc_m_storage_mount(RpcServer *srv, RpcClient *c, const JsonVal *params,
                        JsonWriter *out, const char **code,
                        const char **msg) {
    (void)srv; (void)c; (void)params;
    if (storage_ums_active()) {
        fail(code, msg, "BUSY", "USB mass storage is active");
        return -1;
    }
    if (!storage_sd_present()) {
        fail(code, msg, "NOT_FOUND", "no card inserted");
        return -1;
    }
    if (library_scanning()) {
        fail(code, msg, "BUSY", "library scan in progress");
        return -1;
    }
    int rc = storage_sd_mount();
    if (rc < 0 && !storage_sd_mounted()) {
        fail(code, msg, "IO_ERROR", "mount failed");
        return -1;
    }
    rescan_if_idle();
    json_obj_open(out, NULL);
    json_bool(out, "mounted", storage_sd_mounted() != 0);
    json_obj_close(out);
    return 0;
}

int rpc_m_storage_unmount(RpcServer *srv, RpcClient *c, const JsonVal *params,
                          JsonWriter *out, const char **code,
                          const char **msg) {
    (void)srv; (void)c; (void)params;
    if (storage_ums_active()) {
        fail(code, msg, "BUSY", "USB mass storage is active");
        return -1;
    }
    if (library_scanning()) {
        fail(code, msg, "BUSY", "library scan in progress");
        return -1;
    }
    /* Stop the engine before unmounting: the writer still holds the file on
     * the SD card (fix review P1-07).  Only drop the SD root from SQLite after
     * the unmount actually succeeds so a busy unmount never wipes the DB. */
    audio_stop();
    web_backend_quiesce_sync(srv, 2000);
    int rc = storage_sd_unmount();
    if (rc < 0 && storage_sd_mounted()) {
        web_backend_resume_storage();
        rpc_web_emit_changed(srv);
        fail(code, msg, "IO_ERROR", "unmount failed");
        return -1;
    }
    web_backend_resume_storage();
    rpc_web_emit_changed(srv);
    if (library_drop_root(music_sd_root()) < 0) {
        fail(code, msg, "IO_ERROR", "cannot drop the SD library root");
        return -1;
    }
    /* The queue may still reference rows of the dropped root; publishing the
     * new library with the old queue would be a mixed commit point (V01). */
    core_queue_reset(srv->core);
    rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
    json_obj_open(out, NULL);
    json_bool(out, "mounted", storage_sd_mounted() != 0);
    json_obj_close(out);
    return 0;
}

int rpc_m_storage_set_auto_mount(RpcServer *srv, RpcClient *c,
                                 const JsonVal *params, JsonWriter *out,
                                 const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *onv = params ? json_get(params, "on") : NULL;
    if (!onv || (onv->type != JSON_BOOL && onv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "on must be a boolean");
        return -1;
    }
    int on = (onv->type == JSON_BOOL ? onv->bval : onv->num != 0) ? 1 : 0;
    storage_auto_mount_set(on);
    json_obj_open(out, NULL);
    json_int(out, "auto_mount", storage_auto_mount_get());
    json_obj_close(out);
    return 0;
}

/* The gadget has to unmount the card first, so the error string matters: the
 * page shows it verbatim in the toast. */
int rpc_m_storage_ums(RpcServer *srv, RpcClient *c, const JsonVal *params,
                      JsonWriter *out, const char **code, const char **msg) {
    (void)srv; (void)c;
    const JsonVal *onv = params ? json_get(params, "on") : NULL;
    if (!onv || (onv->type != JSON_BOOL && onv->type != JSON_NUM)) {
        fail(code, msg, "BAD_PARAMS", "on must be a boolean");
        return -1;
    }
    if (!storage_ums_supported()) {
        fail(code, msg, "NOT_SUPPORTED", "no USB gadget stack");
        return -1;
    }
    char err[192] = "";
    int want_on = onv->type == JSON_BOOL ? onv->bval : onv->num != 0;
    if (want_on) {
        /* The gadget needs the card unmounted first; drop the SD library root
         * only after UMS actually starts so a failed unmount/start leaves the
         * existing library DB intact. */
        if (library_scanning()) {
            fail(code, msg, "BUSY", "library scan in progress");
            return -1;
        }
        audio_stop();
        web_backend_quiesce_sync(srv, 2000);
        if (storage_sd_mounted() && storage_sd_unmount() != 0) {
            web_backend_resume_storage();
            rpc_web_emit_changed(srv);
            fail(code, msg, "IO_ERROR", "cannot unmount the SD card");
            return -1;
        }
    }
    int rc = want_on ? storage_ums_start(err, sizeof(err))
                     : storage_ums_stop(err, sizeof(err));
    if (rc == 0 && want_on) (void)library_drop_root(music_sd_root());
    if (rc == 0 && !want_on) {
        remount_and_rescan();
        web_backend_resume_storage();
    }
    if (rc < 0 && want_on) {
        web_backend_resume_storage();
    }
    rpc_web_emit_changed(srv);
    if (rc < 0 && want_on && !storage_sd_mounted()) {
        (void)storage_sd_mount();
        if (!storage_sd_mounted()) {
            (void)library_drop_root(music_sd_root());
            core_queue_reset(srv->core);
            rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
        }
    }
    if (rc < 0) {
        /* The error string must outlive this frame: dispatch() copies it only
         * after the handler returns (2026-12-03 split review P1-11). */
        static char ums_err[192];
        snprintf(ums_err, sizeof(ums_err), "%s",
                 err[0] ? err : "UMS switch failed");
        fail(code, msg, "IO_ERROR", ums_err);
        return -1;
    }
    /* UMS may have dropped/re-added a root: publish the new library with an
     * empty queue rather than stale indices (spec V01). */
    core_queue_reset(srv->core);
    rpc_server_notify_dirty(srv, CORE_DIRTY_QUEUE | CORE_DIRTY_STATUS);
    json_obj_open(out, NULL);
    json_bool(out, "active", storage_ums_active() != 0);
    json_obj_close(out);
    return 0;
}

const RpcMethod rpc_storage_methods[] = {
    { "storage.get", rpc_m_storage_get },
    { "storage.mount", rpc_m_storage_mount },
    { "storage.unmount", rpc_m_storage_unmount },
    { "storage.set_auto_mount", rpc_m_storage_set_auto_mount },
    { "storage.ums", rpc_m_storage_ums },
    { NULL, NULL }
};
