//! Device configuration & hardware PEQ REST endpoints bridged to `musicosd` RPC.
//!
//! All state remains owned by `musicosd` (single source of truth, ADR-0103 D1);
//! `musicos-webd` enforces authentication, CSRF, and scope checks before forwarding
//! strictly allowlisted `eq.*`, `dsp.*`, `settings.*`, `power.get`/`power.set_config`,
//! `display.get`/`display.set`, and `region.get`/`region.set` calls over `/run/musicos/core.sock`.

use std::sync::Arc;

use axum::extract::{Path, Query, State};
use axum::http::header::HeaderMap;
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use serde::Deserialize;
use serde_json::{Value, json};

use crate::auth::Scope;
use crate::http::{AppState, authenticate_any_scope, authenticate_scoped, json_err};
use crate::rpc_bridge::RpcBridgeError;

fn map_rpc_err(err: RpcBridgeError) -> Response {
    match err {
        RpcBridgeError::Offline => json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "player_offline",
            "musicosd control plane is unavailable",
        ),
        RpcBridgeError::Busy => json_err(
            StatusCode::CONFLICT,
            "busy",
            "device operation already in progress",
        ),
        RpcBridgeError::Rejected(m) => {
            if m.contains("BAD_PARAMS") || m.contains("out of range") || m.contains("unknown key") {
                json_err(StatusCode::BAD_REQUEST, "bad_request", &m)
            } else if m.contains("NOT_FOUND") {
                json_err(StatusCode::NOT_FOUND, "not_found", &m)
            } else if m.contains("NOT_SUPPORTED") {
                json_err(StatusCode::UNPROCESSABLE_ENTITY, "unsupported", &m)
            } else {
                json_err(StatusCode::BAD_GATEWAY, "rpc_error", &m)
            }
        }
    }
}

/* ---- Hardware PEQ ---------------------------------------------------- */

