/* frontend/src/mf_ops.c - per-instance operation ledger (spec E03).
 *
 * The SDK assigns an op_id to every mutating command and remembers the
 * terminal state.  A reply that is still `pending`, a truncated reply or a
 * reconnected stream is resolved through the daemon's `system.op_result`
 * method on a timer, never by blocking and never by replaying the write.
 */
#include "mf_internal.h"

#include <stdio.h>
#include <string.h>

static bool terminal(MfOpState state) {
    return state != MF_OP_PENDING && state != MF_OP_UNKNOWN;
}

MfOpSlot *mf__op_find(MfClient *mf, MfOpId id) {
    if (id == 0) return NULL;
    for (int i = 0; i < MF_MAX_OPS; i++)
        if (mf->ops[i].used && mf->ops[i].id == id) return &mf->ops[i];
    return NULL;
}

MfOpSlot *mf__op_find_str(MfClient *mf, const char *id_str) {
    if (!id_str || !id_str[0]) return NULL;
    for (int i = 0; i < MF_MAX_OPS; i++)
        if (mf->ops[i].used && !strcmp(mf->ops[i].id_str, id_str))
            return &mf->ops[i];
    return NULL;
}

MfOpSlot *mf__op_new(MfClient *mf, const char *method, char *id_out,
                     size_t id_cap) {
    MfOpSlot *slot = NULL;
    for (int i = 0; i < MF_MAX_OPS; i++) {
        if (!mf->ops[i].used) {
            slot = &mf->ops[i];
            break;
        }
    }
    if (!slot) {
        /* Recycle the oldest terminal entry; a pending one is never evicted
         * because its outcome may still arrive. */
        uint32_t oldest = 0;
        for (int i = 0; i < MF_MAX_OPS; i++) {
            if (!terminal(mf->ops[i].state)) continue;
            if (!slot || (int32_t)(mf->ops[i].created_ms - oldest) < 0) {
                slot = &mf->ops[i];
                oldest = mf->ops[i].created_ms;
            }
        }
    }
    if (!slot) return NULL;
    memset(slot, 0, sizeof(*slot));
    slot->used = true;
    slot->id = ++mf->next_op;
    if (slot->id == 0) slot->id = ++mf->next_op;
    snprintf(slot->id_str, sizeof(slot->id_str), "mf-%016llx%016llx",
             (unsigned long long)mf->op_salt,
             (unsigned long long)slot->id);
    snprintf(slot->method, sizeof(slot->method), "%s", method ? method : "");
    snprintf(slot->daemon_instance, sizeof(slot->daemon_instance), "%s",
             mf->view.commit.daemon_instance);
    slot->state = MF_OP_PENDING;
    slot->code = MF_OK;
    slot->created_ms = mf__now(mf);
    slot->next_poll_ms = slot->created_ms;
    slot->deadline_ms = slot->created_ms + MF_OP_BUDGET_MS;
    slot->wire_sent = false;
    if (id_out && id_cap) snprintf(id_out, id_cap, "%s", slot->id_str);
    return slot;
}

/* A terminal domain write (applied or rejected) makes the corresponding cached
 * snapshot potentially stale immediately; queue a throttled refresh so a
 * rejected optimistic update is retracted without waiting for the periodic
 * round-robin. */
static void note_command_refresh(MfClient *mf, const char *method) {
    if (!method) return;
    MfRefreshTarget target;
    if (!strncmp(method, "storage.", 8)) target = MF_REFRESH_STORAGE;
    else if (!strncmp(method, "btsink.", 7)) target = MF_REFRESH_BTSINK;
    else if (!strncmp(method, "usbdac.", 7)) target = MF_REFRESH_USBDAC;
    else if (!strncmp(method, "bt.", 3)) target = MF_REFRESH_BT;
    else if (!strncmp(method, "wifi.", 5)) target = MF_REFRESH_WIFI;
    else if (!strncmp(method, "airplay.", 8)) target = MF_REFRESH_AIRPLAY;
    else if (!strncmp(method, "web.", 4)) target = MF_REFRESH_WEB;
    else if (!strncmp(method, "eq.", 3)) target = MF_REFRESH_EQ;
    else if (!strncmp(method, "display.", 8)) target = MF_REFRESH_DISPLAY;
    else if (!strncmp(method, "region.", 7)) target = MF_REFRESH_REGION;
    else if (!strncmp(method, "settings.", 9)) target = MF_REFRESH_SETTINGS;
    else if (!strncmp(method, "power.", 6)) target = MF_REFRESH_POWER;
    else if (!strncmp(method, "route.", 6) || !strncmp(method, "audio.", 6))
        target = MF_REFRESH_ROUTE;
    else if (!strncmp(method, "library.", 8)) target = MF_REFRESH_LIBRARY;
    else return;
    mf__request_refresh(mf, target);
}

