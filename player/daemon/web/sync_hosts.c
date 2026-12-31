/* daemon/web/sync_hosts.c - see sync_hosts.h. */
#include "daemon/web/sync_hosts.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char id[32];
    char name[64];
    int ready;
    int expired;
    long long last_seen;        /* unix seconds; 0 while connected */
} SyncHost;

typedef struct {
    char host_id[32];
    char name[64];
    char state[16];             /* "" = none */
    char reason[16];
    char message[96];
    int done;
    int total;
} SyncRequest;

static struct {
    int count;
    SyncHost hosts[WEB_SYNC_HOSTS_MAX];
    SyncRequest req;
} g_sync;

static int known_state(const char *s) {
    return !strcmp(s, "waiting") || !strcmp(s, "syncing") ||
           !strcmp(s, "confirm") || !strcmp(s, "done") || !strcmp(s, "failed");
}

int web_sync_hosts_update(const JsonVal *params) {
    const JsonVal *hosts = params ? json_get(params, "hosts") : NULL;
    if (!hosts || hosts->type != JSON_ARR) return -EINVAL;

    SyncHost next[WEB_SYNC_HOSTS_MAX];
    memset(next, 0, sizeof(next));
    int n = 0;
    for (const JsonVal *h = hosts->child; h; h = h->next) {
        if (n >= WEB_SYNC_HOSTS_MAX) return -EINVAL;
        SyncHost *o = &next[n];
        if (h->type != JSON_OBJ ||
            !json_str_to(json_get(h, "id"), o->id, sizeof(o->id)) || !o->id[0] ||
            !json_str_to(json_get(h, "name"), o->name, sizeof(o->name)))
            return -EINVAL;
        o->ready = json_int_or(json_get(h, "ready"), 0) != 0;
        o->expired = json_int_or(json_get(h, "expired"), 0) != 0;
        o->last_seen = json_int_or(json_get(h, "last_seen"), 0);
        n++;
    }

    SyncRequest req;
    memset(&req, 0, sizeof(req));
    const JsonVal *r = json_get(params, "request");
    if (r && r->type == JSON_OBJ) {
        if (!json_str_to(json_get(r, "state"), req.state, sizeof(req.state)) ||
            !known_state(req.state))
            return -EINVAL;
        (void)json_str_to(json_get(r, "host_id"), req.host_id, sizeof(req.host_id));
        (void)json_str_to(json_get(r, "name"), req.name, sizeof(req.name));
        (void)json_str_to(json_get(r, "reason"), req.reason, sizeof(req.reason));
        (void)json_str_to(json_get(r, "message"), req.message, sizeof(req.message));
        req.done = (int)json_int_or(json_get(r, "done"), 0);
        req.total = (int)json_int_or(json_get(r, "total"), 0);
    }

    memcpy(g_sync.hosts, next, sizeof(next));
    g_sync.count = n;
    g_sync.req = req;
    return 0;
}

int web_sync_hosts_active(void) {
    const char *s = g_sync.req.state;
    return s[0] && strcmp(s, "done") != 0 && strcmp(s, "failed") != 0;
}

void web_sync_hosts_reset(void) {
    for (int i = 0; i < g_sync.count; i++) g_sync.hosts[i].ready = 0;
    if (web_sync_hosts_active()) {
        snprintf(g_sync.req.state, sizeof(g_sync.req.state), "failed");
        snprintf(g_sync.req.reason, sizeof(g_sync.req.reason), "lost");
        g_sync.req.message[0] = 0;
    }
}

void web_sync_hosts_clear(void) {
    memset(&g_sync, 0, sizeof(g_sync));
}

int web_sync_hosts_start(const char *host_id) {
    if (web_sync_hosts_active()) return -EBUSY;
    for (int i = 0; host_id && i < g_sync.count; i++) {
        const SyncHost *h = &g_sync.hosts[i];
        if (strcmp(h->id, host_id) != 0) continue;
        if (h->expired) return -ESTALE;
        memset(&g_sync.req, 0, sizeof(g_sync.req));
        snprintf(g_sync.req.host_id, sizeof(g_sync.req.host_id), "%s", h->id);
        snprintf(g_sync.req.name, sizeof(g_sync.req.name), "%s", h->name);
        snprintf(g_sync.req.state, sizeof(g_sync.req.state), "waiting");
        return 0;
    }
    return -ENOENT;
}

void web_sync_hosts_write(JsonWriter *out) {
    json_arr_open(out, "sync_hosts");
    for (int i = 0; i < g_sync.count; i++) {
        const SyncHost *h = &g_sync.hosts[i];
        json_obj_open(out, NULL);
        json_str(out, "id", h->id);
        json_str(out, "name", h->name);
        json_int(out, "ready", h->ready);
        json_int(out, "expired", h->expired);
        json_int(out, "last_seen", h->last_seen);
        json_obj_close(out);
    }
    json_arr_close(out);
    json_obj_open(out, "sync_request");
    json_str(out, "host_id", g_sync.req.host_id);
    json_str(out, "name", g_sync.req.name);
    json_str(out, "state", g_sync.req.state);
    json_str(out, "reason", g_sync.req.reason);
    json_str(out, "message", g_sync.req.message);
    json_int(out, "done", g_sync.req.done);
    json_int(out, "total", g_sync.req.total);
    json_obj_close(out);
}
