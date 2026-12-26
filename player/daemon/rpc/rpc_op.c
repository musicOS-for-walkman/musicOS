/* core/rpc_op.c - bounded per-instance operation ledger (spec E03).
 *
 * An op_id is executed at most once per daemon instance; retries after a
 * short write or reconnect replay the stored terminal result instead of
 * repeating the side effect.  The ledger is in-memory and instance-scoped. */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void hash_bytes(unsigned long long *h, const void *p, size_t n) {
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) {
        *h ^= b[i];
        *h *= 1099511628211ull;
    }
}

static void hash_val(unsigned long long *h, const JsonVal *v) {
    if (!v) return;
    int t = v->type;
    hash_bytes(h, &t, sizeof(t));
    switch (v->type) {
    case JSON_STR: hash_bytes(h, v->str, v->len); break;
    case JSON_NUM: hash_bytes(h, &v->num, sizeof(v->num)); break;
    case JSON_BOOL: hash_bytes(h, &v->bval, sizeof(v->bval)); break;
    case JSON_OBJ:
    case JSON_ARR:
        for (const JsonVal *c = v->child; c; c = c->next) {
            if (c->key) hash_bytes(h, c->key, c->key_len);
            hash_val(h, c);
        }
        break;
    default: break;
    }
}

unsigned long long rpc_op_hash(const JsonVal *params) {
    unsigned long long h = 1469598103934665603ull;
    hash_val(&h, params);
    return h;
}

static RpcOp *find(RpcServer *srv, const char *op) {
    for (int i = 0; i < RPC_OP_SLOTS; i++)
        if (srv->ops[i].state && !strcmp(srv->ops[i].op, op)) return &srv->ops[i];
    return NULL;
}

static RpcOp *slot_new(RpcServer *srv, const char *op, const char *method,
                       unsigned long long hash) {
    RpcOp *r = NULL;
    for (int i = 0; i < RPC_OP_SLOTS; i++) {
        if (!srv->ops[i].state) { r = &srv->ops[i]; break; }
    }
    if (!r) {
        /* Never evict a young/in-flight result: only terminal entries past the
         * retention window may be reused; otherwise reject new operations. */
        uint32_t now = core_now_ms();
        for (int i = 0; i < RPC_OP_SLOTS; i++) {
            RpcOp *c = &srv->ops[i];
            if (c->state >= 2 && (uint32_t)(now - c->done_ms) >= RPC_OP_TTL_MS) {
                r = c;
                break;
            }
        }
        if (!r) return NULL;
        free(r->body);
    }
    memset(r, 0, sizeof(*r));
    snprintf(r->op, sizeof(r->op), "%s", op);
    snprintf(r->method, sizeof(r->method), "%s", method);
    r->params_hash = hash;
    r->state = 1;
    return r;
}

int rpc_op_lookup(RpcServer *srv, const char *op, const char *method,
                  unsigned long long hash, const char **body,
                  const char **code, const char **msg) {
    RpcOp *r = find(srv, op);
    if (!r) {
        return slot_new(srv, op, method, hash) ? 0 : -2;
    }
    if (strcmp(r->method, method) || r->params_hash != hash) return -1;
    if (r->state == 1) {
        if (code) *code = "BUSY";
        if (msg) *msg = "operation is still pending";
        return 2;
    }
    if (r->state == 2) {
        if (body) *body = r->body ? r->body : "{}";
        return 1;
    }
    if (code) *code = r->code;
    if (msg) *msg = r->msg;
    return 2;
}

void rpc_op_finish_ok(RpcServer *srv, const char *op, const char *body) {
    RpcOp *r = find(srv, op);
    if (!r) return;
    free(r->body);
    r->body = strdup(body ? body : "{}");
    if (r->body && strlen(r->body) > RPC_OP_BODY_MAX) {
        free(r->body);
        r->body = strdup("{}");   /* large results stay in the read APIs */
    }
    r->done_ms = core_now_ms();
    r->state = 2;
}