pub async fn get_eq(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    match state.rpc_handle().call("eq.get", json!({}), false).await {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn put_eq(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(mut body): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    let auto_apply = body
        .as_object_mut()
        .and_then(|o| o.remove("apply"))
        .and_then(|v| v.as_bool())
        .unwrap_or(false);

    if let Err(e) = state.rpc_handle().call("eq.set_curve", body, true).await {
        return map_rpc_err(e);
    }

    let apply_res = if auto_apply {
        match state.rpc_handle().call("eq.apply", json!({}), true).await {
            Ok(v) => Some(v),
            Err(e) => return map_rpc_err(e),
        }
    } else {
        None
    };

    let eq = match state.rpc_handle().call("eq.get", json!({}), false).await {
        Ok(v) => v,
        Err(e) => return map_rpc_err(e),
    };
    (
        StatusCode::OK,
        axum::Json(json!({
            "eq": eq,
            "apply": apply_res,
        })),
    )
        .into_response()
}

pub async fn post_eq_apply(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state.rpc_handle().call("eq.apply", json!({}), true).await {
        Ok(val) => (StatusCode::ACCEPTED, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn post_eq_restore(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state.rpc_handle().call("eq.restore", json!({}), true).await {
        Ok(val) => (StatusCode::ACCEPTED, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

#[derive(Deserialize)]
pub struct ApplyResultQuery {
    pub seq: u64,
}

pub async fn get_eq_apply_result(
    State(state): State<Arc<AppState>>,
    Query(q): Query<ApplyResultQuery>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    match state
        .rpc_handle()
        .call("eq.apply_result", json!({ "seq": q.seq }), false)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

/* ---- Hardware PEQ Multi-Profile -------------------------------------- */

pub async fn get_eq_profiles(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    match state.rpc_handle().call("eq.profile_list", json!({}), false).await {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

#[derive(Deserialize)]
pub struct ProfileNameBody {
    pub name: String,
}

pub async fn post_eq_profile_create(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<ProfileNameBody>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("eq.profile_save", json!({ "name": req.name }), true)
        .await
    {
        Ok(val) => (StatusCode::CREATED, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn put_eq_profile_update(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("eq.profile_save", json!({ "id": id }), true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

#[derive(Deserialize, Default)]
pub struct ProfileLoadBody {
    #[serde(default = "default_true")]
    pub apply: bool,
}

fn default_true() -> bool {
    true
}

pub async fn post_eq_profile_load(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
    body: Option<axum::Json<ProfileLoadBody>>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    let apply = body.map(|b| b.apply).unwrap_or(true);
    let load_res = match state
        .rpc_handle()
        .call("eq.profile_load", json!({ "id": id, "apply": apply }), true)
        .await
    {
        Ok(val) => val,
        Err(e) => return map_rpc_err(e),
    };
    let eq = state.rpc_handle().call("eq.get", json!({}), false).await.ok();
    (
        StatusCode::OK,
        axum::Json(json!({
            "load": load_res,
            "eq": eq,
        })),
    )
        .into_response()
}

pub async fn patch_eq_profile_rename(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<ProfileNameBody>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("eq.profile_rename", json!({ "id": id, "name": req.name }), true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn delete_eq_profile(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("eq.profile_delete", json!({ "id": id }), true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

/* ---- Device Settings (Core Schema + Power + Display) ----------------- */

pub async fn get_settings(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let rpc = state.rpc_handle();
    let schema = match rpc.call("settings.schema", json!({}), false).await {
        Ok(v) => v,
        Err(e) => return map_rpc_err(e),
    };
    let power = rpc.call("power.get", json!({}), false).await.ok();
    let display = rpc.call("display.get", json!({}), false).await.ok();
    let region = rpc.call("region.get", json!({}), false).await.ok();
    let frontends = rpc
        .call("frontend.prefs_get", json!({}), false)
        .await
        .ok()
        .and_then(|v| v.get("frontends").cloned())
        .unwrap_or_else(|| json!([]));
    (
        StatusCode::OK,
        axum::Json(json!({
            "settings": schema.get("settings").cloned().unwrap_or_else(|| json!([])),
            "power": power,
            "display": display,
            "region": region,
            "frontends": frontends,
        })),
    )
        .into_response()
}

#[derive(Deserialize)]
pub struct SettingPatchBody {
    pub key: String,
    pub value: i64,
}

pub async fn patch_setting(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<SettingPatchBody>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call(
            "settings.set",
            json!({ "key": req.key, "value": req.value }),
            true,
        )
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn patch_power_settings(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("power.set_config", body, true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn patch_display_settings(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("display.set", body, true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn patch_region_settings(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call("region.set", body, true)
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn patch_frontend_prefs(
    State(state): State<Arc<AppState>>,
    Path(ns): Path<String>,
    headers: HeaderMap,
    axum::Json(values): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    match state
        .rpc_handle()
        .call(
            "frontend.prefs_set",
            json!({ "namespace": ns, "values": values }),
            true,
        )
        .await
    {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

/* ---- Generic Audio DSP Providers (RFC-0004) -------------------------- */

pub async fn get_dsp(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    match state.rpc_handle().call("dsp.get", json!({}), false).await {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}

pub async fn patch_dsp(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(body): axum::Json<Value>,
) -> Response {
    if let Err(r) = authenticate_any_scope(&state, &headers, &[Scope::Write, Scope::Control], true)
    {
        return r;
    }
    let Some(obj) = body.as_object() else {
        return json_err(StatusCode::BAD_REQUEST, "bad_request", "JSON object required");
    };

    let rpc = state.rpc_handle();
    let mut dispatched = false;

    if obj.get("reset").and_then(Value::as_bool) == Some(true) {
        let mut p = serde_json::Map::new();
        if let Some(pid) = obj.get("provider_id").and_then(Value::as_str) {
            p.insert("provider_id".to_string(), json!(pid));
        }
        if let Some(eid) = obj.get("effect_id").and_then(Value::as_str) {
            p.insert("effect_id".to_string(), json!(eid));
        }
        if let Err(e) = rpc.call("dsp.reset", Value::Object(p), true).await {
            return map_rpc_err(e);
        }
        dispatched = true;
    } else if let Some(eid) = obj.get("effect_id").and_then(Value::as_str) {
        let mut p = serde_json::Map::new();
        if let Some(pid) = obj.get("provider_id").and_then(Value::as_str) {
            p.insert("provider_id".to_string(), json!(pid));
        }
        p.insert("effect_id".to_string(), json!(eid));
        if let Some(en) = obj.get("enabled").and_then(Value::as_bool) {
            p.insert("enabled".to_string(), json!(en));
        }
        if let Some(params) = obj.get("params") {
            p.insert("params".to_string(), params.clone());
        }
        if let Err(e) = rpc.call("dsp.set_effect", Value::Object(p), true).await {
            return map_rpc_err(e);
        }
        dispatched = true;
    } else {
        if let Some(pid) = obj.get("provider_id").and_then(Value::as_str) {
            if let Err(e) = rpc
                .call("dsp.select", json!({ "provider_id": pid }), true)
                .await
            {
                return map_rpc_err(e);
            }
            dispatched = true;
        }
        if let Some(en) = obj.get("enabled").and_then(Value::as_bool) {
            if let Err(e) = rpc
                .call("dsp.set_enabled", json!({ "enabled": en }), true)
                .await
            {
                return map_rpc_err(e);
            }
            dispatched = true;
        }
        if let Some(routes) = obj.get("routes").and_then(Value::as_object) {
            if let Err(e) = rpc
                .call("dsp.set_routes", Value::Object(routes.clone()), true)
                .await
            {
                return map_rpc_err(e);
            }
            dispatched = true;
        }
    }

    if !dispatched {
        return json_err(
            StatusCode::BAD_REQUEST,
            "bad_request",
            "expected enabled, provider_id, effect_id, routes, or reset",
        );
    }

    match rpc.call("dsp.get", json!({}), false).await {
        Ok(val) => (StatusCode::OK, axum::Json(val)).into_response(),
        Err(e) => map_rpc_err(e),
    }
}
