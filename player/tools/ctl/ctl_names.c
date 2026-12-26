/* app/ctl_names.c - wire/enum name tables for the musicos-ctl renderers.
 *
 * Kept apart from the rest of the CLI so --status and --watch print the same
 * spelling for the same SDK enum value (ADR-0100 Phase 2a).
 */
#include "ctl_names.h"

const char *ctl_sync_name(MfSyncState s) {
    switch (s) {
    case MF_SYNC_ONLINE: return "online";
    case MF_SYNC_SYNCING: return "syncing";
    case MF_SYNC_RESYNCING: return "resyncing";
    case MF_SYNC_CONNECTING: return "connecting";
    case MF_SYNC_OFFLINE: return "offline";
    default: return "unknown";
    }
}

const char *ctl_mode_name(MfPlayMode m) {
    switch (m) {
    case MF_MODE_SEQ: return "seq";
    case MF_MODE_SHUFFLE: return "shuffle";
    case MF_MODE_ONE: return "one";
    case MF_MODE_PAUSE: return "pause";
    default: return "unknown";
    }
}

const char *ctl_volume_source_name(MfVolumeSource s) {
    switch (s) {
    case MF_VOLUME_SOURCE_KEY: return "key";
    case MF_VOLUME_SOURCE_AVRCP: return "avrcp";
    case MF_VOLUME_SOURCE_CLIENT: return "client";
    default: return "unknown";
    }
}

const char *ctl_op_state_name(MfOpState s) {
    switch (s) {
    case MF_OP_PENDING: return "pending";
    case MF_OP_APPLIED: return "applied";
    case MF_OP_REJECTED: return "rejected";
    case MF_OP_STALE: return "stale";
    case MF_OP_OUTCOME_UNKNOWN: return "outcome_unknown";
    default: return "unknown";
    }
}

const char *ctl_ext_domain_name(MfExtDomain d) {
    switch (d) {
    case MF_EXT_STORAGE: return "storage";
    case MF_EXT_BTSINK: return "btsink";
    case MF_EXT_USBDAC: return "usbdac";
    case MF_EXT_EQ: return "eq";
    case MF_EXT_DISPLAY: return "display";
    case MF_EXT_SETTINGS: return "settings";
    case MF_EXT_LIBRARY: return "library";
    case MF_EXT_WIFI: return "wifi";
    case MF_EXT_REGION: return "region";
    case MF_EXT_AIRPLAY: return "airplay";
    case MF_EXT_WEB: return "web";
    default: return "unknown";
    }
}