void rpc_op_finish_err(RpcServer *srv, const char *op, const char *code,
                       const char *msg) {
    RpcOp *r = find(srv, op);
    if (!r) return;
    snprintf(r->code, sizeof(r->code), "%s", code ? code : "INTERNAL");
    snprintf(r->msg, sizeof(r->msg), "%s", msg ? msg : "failed");
    r->done_ms = core_now_ms();
    r->state = 3;
}

void rpc_op_free(RpcServer *srv) {
    if (!srv) return;
    for (int i = 0; i < RPC_OP_SLOTS; i++) free(srv->ops[i].body);
}

int rpc_op_check_replay(RpcServer *srv, RpcClient *c, const char *method,
                        const JsonVal *params, const char *id_json) {
    if (!rpc_method_is_mutating(method)) return 0;
    char op[40] = "";
    json_str_to(params ? json_get(params, "op_id") : NULL, op, sizeof(op));
    if (!op[0]) return 0;
    RpcOp *r = find(srv, op);
    if (!r) return 0;
    if (strcmp(r->method, method) || r->params_hash != rpc_op_hash(params)) {
        rpc_client_send_error(srv, c, id_json, "BAD_PARAMS",
                              "op_id reused with a different request");
        return 1;
    }
    if (r->state == 1) {
        rpc_client_send_error(srv, c, id_json, "BUSY",
                              "operation is still pending");
        return 1;
    }
    if (r->state == 2) {
        rpc_client_send_result(srv, c, id_json, r->body ? r->body : "{}");
        return 1;
    }
    rpc_client_send_error(srv, c, id_json, r->code[0] ? r->code : "INTERNAL",
                          r->msg[0] ? r->msg : "failed");
    return 1;
}

int rpc_op_replay(RpcServer *srv, RpcClient *c, const char *method,
                  const JsonVal *params, const char *id_json) {
    /* Only mutating methods own a ledger entry: a read-only request that
     * happens to carry an op_id must not create a never-terminal "pending"
     * slot (it filled the ledger and the watchdog saw OVERLOAD). */
    if (!rpc_method_is_mutating(method)) return 0;
    char op[40] = "";
    json_str_to(params ? json_get(params, "op_id") : NULL, op, sizeof(op));
    if (!op[0]) return 0;
    const char *body = NULL, *code = NULL, *msg = NULL;
    int lr = rpc_op_lookup(srv, op, method, rpc_op_hash(params), &body, &code,
                           &msg);
    if (lr == -2) {
        rpc_client_send_error(srv, c, id_json, "OVERLOAD",
                              "operation ledger is full; retry later");
    } else if (lr == -1) {
        rpc_client_send_error(srv, c, id_json, "BAD_PARAMS",
                              "op_id reused with a different request");
    } else if (lr == 1) {
        rpc_client_send_result(srv, c, id_json, body);
    } else if (lr == 2) {
        rpc_client_send_error(srv, c, id_json, code ? code : "BUSY",
                              msg ? msg : "pending");
    }
    return lr != 0;
}

int rpc_op_query(RpcServer *srv, const char *op, JsonWriter *out) {
    RpcOp *r = op ? find(srv, op) : NULL;
    if (!r) return -1;
    json_obj_open(out, NULL);
    json_str(out, "op_id", r->op);
    if (r->state == 1) {
        json_str(out, "state", "pending");
    } else if (r->state == 2) {
        json_str(out, "state", "ok");
        json_raw(out, "result", r->body ? r->body : "{}");
    } else {
        json_str(out, "state", "error");
        json_str(out, "code", r->code);
        json_str(out, "message", r->msg);
    }
    json_obj_close(out);
    return 0;
}

int rpc_m_system_op_result(RpcServer *srv, RpcClient *c,
                              const JsonVal *params, JsonWriter *out,
                              const char **code, const char **msg) {
    (void)c;
    char op[40];
    if (!json_str_to(params ? json_get(params, "op_id") : NULL, op,
                     sizeof(op))) {
        if (code) *code = "BAD_PARAMS";
        if (msg) *msg = "op_id is required";
        return -1;
    }
    if (rpc_op_query(srv, op, out) != 0) {
        if (code) *code = "NOT_FOUND";
        if (msg) *msg = "unknown op_id";
        return -1;
    }
    return 0;
}
