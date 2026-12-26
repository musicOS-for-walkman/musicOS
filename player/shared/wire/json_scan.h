/* wire/json_scan.h - byte-level JSON envelope scanning for the RPC client.
 *
 * musicos_client.c keeps the connection state machine; these helpers only walk
 * a line the parser already accepted, so they live in their own translation
 * unit instead of pushing that file past the A10 line ratchet.
 */
#ifndef PLAYER_CLIENT_JSON_SCAN_H
#define PLAYER_CLIENT_JSON_SCAN_H

#include <stddef.h>

#include "json.h"

/* `p` points just past an opening quote; returns just past the matching
 * closing quote, or NULL when the string is unterminated. */
const char *json_scan_skip_string(const char *p);

/* Advance *pp past one JSON value (object, array, string or scalar). */
int json_scan_skip_value(const char **pp);

/* Raw text slice of a top-level member of `line` (no copy). */
int json_scan_top_member_raw(const char *line, const char *key,
                             const char **out, size_t *out_len);

/* Copy the raw JSON text of a top-level member into `out`. */
int json_scan_copy_member_raw(const JsonVal *root, const char *line,
                              const char *key, char *out, size_t cap);

/* Render an error envelope as "CODE: message". */
void json_scan_format_error(const JsonVal *eobj, char *out, size_t cap);

#endif /* PLAYER_CLIENT_JSON_SCAN_H */
