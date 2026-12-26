/* airplayd/mdns.c - lightweight UDP multicast mDNS browser for _airplay._tcp.local. */
#define _GNU_SOURCE
#include "airplayd/mdns.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MDNS_ADDR "224.0.0.251"
#define MDNS_PORT 5353

#define DNS_TYPE_A    1
#define DNS_TYPE_PTR  12
#define DNS_TYPE_TXT  16
#define DNS_TYPE_SRV  33

typedef struct {
    char instance[160]; /* full service instance name */
    char display[96];
    char target[128];
    uint16_t port;
    char id[32];
    char model[48];
    char srcvers[24];
    char osvers[24];
    uint64_t features;
    uint64_t flags;
    int acl;
    int requires_pw;
    int has_srv;
    int has_txt;
} SvcEntry;

typedef struct {
    char host[192];
    char ip[48];
} HostEntry;

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

/* Decode DNS name with RFC 1035 compression pointers.  Advances *pos past the
 * on-wire name at its original position.  Returns 0 on success, -1 on error. */
static int dns_read_name(const uint8_t *pkt, size_t plen, size_t *pos,
                         char *out, size_t out_cap) {
    size_t cur = *pos;
    size_t jumped_end = 0;
    size_t o = 0;
    int jumps = 0;

    while (cur < plen) {
        uint8_t len = pkt[cur];
        if (len == 0) {
            cur++;
            if (!jumped_end) jumped_end = cur;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (cur + 1 >= plen || ++jumps > 16) return -1;
            uint16_t ptr = (uint16_t)(((len & 0x3F) << 8) | pkt[cur + 1]);
            if (ptr >= plen) return -1;
            if (!jumped_end) jumped_end = cur + 2;
            cur = ptr;
            continue;
        }
        if (len & 0xC0) return -1;
        cur++;
        if (cur + len > plen) return -1;
        if (o > 0 && o + 1 < out_cap) out[o++] = '.';
        for (uint8_t i = 0; i < len; i++) {
            if (o + 1 < out_cap) out[o++] = (char)pkt[cur + i];
        }
        cur += len;
    }
    if (o < out_cap) out[o] = 0;
    else if (out_cap) out[out_cap - 1] = 0;
    *pos = jumped_end ? jumped_end : cur;
    return 0;
}

static uint64_t parse_features(const char *val) {
    /* Format: "0xLOWER,0xUPPER" or single hex "0x..." */
    unsigned long long lo = 0, hi = 0;
    const char *comma = strchr(val, ',');
    if (comma) {
        lo = strtoull(val, NULL, 0);
        hi = strtoull(comma + 1, NULL, 0);
        return ((uint64_t)hi << 32) | (uint64_t)(lo & 0xFFFFFFFFULL);
    }
    return (uint64_t)strtoull(val, NULL, 0);
}

static SvcEntry *find_or_add_svc(SvcEntry *svcs, int *nsvcs, int max_svcs,
                                 const char *inst) {
    for (int i = 0; i < *nsvcs; i++) {
        if (strcasecmp(svcs[i].instance, inst) == 0) return &svcs[i];
    }
    if (*nsvcs >= max_svcs) return NULL;
    SvcEntry *e = &svcs[(*nsvcs)++];
    memset(e, 0, sizeof(*e));
    e->acl = -1;
    snprintf(e->instance, sizeof(e->instance), "%s", inst);
    /* Extract display name before "._airplay._tcp" */
    const char *suf = strcasestr(inst, "._airplay._tcp");
    size_t dlen = suf ? (size_t)(suf - inst) : strlen(inst);
    if (dlen >= sizeof(e->display)) dlen = sizeof(e->display) - 1;
    memcpy(e->display, inst, dlen);
    e->display[dlen] = 0;
    return e;
}

static void add_host(HostEntry *hosts, int *nhosts, int max_hosts,
                     const char *name, const char *ip) {
    for (int i = 0; i < *nhosts; i++) {
        if (strcasecmp(hosts[i].host, name) == 0) {
            snprintf(hosts[i].ip, sizeof(hosts[i].ip), "%s", ip);
            return;
        }
    }
    if (*nhosts >= max_hosts) return;
    HostEntry *h = &hosts[(*nhosts)++];
    snprintf(h->host, sizeof(h->host), "%s", name);
    snprintf(h->ip, sizeof(h->ip), "%s", ip);
}

