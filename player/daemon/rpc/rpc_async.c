/* core/rpc_async.c - shared success envelope builder.
 *
 * The slow-handler offload was evaluated for spec E04 but not shipped: without
 * a full ownership split it raced the media tick.  E04 is a documented GO
 * blocker; this file keeps only the envelope helper used by dispatch. */
#define _GNU_SOURCE
#include "daemon/rpc/rpc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rpc_send_success(RpcServer *srv, RpcClient *c, const char *id,
                      const char *body) {
    char gen[192];
    snprintf(gen, sizeof(gen),
             "{\"daemon_instance\":\"%016llx\",\"library_generation\":%lld,"
             "\"queue_epoch\":%lld}",
             (unsigned long long)srv->instance_id,
             (long long)library_generation(),
             (long long)srv->core->queue.queue_epoch);
    size_t need = strlen(body ? body : "{}") + (id ? strlen(id) : 0) +
                  strlen(gen) + 128;
    char *env = malloc(need);
    if (!env) return;
    int n = snprintf(env, need,
                     "{\"id\":%s,\"result\":%s,\"session_generation\":%s}\n",
                     id ? id : "null", body ? body : "{}", gen);
    if (n > 0 && (size_t)n < need && c && c->used)
        (void)rpc_client_write(srv, c, env, (size_t)n);
    free(env);
}
