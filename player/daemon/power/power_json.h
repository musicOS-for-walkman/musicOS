/* power_json.h - one field table for PowerConfig over the control plane.
 *
 * The daemon (RPC) and the split frontend's settings bridge both serialise
 * PowerConfig.  They used to keep separate field lists, and that is how
 * auto_suspend ended up reachable over RPC but missing from the frontend
 * bridge: the settings switch could never be turned on (2026-12-03,
 * "暂停后自动休眠无法开启").  Both directions now go through this file --
 * add a persisted field to k_fields[] below and the RPC, the probe and the
 * settings page all pick it up.
 */
#ifndef PLAYER_POWER_JSON_H
#define PLAYER_POWER_JSON_H

#include "shared/wire/json.h"
#include "shared/power.h"

/* Append every persisted field of `cfg` to the object currently open in `w`.
 * `idle_scale` is runtime-only (regression harness) and never serialised. */
void power_config_to_json(const PowerConfig *cfg, JsonWriter *w);

/* Overlay the fields present in `obj` onto `cfg`.  Returns the number of
 * fields applied; unknown keys are ignored and range checks stay in
 * power_config_clamp(), like power_config_load() does. */
int power_config_apply_json(PowerConfig *cfg, const JsonVal *obj);

#endif /* PLAYER_POWER_JSON_H */