static void parse_txt(SvcEntry *e, const uint8_t *rdata, size_t rlen) {
    size_t off = 0;
    e->has_txt = 1;
    while (off < rlen) {
        uint8_t l = rdata[off++];
        if (off + l > rlen) break;
        char kv[256];
        size_t cp = l < sizeof(kv) - 1 ? l : sizeof(kv) - 1;
        memcpy(kv, rdata + off, cp);
        kv[cp] = 0;
        off += l;

        char *eq = strchr(kv, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = kv;
        const char *v = eq + 1;
        if (!strcasecmp(k, "deviceid")) snprintf(e->id, sizeof(e->id), "%s", v);
        else if (!strcasecmp(k, "model")) snprintf(e->model, sizeof(e->model), "%s", v);
        else if (!strcasecmp(k, "srcvers")) snprintf(e->srcvers, sizeof(e->srcvers), "%s", v);
        else if (!strcasecmp(k, "osvers")) snprintf(e->osvers, sizeof(e->osvers), "%s", v);
        else if (!strcasecmp(k, "features")) e->features = parse_features(v);
        else if (!strcasecmp(k, "flags")) e->flags = strtoull(v, NULL, 0);
        else if (!strcasecmp(k, "acl")) e->acl = atoi(v);
        else if (!strcasecmp(k, "pw")) e->requires_pw = (atoi(v) != 0);
    }
}

static void parse_packet(const uint8_t *pkt, size_t plen,
                         SvcEntry *svcs, int *nsvcs, int max_svcs,
                         HostEntry *hosts, int *nhosts, int max_hosts) {
    if (plen < 12) return;
    uint16_t qd = rd16(pkt + 4);
    uint16_t an = rd16(pkt + 6);
    uint16_t ns = rd16(pkt + 8);
    uint16_t ar = rd16(pkt + 10);
    size_t pos = 12;
    char name[192];

    for (uint16_t i = 0; i < qd; i++) {
        if (dns_read_name(pkt, plen, &pos, name, sizeof(name)) != 0) return;
        if (pos + 4 > plen) return;
        pos += 4;
    }

    int total_rr = (int)an + (int)ns + (int)ar;
    for (int i = 0; i < total_rr; i++) {
        if (dns_read_name(pkt, plen, &pos, name, sizeof(name)) != 0) return;
        if (pos + 10 > plen) return;
        uint16_t rtype = rd16(pkt + pos);
        uint16_t rdlen = rd16(pkt + pos + 8);
        pos += 10;
        if (pos + rdlen > plen) return;
        size_t rstart = pos;

        if (rtype == DNS_TYPE_PTR && strcasestr(name, "_airplay._tcp.local")) {
            char inst[192];
            size_t tmp = rstart;
            if (dns_read_name(pkt, plen, &tmp, inst, sizeof(inst)) == 0 &&
                strcasestr(inst, "._airplay._tcp.local")) {
                find_or_add_svc(svcs, nsvcs, max_svcs, inst);
            }
        } else if (rtype == DNS_TYPE_SRV && strcasestr(name, "._airplay._tcp.local") && rdlen >= 6) {
            SvcEntry *e = find_or_add_svc(svcs, nsvcs, max_svcs, name);
            if (e) {
                e->port = rd16(pkt + rstart + 4);
                size_t tmp = rstart + 6;
                if (dns_read_name(pkt, plen, &tmp, e->target, sizeof(e->target)) == 0)
                    e->has_srv = 1;
            }
        } else if (rtype == DNS_TYPE_TXT && strcasestr(name, "._airplay._tcp.local")) {
            SvcEntry *e = find_or_add_svc(svcs, nsvcs, max_svcs, name);
            if (e) parse_txt(e, pkt + rstart, rdlen);
        } else if (rtype == DNS_TYPE_A && rdlen == 4) {
            char ip[48];
            if (inet_ntop(AF_INET, pkt + rstart, ip, sizeof(ip))) {
                add_host(hosts, nhosts, max_hosts, name, ip);
            }
        }
        pos = rstart + rdlen;
    }
}

static size_t build_query(uint8_t *buf, const char *qname, uint16_t qtype, int unicast) {
    memset(buf, 0, 12);
    buf[5] = 1; /* QDCOUNT = 1 */
    size_t pos = 12;
    const char *p = qname;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        buf[pos++] = (uint8_t)l;
        memcpy(buf + pos, p, l);
        pos += l;
        if (!dot) break;
        p = dot + 1;
    }
    buf[pos++] = 0;
    buf[pos++] = (uint8_t)(qtype >> 8);
    buf[pos++] = (uint8_t)(qtype & 0xFF);
    buf[pos++] = unicast ? 0x80 : 0x00;
    buf[pos++] = 0x01;
    return pos;
}

