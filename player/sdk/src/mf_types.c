/* frontend/src/mf_types.c - error name / wire code mapping (ADR-0100 D4). */
#include "musicos_frontend/mf_types.h"

#include <string.h>

const char *mf_error_name(MfError err) {
    switch (err) {
    case MF_OK: return "OK";
    case MF_ERR_IO: return "IO";
    case MF_ERR_PROTOCOL: return "PROTOCOL";
    case MF_ERR_TIMEOUT: return "TIMEOUT";
    case MF_ERR_BUSY: return "BUSY";
    case MF_ERR_STALE: return "STALE";
    case MF_ERR_NOT_FOUND: return "NOT_FOUND";
    case MF_ERR_BAD_PARAMS: return "BAD_PARAMS";
    case MF_ERR_UNSUPPORTED: return "UNSUPPORTED";
    case MF_ERR_ROLE_TAKEN: return "ROLE_TAKEN";
    case MF_ERR_OUTCOME_UNKNOWN: return "OUTCOME_UNKNOWN";
    case MF_ERR_OVERLOAD: return "OVERLOAD";
    case MF_ERR_NOT_CONNECTED: return "NOT_CONNECTED";
    case MF_ERR_INVALID_ARG: return "INVALID_ARG";
    case MF_ERR_NOMEM: return "NOMEM";
    default: return "UNKNOWN";
    }
}

MfError mf_error_from_code(const char *code) {
    if (!code || !code[0]) return MF_ERR_PROTOCOL;
    if (!strcmp(code, "PROTOCOL_UNSUPPORTED")) return MF_ERR_PROTOCOL;
    if (!strcmp(code, "NOT_HELLO")) return MF_ERR_PROTOCOL;
    if (!strcmp(code, "ROLE_TAKEN")) return MF_ERR_ROLE_TAKEN;
    if (!strcmp(code, "BAD_REQUEST")) return MF_ERR_BAD_PARAMS;
    if (!strcmp(code, "BAD_PARAMS")) return MF_ERR_BAD_PARAMS;
    if (!strcmp(code, "METHOD_NOT_FOUND")) return MF_ERR_NOT_FOUND;
    if (!strcmp(code, "STALE")) return MF_ERR_STALE;
    if (!strcmp(code, "BUSY")) return MF_ERR_BUSY;
    if (!strcmp(code, "OVERLOAD")) return MF_ERR_OVERLOAD;
    if (!strcmp(code, "TOO_LARGE")) return MF_ERR_OVERLOAD;
    if (!strcmp(code, "NOT_FOUND")) return MF_ERR_NOT_FOUND;
    if (!strcmp(code, "NOT_SUPPORTED")) return MF_ERR_UNSUPPORTED;
    if (!strcmp(code, "NOT_READABLE")) return MF_ERR_IO;
    if (!strcmp(code, "IO_ERROR")) return MF_ERR_IO;
    if (!strcmp(code, "OUTCOME_UNKNOWN")) return MF_ERR_OUTCOME_UNKNOWN;
    if (!strcmp(code, "INTERNAL")) return MF_ERR_PROTOCOL;
    return MF_ERR_PROTOCOL;
}
