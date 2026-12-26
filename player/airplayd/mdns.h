/* airplayd/mdns.h - zero-dependency UDP multicast mDNS browser for
 * _airplay._tcp.local. (ADR-0102). */
#ifndef AIRPLAYD_MDNS_H
#define AIRPLAYD_MDNS_H

#include <stdint.h>

#define AIRPLAY_MAX_DEVICES 16

typedef struct {
    char id[32];        /* deviceid (MAC-like, e.g. "FE:A5:9C:54:F3:F5") */
    char name[96];      /* human-readable instance name (UTF-8) */
    char host[128];     /* SRV target hostname (e.g. "chuubou.local") */
    char ip[48];        /* resolved IPv4 address */
    char model[48];     /* model TXT (e.g. "AudioAccessory5,1") */
    char srcvers[24];   /* srcvers TXT */
    char osvers[24];    /* osvers TXT */
    uint16_t port;      /* SRV port (typically 7000) */
    uint64_t features;  /* parsed 64-bit features mask */
    uint64_t flags;     /* status flags */
    int acl;            /* access control level (-1 if absent) */
    int requires_pw;    /* pw=1 or flags bit 7 */
    int is_airplay2;    /* supports transient pairing / AirPlay 2 audio */
} AirplayDiscovered;

/* Browse _airplay._tcp.local. for `duration_ms` (e.g. 2500..4000 ms).
 * Populates `out[0..max_out-1]` with deduplicated devices that have a valid
 * IPv4 address and port.  Returns device count (>= 0), or -1 on socket error. */
int airplay_mdns_browse(AirplayDiscovered *out, int max_out, int duration_ms);

#endif