int airplay_mdns_browse(AirplayDiscovered *out, int max_out, int duration_ms) {
    if (!out || max_out <= 0) return -1;
    if (duration_ms < 500) duration_ms = 500;

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return -1;
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
    setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
    uint8_t ttl = 255;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

    /* Bind to 5353 so we receive multicast responses; fall back to ephemeral port
     * (QU bit requests unicast replies) if 5353 bind fails. */
    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(MDNS_PORT);
    bind_addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) == 0) {
        struct ip_mreq mreq;
        memset(&mreq, 0, sizeof(mreq));
        inet_pton(AF_INET, MDNS_ADDR, &mreq.imr_multiaddr);
        mreq.imr_interface.s_addr = INADDR_ANY;
        setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    }

    struct sockaddr_in mcast;
    memset(&mcast, 0, sizeof(mcast));
    mcast.sin_family = AF_INET;
    mcast.sin_port = htons(MDNS_PORT);
    inet_pton(AF_INET, MDNS_ADDR, &mcast.sin_addr);

    uint8_t qbuf[256];
    size_t qlen_qm = build_query(qbuf, "_airplay._tcp.local", DNS_TYPE_PTR, 0);
    sendto(sock, qbuf, qlen_qm, 0, (struct sockaddr *)&mcast, sizeof(mcast));
    size_t qlen_qu = build_query(qbuf, "_airplay._tcp.local", DNS_TYPE_PTR, 1);
    sendto(sock, qbuf, qlen_qu, 0, (struct sockaddr *)&mcast, sizeof(mcast));

    SvcEntry svcs[32];
    HostEntry hosts[64];
    int nsvcs = 0, nhosts = 0;

    uint64_t start = mono_ms();
    uint64_t end = start + (uint64_t)duration_ms;
    uint64_t last_requery = start;

    while (1) {
        uint64_t now = mono_ms();
        if (now >= end) break;
        if (now - last_requery >= 700) {
            last_requery = now;
            size_t n = build_query(qbuf, "_airplay._tcp.local", DNS_TYPE_PTR, 0);
            sendto(sock, qbuf, n, 0, (struct sockaddr *)&mcast, sizeof(mcast));
            /* Explicitly query missing SRV/TXT/A records for discovered instances. */
            for (int i = 0; i < nsvcs; i++) {
                if (!svcs[i].has_srv) {
                    n = build_query(qbuf, svcs[i].instance, DNS_TYPE_SRV, 0);
                    sendto(sock, qbuf, n, 0, (struct sockaddr *)&mcast, sizeof(mcast));
                }
                if (!svcs[i].has_txt) {
                    n = build_query(qbuf, svcs[i].instance, DNS_TYPE_TXT, 0);
                    sendto(sock, qbuf, n, 0, (struct sockaddr *)&mcast, sizeof(mcast));
                }
                if (svcs[i].has_srv && svcs[i].target[0]) {
                    int have_ip = 0;
                    for (int j = 0; j < nhosts; j++)
                        if (strcasecmp(hosts[j].host, svcs[i].target) == 0) { have_ip = 1; break; }
                    if (!have_ip) {
                        n = build_query(qbuf, svcs[i].target, DNS_TYPE_A, 0);
                        sendto(sock, qbuf, n, 0, (struct sockaddr *)&mcast, sizeof(mcast));
                    }
                }
            }
        }

        int wait_ms = (int)(end - now);
        if (wait_ms > 150) wait_ms = 150;
        struct pollfd pfd = { .fd = sock, .events = POLLIN };
        int pr = poll(&pfd, 1, wait_ms);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            uint8_t pkt[4096];
            ssize_t n = recv(sock, pkt, sizeof(pkt), 0);
            if (n > 0) {
                parse_packet(pkt, (size_t)n, svcs, &nsvcs, 32, hosts, &nhosts, 64);
            }
        }
    }
    close(sock);

    int count = 0;
    for (int i = 0; i < nsvcs && count < max_out; i++) {
        if (!svcs[i].has_srv || svcs[i].port == 0) continue;
        const char *ip = NULL;
        for (int j = 0; j < nhosts; j++) {
            if (strcasecmp(hosts[j].host, svcs[i].target) == 0) {
                ip = hosts[j].ip;
                break;
            }
        }
        if (!ip || !ip[0]) continue;
        /* Must support audio (feature bit 9) if features are advertised. */
        if (svcs[i].features != 0 && !((svcs[i].features >> 9) & 1ULL)) continue;

        AirplayDiscovered *d = &out[count++];
        memset(d, 0, sizeof(*d));
        snprintf(d->id, sizeof(d->id), "%s", svcs[i].id[0] ? svcs[i].id : ip);
        snprintf(d->name, sizeof(d->name), "%s", svcs[i].display[0] ? svcs[i].display : svcs[i].target);
        snprintf(d->host, sizeof(d->host), "%s", svcs[i].target);
        snprintf(d->ip, sizeof(d->ip), "%s", ip);
        snprintf(d->model, sizeof(d->model), "%s", svcs[i].model);
        snprintf(d->srcvers, sizeof(d->srcvers), "%s", svcs[i].srcvers);
        snprintf(d->osvers, sizeof(d->osvers), "%s", svcs[i].osvers);
        d->port = svcs[i].port;
        d->features = svcs[i].features;
        d->flags = svcs[i].flags;
        d->acl = svcs[i].acl;
        d->requires_pw = svcs[i].requires_pw || ((svcs[i].flags >> 7) & 1ULL);
        /* Transient pairing supported if bit 48 or bit 43 or bit 46 or bit 38 */
        d->is_airplay2 = (int)(((svcs[i].features >> 48) & 1ULL) ||
                               ((svcs[i].features >> 43) & 1ULL) ||
                               ((svcs[i].features >> 46) & 1ULL) ||
                               ((svcs[i].features >> 38) & 1ULL));
    }
    return count;
}