void mf__op_set(MfClient *mf, MfOpSlot *slot, MfOpState state, MfError code,
                const char *code_name, const char *message) {
    if (!slot) return;
    slot->state = state;
    slot->code = code;
    if (code_name)
        snprintf(slot->code_name, sizeof(slot->code_name), "%s", code_name);
    else
        snprintf(slot->code_name, sizeof(slot->code_name), "%s",
                 mf_error_name(code));
    snprintf(slot->message, sizeof(slot->message), "%s",
             message ? message : "");
    if (terminal(state)) slot->poll_armed = false;
    if (terminal(state)) note_command_refresh(mf, slot->method);

    MfEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = MF_EV_OP_RESULT;
    ev.seq = mf->view.seq;
    ev.u.op_result.op_id = slot->id;
    ev.u.op_result.state = state;
    ev.u.op_result.error_code = (int32_t)code;
    snprintf(ev.u.op_result.error_name, sizeof(ev.u.op_result.error_name),
             "%s", slot->code_name);
    snprintf(ev.u.op_result.message, sizeof(ev.u.op_result.message), "%s",
             slot->message);
    mf__emit(mf, &ev);
}

void mf__op_tick(MfClient *mf, uint32_t now) {
    for (int i = 0; i < MF_MAX_OPS; i++) {
        MfOpSlot *slot = &mf->ops[i];
        if (!slot->used || slot->state != MF_OP_PENDING) continue;
        if ((int32_t)(now - slot->deadline_ms) >= 0) {
            mf__op_set(mf, slot, MF_OP_OUTCOME_UNKNOWN,
                       MF_ERR_OUTCOME_UNKNOWN, "OUTCOME_UNKNOWN",
                       "operation result expired");
            continue;
        }
        if (!slot->poll_armed || !mf->tp_open || !mf->hello_done) continue;
        if ((int32_t)(now - slot->next_poll_ms) < 0) continue;
        char params[96];
        snprintf(params, sizeof(params), "{\"op_id\":\"%s\"}", slot->id_str);
        MfError rc = mf__enqueue(mf, MF_REQ_OP_RESULT, slot->id,
                                 slot->id_str, "system.op_result", params);
        slot->next_poll_ms = now + MF_OP_POLL_INTERVAL_MS;
        if (rc != MF_OK) continue;
    }
}

void mf__op_on_disconnect(MfClient *mf, const char *why) {
    bool can_reopen = mf && mf->tp.reopen != NULL;
    for (int i = 0; i < MF_MAX_OPS; i++) {
        MfOpSlot *slot = &mf->ops[i];
        if (!slot->used || slot->state != MF_OP_PENDING) continue;
        if (!slot->wire_sent) {
            mf__op_set(mf, slot, MF_OP_REJECTED, MF_ERR_NOT_CONNECTED,
                       "NOT_CONNECTED",
                       why ? why : "connection lost before request was sent");
        } else if (!can_reopen) {
            mf__op_set(mf, slot, MF_OP_OUTCOME_UNKNOWN,
                       MF_ERR_OUTCOME_UNKNOWN, "OUTCOME_UNKNOWN",
                       why ? why : "connection lost before the result arrived");
        } else {
            /* Keep pending so the post-reconnect handshake can query
             * system.op_result on the same daemon instance. */
            slot->poll_armed = true;
        }
    }
}

void mf__op_on_hello(MfClient *mf) {
    if (!mf) return;
    uint32_t now = mf__now(mf);
    for (int i = 0; i < MF_MAX_OPS; i++) {
        MfOpSlot *slot = &mf->ops[i];
        if (!slot->used || slot->state != MF_OP_PENDING) continue;
        if (slot->daemon_instance[0] &&
            strcmp(slot->daemon_instance, mf->hello.daemon_instance) != 0) {
            mf__op_set(mf, slot, MF_OP_OUTCOME_UNKNOWN,
                       MF_ERR_OUTCOME_UNKNOWN, "OUTCOME_UNKNOWN",
                       "daemon instance changed; operation outcome unknown");
        } else {
            slot->poll_armed = true;
            slot->next_poll_ms = now;
        }
    }
}

void mf__op_fail_all(MfClient *mf, MfOpState state, const char *why) {
    for (int i = 0; i < MF_MAX_OPS; i++) {
        MfOpSlot *slot = &mf->ops[i];
        if (!slot->used || slot->state != MF_OP_PENDING) continue;
        mf__op_set(mf, slot, state, MF_ERR_OUTCOME_UNKNOWN, "OUTCOME_UNKNOWN",
                   why ? why : "connection lost before the result arrived");
    }
}
