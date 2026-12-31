//! Axum HTTP router, Host/Origin/CSRF security guards, and P1 auth endpoints (ADR-0103).

use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Instant;

use axum::Router;
use axum::body::Body;
use axum::extract::{Path, State};
use axum::http::header::{self, HeaderMap, HeaderValue};
use axum::http::{Method, Request, StatusCode};
use axum::middleware::{self, Next};
use axum::response::{Html, IntoResponse, Response};
use axum::routing::{any, delete, get, patch, post};
use serde::{Deserialize, Serialize};
use subtle::ConstantTimeEq;

use crate::api_config;
use crate::api_p2;
use crate::auth::{
    AgentPollOutcome, AuthContext, AuthError, AuthStore, CredentialKind, ManualTokenCreate,
    ManualTokenPoll, PublicSession, Scope,
};
use crate::config::ServiceMode;
use crate::mcp;
use crate::media::{MediaService, RootKind};
use crate::ratelimit::RateLimiter;
use crate::rpc_bridge::{RpcBridgeError, RpcHandle};
use crate::sync::{SyncCoordinator, UploadTokenError};
use crate::sync_request::{self, SyncRequests};
use crate::uploads::UploadManager;
use crate::webui;

pub struct AppState {
    pub model: String,
    pub serial: String,
    pub hostname: String,
    pub lan_ip: Option<String>,
    pub mode: ServiceMode,
    pub high_security: AtomicBool,
    pub storage_quiescing: AtomicBool,
    pub auth: Mutex<AuthStore>,
    pub rate: Mutex<RateLimiter>,
    pub rpc: Mutex<RpcHandle>,
    pub media: MediaService,
    pub uploads: Mutex<UploadManager>,
    pub sync: Mutex<SyncCoordinator>,
    pub sync_requests: Mutex<SyncRequests>,
    /// Counts connections to musicosd, which forgets the sync apps when webd goes.
    pub rpc_link: AtomicU64,
    pub web_root: std::path::PathBuf,
}

impl AppState {
    pub fn enter_storage_quiesce(&self) {
        self.storage_quiescing.store(true, Ordering::SeqCst);
        // Drop every open upload FD & active sync session BEFORE replying `web.quiesce_ack`
        // so `musicosd` never hits `EBUSY` during UMS / SD unmount (ADR-0103 D5).
        let _ = self.uploads.lock().unwrap().abort_all_for_quiesce();
        self.sync.lock().unwrap().clear_for_quiesce();
        self.sync_requests.lock().unwrap().fail("storage");
    }

    pub fn set_rpc_handle(&self, handle: RpcHandle) {
        *self.rpc.lock().unwrap() = handle;
    }

    pub fn rpc_handle(&self) -> RpcHandle {
        self.rpc.lock().unwrap().clone()
    }

    fn is_allowed_host(&self, host_header: &str) -> bool {
        let host = strip_port(host_header).to_ascii_lowercase();
        if host == "localhost" || host == "127.0.0.1" || host == "[::1]" || host == "musicos.local"
        {
            return true;
        }
        if let Some(ref ip) = self.lan_ip
            && host == ip.to_ascii_lowercase()
        {
            return true;
        }
        let mdns = format!("{}.local", self.hostname.to_ascii_lowercase());
        if host == mdns {
            return true;
        }
        false
    }
}

fn strip_port(host: &str) -> &str {
    if host.starts_with('[') {
        if let Some(end) = host.find(']') {
            return &host[..=end];
        }
        return host;
    }
    host.split(':').next().unwrap_or(host)
}

pub fn json_err(status: StatusCode, code: &'static str, msg: &str) -> Response {
    let pair_url = if status == StatusCode::UNAUTHORIZED {
        Some("/pair")
    } else {
        None
    };
    let body = serde_json::json!({
        "error": {
            "code": code,
            "message": msg,
            "pair_url": pair_url,
        }
    });
    let mut resp = (status, axum::Json(body)).into_response();
    if status == StatusCode::UNAUTHORIZED {
        resp.headers_mut().insert(
            header::WWW_AUTHENTICATE,
            HeaderValue::from_static("Bearer realm=\"walkman\""),
        );
    }
    resp
}

fn rate_limited_resp(retry_after: u64) -> Response {
    let mut resp = json_err(StatusCode::TOO_MANY_REQUESTS, "rate_limited", "too many requests");
    if let Ok(v) = HeaderValue::from_str(&retry_after.to_string()) {
        resp.headers_mut().insert(header::RETRY_AFTER, v);
    }
    resp
}

fn auth_err_resp(err: AuthError) -> Response {
    match err {
        AuthError::PairingRequired => json_err(
            StatusCode::UNAUTHORIZED,
            "pairing_required",
            "authentication required",
        ),
        AuthError::InvalidCode => {
            json_err(StatusCode::UNAUTHORIZED, "invalid_code", "invalid pairing code")
        }
        AuthError::CodeExpired => {
            json_err(StatusCode::GONE, "code_expired", "pairing code expired")
        }
        AuthError::SessionExpired => {
            json_err(StatusCode::UNAUTHORIZED, "session_expired", "session expired")
        }
        AuthError::SessionRevoked => {
            json_err(StatusCode::UNAUTHORIZED, "session_revoked", "session revoked")
        }
        AuthError::ManageForbidden => json_err(
            StatusCode::FORBIDDEN,
            "manage_required",
            "manage scope is browser-only and cannot be granted to agents",
        ),
        AuthError::NotFound => json_err(StatusCode::NOT_FOUND, "not_found", "resource not found"),
        AuthError::Conflict(m) => json_err(StatusCode::CONFLICT, "conflict", &m),
        AuthError::BadRequest(m) => json_err(StatusCode::BAD_REQUEST, "bad_request", &m),
    }
}

pub fn build_router(state: Arc<AppState>) -> Router {
    Router::new()
        // Static React Web UI (falls back to minimal built-in P1 HTML if web_root is empty).
        .route("/", get(page_index))
        .route("/pair", get(page_pair))
        .route("/pair-agent", get(page_pair_agent))
        .route("/pair.js", get(asset_pair_js))
        // Public endpoints (minimal status + rate-limited pairing).
        .route("/api/v1/status", get(get_status))
        .route("/api/v1/auth/browser/claim", post(post_browser_claim))
        .route("/api/v1/auth/agent/request", post(post_agent_request))
        .route("/api/v1/auth/agent/request/{id}", get(get_agent_request))
        // Authenticated session & management endpoints.
        .route("/api/v1/auth/me", get(get_auth_me))
        .route("/api/v1/auth/logout", post(post_auth_logout))
        .route("/api/v1/auth/agent/pending/{code}", get(get_agent_pending_by_code))
        .route("/api/v1/auth/agent/approve", post(post_agent_approve))
        .route("/api/v1/auth/agent/approval/{id}", get(get_agent_approval))
        .route("/api/v1/auth/sessions", get(get_auth_sessions))
        .route("/api/v1/auth/sessions/{id}", delete(delete_auth_session))
        .route("/api/v1/auth/tokens", post(post_auth_tokens))
        .route("/api/v1/auth/tokens/pending/{id}", get(get_auth_token_pending))
        // P2: Storage, whitelisted media files, chunked uploads, Trash, playlists, library, sync.
        .route("/api/v1/storage", get(api_p2::get_storage))
        .route("/api/v1/files", get(api_p2::get_files_list))
        .route("/api/v1/files/mkdir", post(api_p2::post_files_mkdir))
        .route("/api/v1/files/move", post(api_p2::post_files_move))
        .route(
            "/api/v1/files/{*path}",
            get(api_p2::get_file_download)
                .head(api_p2::head_file)
                .put(api_p2::put_file_small)
                .delete(api_p2::delete_file),
        )
        .route("/api/v1/uploads", post(api_p2::post_upload_create))
        .route(
            "/api/v1/uploads/{id}",
            get(api_p2::get_upload_status)
                .patch(api_p2::patch_upload_chunk)
                .delete(api_p2::delete_upload_cancel),
        )
        .route(
            "/api/v1/uploads/{id}/complete",
            post(api_p2::post_upload_complete),
        )
        .route("/api/v1/trash", get(api_p2::get_trash_list))
        .route("/api/v1/trash/{id}/restore", post(api_p2::post_trash_restore))
        .route("/api/v1/trash/empty", post(api_p2::post_trash_empty))
        .route("/api/v1/sync/plan", post(api_p2::post_sync_plan))
        .route("/api/v1/sync/begin", post(api_p2::post_sync_begin))
        .route("/api/v1/sync/status", get(api_p2::get_sync_status))
        .route("/api/v1/sync/requests/wait", post(sync_request::post_wait))
        .route("/api/v1/sync/requests/{id}", post(sync_request::post_report))
        .route(
            "/api/v1/sync/{id}",
            delete(api_p2::delete_sync_cancel),
        )
        .route(
            "/api/v1/sync/{id}/commit",
            post(api_p2::post_sync_commit),
        )
        .route("/api/v1/library/tracks", get(api_p2::get_library_tracks))
        .route("/api/v1/library/albums", get(api_p2::get_library_albums))
        .route("/api/v1/library/artists", get(api_p2::get_library_artists))
        .route("/api/v1/library/stats", get(api_p2::get_library_stats))
        .route("/api/v1/library/scan", post(api_p2::post_library_scan))
        .route("/api/v1/jobs/{id}", get(api_p2::get_job_status))
        .route("/api/v1/playlists", get(api_p2::get_playlists))
        .route(
            "/api/v1/playlists/{name}",
            get(api_p2::get_playlist_detail)
                .put(api_p2::put_playlist)
                .delete(api_p2::delete_playlist),
        )
        .route(
            "/api/v1/playlists/{name}/tracks",
            post(api_p2::post_playlist_tracks),
        )
        // Device hardware PEQ & configurable settings (bridged to musicosd).
        .route("/api/v1/eq", get(api_config::get_eq).put(api_config::put_eq))
        .route("/api/v1/eq/apply", post(api_config::post_eq_apply))
        .route("/api/v1/eq/restore", post(api_config::post_eq_restore))
        .route(
            "/api/v1/eq/apply-result",
            get(api_config::get_eq_apply_result),
        )
        .route(
            "/api/v1/eq/profiles",
            get(api_config::get_eq_profiles).post(api_config::post_eq_profile_create),
        )
        .route(
            "/api/v1/eq/profiles/{id}",
            axum::routing::put(api_config::put_eq_profile_update)
                .patch(api_config::patch_eq_profile_rename)
                .delete(api_config::delete_eq_profile),
        )
        .route(
            "/api/v1/eq/profiles/{id}/load",
            post(api_config::post_eq_profile_load),
        )
        .route(
            "/api/v1/dsp",
            get(api_config::get_dsp).patch(api_config::patch_dsp),
        )
        .route(
            "/api/v1/settings",
            get(api_config::get_settings).patch(api_config::patch_setting),
        )
        .route(
            "/api/v1/settings/power",
            patch(api_config::patch_power_settings),
        )
        .route(
            "/api/v1/settings/display",
            patch(api_config::patch_display_settings),
        )
        .route(
            "/api/v1/settings/region",
            patch(api_config::patch_region_settings),
        )
        .route(
            "/api/v1/settings/frontend/{ns}",
            patch(api_config::patch_frontend_prefs),
        )
        // P3 stateless Streamable HTTP MCP endpoint + protected default API gate.
        .route(
            "/mcp",
            post(mcp::post_mcp)
                .get(mcp::method_not_allowed_mcp)
                .delete(mcp::method_not_allowed_mcp),
        )
        .route("/api/v1/{*rest}", any(protected_stub))
        .fallback(get(spa_fallback))
        .layer(middleware::from_fn_with_state(
            Arc::clone(&state),
            security_and_host_guard,
        ))
        .with_state(state)
}

async fn security_and_host_guard(
    State(state): State<Arc<AppState>>,
    req: Request<Body>,
    next: Next,
) -> Response {
    // DNS rebinding guard: validate Host header against strict allowlist.
    if let Some(host_val) = req.headers().get(header::HOST).and_then(|v| v.to_str().ok())
        && !state.is_allowed_host(host_val)
    {
        return apply_security_headers(json_err(
            StatusCode::BAD_REQUEST,
            "bad_request",
            "host header not allowed",
        ));
    }

    // If Origin is present on a mutating request, require exact match with Host.
    let method = req.method().clone();
    if !matches!(method, Method::GET | Method::HEAD | Method::OPTIONS)
        && let Some(origin) = req
            .headers()
            .get(header::ORIGIN)
            .and_then(|v| v.to_str().ok())
    {
        let host = req
            .headers()
            .get(header::HOST)
            .and_then(|v| v.to_str().ok())
            .unwrap_or("");
        let expected_http = format!("http://{host}");
        if origin != expected_http {
            return apply_security_headers(json_err(
                StatusCode::FORBIDDEN,
                "denied",
                "origin mismatch",
            ));
        }
    }

    let resp = next.run(req).await;
    apply_security_headers(resp)
}

fn apply_security_headers(mut resp: Response) -> Response {
    let headers = resp.headers_mut();
    headers.insert(
        header::X_CONTENT_TYPE_OPTIONS,
        HeaderValue::from_static("nosniff"),
    );
    headers.insert(header::X_FRAME_OPTIONS, HeaderValue::from_static("DENY"));
    headers.insert(
        header::REFERRER_POLICY,
        HeaderValue::from_static("no-referrer"),
    );
    headers.insert(
        header::CONTENT_SECURITY_POLICY,
        HeaderValue::from_static(
            "default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'",
        ),
    );
    if !headers.contains_key(header::CACHE_CONTROL) {
        headers.insert(header::CACHE_CONTROL, HeaderValue::from_static("no-store"));
    }
    resp
}

fn extract_cookie<'a>(headers: &'a HeaderMap, name: &str) -> Option<&'a str> {
    let raw = headers.get(header::COOKIE)?.to_str().ok()?;
    for part in raw.split(';') {
        let p = part.trim();
        if let Some((k, v)) = p.split_once('=')
            && k.trim() == name
        {
            return Some(v.trim());
        }
    }
    None
}

fn authenticate(
    state: &AppState,
    headers: &HeaderMap,
    require_csrf: bool,
) -> Result<AuthContext, Response> {
    if let Some(authz) = headers
        .get(header::AUTHORIZATION)
        .and_then(|v| v.to_str().ok())
        && let Some(token) = authz.strip_prefix("Bearer ")
    {
        let mut store = state.auth.lock().unwrap();
        let res = store.verify_bearer(token.trim());
        drop(store);
        if let Ok(ref ctx) = res {
            state.sync_requests.lock().unwrap().heard(&ctx.session_id);
        }
        return res.map_err(auth_err_resp);
    }

    if let Some(cookie) = extract_cookie(headers, "wm_sid") {
        let ctx = {
            let mut store = state.auth.lock().unwrap();
            store.verify_cookie(cookie).map_err(auth_err_resp)?
        };
        if require_csrf {
            let got = headers
                .get("x-csrf-token")
                .and_then(|v| v.to_str().ok())
                .unwrap_or("");
            let want = ctx.csrf_token.as_deref().unwrap_or("");
            if want.is_empty()
                || got.len() != want.len()
                || !bool::from(got.as_bytes().ct_eq(want.as_bytes()))
            {
                return Err(json_err(
                    StatusCode::FORBIDDEN,
                    "denied",
                    "missing or invalid X-CSRF-Token",
                ));
            }
        }
        return Ok(ctx);
    }

    Err(auth_err_resp(AuthError::PairingRequired))
}

pub fn authenticate_scoped(
    state: &AppState,
    headers: &HeaderMap,
    need: Scope,
    require_csrf: bool,
) -> Result<AuthContext, Response> {
    let ctx = authenticate(state, headers, require_csrf)?;
    if !ctx.has_scope(need) {
        return Err(json_err(
            StatusCode::FORBIDDEN,
            "insufficient_scope",
            match need {
                Scope::Read => "requires read scope",
                Scope::Control => "requires control scope",
                Scope::Write => "requires write scope",
                Scope::Delete => "requires delete scope",
                Scope::Manage => "requires manage scope",
            },
        ));
    }
    Ok(ctx)
}

pub struct UploadAuthContext {
    pub ctx: AuthContext,
    pub bound_sync_id: Option<String>,
    pub bound_root: Option<RootKind>,
}

/// Authenticate upload-only REST endpoints (`PUT /api/v1/files/*`, `POST /api/v1/files/mkdir`,
/// and `/api/v1/uploads*`). Accepts either:
/// - A short-lived upload session token (`Authorization: Bearer wmu_<sync_id>_<secret>`), strictly
///   scoped to its active sync session and target root; or
/// - Standard `Scope::Write` browser/agent credentials.
pub fn authenticate_upload_write(
    state: &AppState,
    headers: &HeaderMap,
    require_csrf: bool,
) -> Result<UploadAuthContext, Response> {
    if let Some(authz) = headers
        .get(header::AUTHORIZATION)
        .and_then(|v| v.to_str().ok())
        && let Some(raw_token) = authz.strip_prefix("Bearer ")
    {
        let token = raw_token.trim();
        if token.starts_with("wmu_") {
            let (owner_session_id, sync_id, root) = state
                .sync
                .lock()
                .unwrap()
                .verify_upload_token(token)
                .map_err(|e| match e {
                    UploadTokenError::Expired => auth_err_resp(AuthError::SessionExpired),
                    UploadTokenError::Invalid => auth_err_resp(AuthError::PairingRequired),
                })?;
            let ctx = state
                .auth
                .lock()
                .unwrap()
                .verify_active_session(&owner_session_id)
                .map_err(auth_err_resp)?;
            if !ctx.has_scope(Scope::Write) {
                return Err(json_err(
                    StatusCode::FORBIDDEN,
                    "insufficient_scope",
                    "requires write scope",
                ));
            }
            return Ok(UploadAuthContext {
                ctx,
                bound_sync_id: Some(sync_id),
                bound_root: Some(root),
            });
        }
    }

    let ctx = authenticate_scoped(state, headers, Scope::Write, require_csrf)?;
    Ok(UploadAuthContext {
        ctx,
        bound_sync_id: None,
        bound_root: None,
    })
}

pub fn authenticate_any_scope(
    state: &AppState,
    headers: &HeaderMap,
    any_of: &[Scope],
    require_csrf: bool,
) -> Result<AuthContext, Response> {
    let ctx = authenticate(state, headers, require_csrf)?;
    if any_of.iter().any(|s| ctx.has_scope(*s)) {
        return Ok(ctx);
    }
    Err(json_err(
        StatusCode::FORBIDDEN,
        "insufficient_scope",
        "insufficient scope for this operation",
    ))
}

fn require_manage(
    state: &AppState,
    headers: &HeaderMap,
    require_csrf: bool,
) -> Result<AuthContext, Response> {
    let ctx = authenticate(state, headers, require_csrf)?;
    if ctx.kind != CredentialKind::Browser || !ctx.has_scope(Scope::Manage) {
        return Err(json_err(
            StatusCode::FORBIDDEN,
            "manage_required",
            "browser manage session required",
        ));
    }
    Ok(ctx)
}

#[derive(Serialize)]
struct StatusResponse {
    api: u32,
    model: String,
    serial: String,
    name: &'static str,
    mode: &'static str,
    auth: AuthStatus,
    limits: LimitsStatus,
}

#[derive(Serialize)]
struct AuthStatus {
    pairing: bool,
    high_security: bool,
    all_apis_authenticated: bool,
    oauth2: bool,
}

#[derive(Serialize)]
struct LimitsStatus {
    max_concurrent_uploads: u32,
}

async fn get_status(State(state): State<Arc<AppState>>) -> impl IntoResponse {
    let pairing = state.auth.lock().unwrap().pairing_active();
    let body = StatusResponse {
        api: 1,
        model: state.model.clone(),
        serial: state.serial.clone(),
        name: "musicOS",
        mode: state.mode.as_str(),
        auth: AuthStatus {
            pairing,
            high_security: state.high_security.load(Ordering::Relaxed),
            all_apis_authenticated: true,
            oauth2: false,
        },
        limits: LimitsStatus {
            max_concurrent_uploads: 2,
        },
    };
    (StatusCode::OK, axum::Json(body))
}

#[derive(Deserialize)]
struct BrowserClaimReq {
    code: String,
    #[serde(default)]
    label: Option<String>,
    #[serde(default)]
    remember: bool,
}

async fn post_browser_claim(
    State(state): State<Arc<AppState>>,
    axum::Json(req): axum::Json<BrowserClaimReq>,
) -> Response {
    let now = Instant::now();
    {
        let mut rate = state.rate.lock().unwrap();
        if let Err(wait) = rate.allow_claim(now) {
            return rate_limited_resp(wait);
        }
    }

    let claim_res = {
        let mut auth = state.auth.lock().unwrap();
        auth.claim_browser(req.code.trim(), req.label.as_deref(), req.remember)
    };

    match claim_res {
        Ok((cookie_val, csrf, max_age, session)) => {
            state.rate.lock().unwrap().record_auth_success();
            state.rpc_handle().notify_pair_consumed();

            let mut cookie = format!("wm_sid={cookie_val}; HttpOnly; SameSite=Strict; Path=/");
            if let Some(secs) = max_age {
                cookie.push_str(&format!("; Max-Age={secs}"));
            }
            let body = serde_json::json!({
                "session": session,
                "csrf_token": csrf,
            });
            let mut resp = (StatusCode::OK, axum::Json(body)).into_response();
            if let Ok(v) = HeaderValue::from_str(&cookie) {
                resp.headers_mut().insert(header::SET_COOKIE, v);
            }
            resp
        }
        Err(e) => {
            state.rate.lock().unwrap().record_auth_failure(now);
            auth_err_resp(e)
        }
    }
}

async fn get_auth_me(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    let ctx = match authenticate(&state, &headers, false) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let body = serde_json::json!({
        "session_id": ctx.session_id,
        "kind": ctx.kind,
        "label": ctx.label,
        "scopes": ctx.scopes,
        "csrf_token": ctx.csrf_token,
        "high_security": state.high_security.load(Ordering::Relaxed),
        "hostname": state.hostname,
        "lan_ip": state.lan_ip,
    });
    (StatusCode::OK, axum::Json(body)).into_response()
}

async fn post_auth_logout(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    let ctx = match authenticate(&state, &headers, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let _ = state.auth.lock().unwrap().revoke_session(&ctx.session_id, "logout");
    let mut resp = (StatusCode::OK, axum::Json(serde_json::json!({"ok": true}))).into_response();
    if ctx.kind == CredentialKind::Browser {
        resp.headers_mut().insert(
            header::SET_COOKIE,
            HeaderValue::from_static("wm_sid=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0"),
        );
    }
    resp
}

#[derive(Deserialize)]
struct AgentRequestBody {
    name: String,
    scopes: Vec<String>,
}

async fn post_agent_request(
    State(state): State<Arc<AppState>>,
    axum::Json(req): axum::Json<AgentRequestBody>,
) -> Response {
    let now = Instant::now();
    {
        let mut rate = state.rate.lock().unwrap();
        if let Err(wait) = rate.allow_agent_request(now) {
            return rate_limited_resp(wait);
        }
    }
    let scopes = match Scope::parse_list(&req.scopes) {
        Ok(s) => s,
        Err(m) => return json_err(StatusCode::BAD_REQUEST, "bad_request", &m),
    };
    let res = state.auth.lock().unwrap().request_agent(&req.name, scopes);
    match res {
        Ok((request_id, user_code, poll_secret, expires_in)) => (
            StatusCode::CREATED,
            axum::Json(serde_json::json!({
                "request_id": request_id,
                "user_code": user_code,
                "poll_secret": poll_secret,
                "expires_in": expires_in,
                "pair_path": format!("/pair-agent?code={user_code}"),
            })),
        )
            .into_response(),
        Err(e) => auth_err_resp(e),
    }
}

async fn get_agent_request(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let secret = headers
        .get("x-poll-secret")
        .and_then(|v| v.to_str().ok())
        .unwrap_or("");
    let res = state.auth.lock().unwrap().poll_agent_request(&id, secret);
    match res {
        Ok(AgentPollOutcome::Pending) => (
            StatusCode::ACCEPTED,
            axum::Json(serde_json::json!({ "status": "pending" })),
        )
            .into_response(),
        Ok(AgentPollOutcome::Approved {
            token,
            scopes,
            expires_at,
        }) => (
            StatusCode::OK,
            axum::Json(serde_json::json!({
                "token": token,
                "scopes": scopes,
                "expires_at": expires_at,
            })),
        )
            .into_response(),
        Ok(AgentPollOutcome::Denied) => {
            json_err(StatusCode::FORBIDDEN, "denied", "agent pairing denied")
        }
        Ok(AgentPollOutcome::Expired) => {
            json_err(StatusCode::GONE, "expired", "agent pairing expired")
        }
        Err(e) => auth_err_resp(e),
    }
}

async fn get_agent_pending_by_code(
    State(state): State<Arc<AppState>>,
    Path(code): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = require_manage(&state, &headers, false) {
        return r;
    }
    let mut auth = state.auth.lock().unwrap();
    let Some(req) = auth.lookup_agent_by_code(code.trim()) else {
        return auth_err_resp(AuthError::NotFound);
    };
    (
        StatusCode::OK,
        axum::Json(serde_json::json!({
            "name": req.name,
            "user_code": req.user_code,
            "requested_scopes": req.requested_scopes,
            "expires_at": req.expires_at,
        })),
    )
        .into_response()
}

#[derive(Deserialize)]
struct AgentApproveBody {
    code: String,
    scopes: Vec<String>,
}

async fn post_agent_approve(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<AgentApproveBody>,
) -> Response {
    let ctx = match require_manage(&state, &headers, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    {
        let mut rate = state.rate.lock().unwrap();
        if let Err(wait) = rate.allow_agent_approve(Instant::now()) {
            return rate_limited_resp(wait);
        }
    }
    let scopes = match Scope::parse_list(&req.scopes) {
        Ok(s) => s,
        Err(m) => return json_err(StatusCode::BAD_REQUEST, "bad_request", &m),
    };
    let hs = state.high_security.load(Ordering::Relaxed);
    let approve_res = {
        let mut auth = state.auth.lock().unwrap();
        auth.approve_agent(req.code.trim(), scopes.clone(), &ctx.label, hs)
    };
    let (confirm_id, agent_name, awaiting_device) = match approve_res {
        Ok(v) => v,
        Err(e) => return auth_err_resp(e),
    };

    if awaiting_device {
        let scopes_csv = Scope::to_strings(&scopes).join(",");
        let rpc = state.rpc_handle();
        if let Err(err) = rpc
            .request_confirm(
                confirm_id.clone(),
                "agent".to_string(),
                agent_name,
                scopes_csv,
                req.code.trim().to_string(),
                ctx.label,
                60,
            )
            .await
        {
            state.auth.lock().unwrap().cancel_agent_approval(&confirm_id);
            return map_confirm_rpc_err(err);
        }
        return (
            StatusCode::ACCEPTED,
            axum::Json(serde_json::json!({
                "confirmation_id": confirm_id,
                "status": "awaiting_device",
            })),
        )
            .into_response();
    }

    (
        StatusCode::OK,
        axum::Json(serde_json::json!({
            "confirmation_id": confirm_id,
            "status": "approved",
        })),
    )
        .into_response()
}

async fn get_agent_approval(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = require_manage(&state, &headers, false) {
        return r;
    }
    match state.auth.lock().unwrap().poll_agent_approval(&id) {
        Ok(status) => (
            StatusCode::OK,
            axum::Json(serde_json::json!({ "status": status })),
        )
            .into_response(),
        Err(e) => auth_err_resp(e),
    }
}

async fn get_auth_sessions(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = require_manage(&state, &headers, false) {
        return r;
    }
    let sessions: Vec<PublicSession> = state.auth.lock().unwrap().list_sessions();
    (
        StatusCode::OK,
        axum::Json(serde_json::json!({ "sessions": sessions })),
    )
        .into_response()
}

async fn delete_auth_session(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match require_manage(&state, &headers, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    match state.auth.lock().unwrap().revoke_session(&id, &ctx.label) {
        Ok(()) => (StatusCode::OK, axum::Json(serde_json::json!({ "ok": true }))).into_response(),
        Err(e) => auth_err_resp(e),
    }
}

#[derive(Deserialize)]
struct ManualTokenBody {
    name: String,
    scopes: Vec<String>,
}

async fn post_auth_tokens(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<ManualTokenBody>,
) -> Response {
    let ctx = match require_manage(&state, &headers, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    {
        let mut rate = state.rate.lock().unwrap();
        if let Err(wait) = rate.allow_manual_token(Instant::now()) {
            return rate_limited_resp(wait);
        }
    }
    let scopes = match Scope::parse_list(&req.scopes) {
        Ok(s) => s,
        Err(m) => return json_err(StatusCode::BAD_REQUEST, "bad_request", &m),
    };
    let hs = state.high_security.load(Ordering::Relaxed);
    let create_res = {
        let mut auth = state.auth.lock().unwrap();
        auth.create_manual_token(&req.name, scopes.clone(), &ctx.label, hs)
    };
    match create_res {
        Ok(ManualTokenCreate::Issued { token, session }) => (
            StatusCode::CREATED,
            axum::Json(serde_json::json!({ "token": token, "session": session })),
        )
            .into_response(),
        Ok(ManualTokenCreate::AwaitingDevice { confirm_id, name }) => {
            let scopes_csv = Scope::to_strings(&scopes).join(",");
            let rpc = state.rpc_handle();
            if let Err(err) = rpc
                .request_confirm(
                    confirm_id.clone(),
                    "token".to_string(),
                    name,
                    scopes_csv,
                    String::new(),
                    ctx.label,
                    60,
                )
                .await
            {
                state.auth.lock().unwrap().cancel_manual_token(&confirm_id);
                return map_confirm_rpc_err(err);
            }
            (
                StatusCode::ACCEPTED,
                axum::Json(serde_json::json!({
                    "confirmation_id": confirm_id,
                    "status": "awaiting_device",
                })),
            )
                .into_response()
        }
        Err(e) => auth_err_resp(e),
    }
}

async fn get_auth_token_pending(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = require_manage(&state, &headers, false) {
        return r;
    }
    match state.auth.lock().unwrap().poll_manual_token(&id) {
        Ok(ManualTokenPoll::Pending) => (
            StatusCode::ACCEPTED,
            axum::Json(serde_json::json!({ "status": "pending" })),
        )
            .into_response(),
        Ok(ManualTokenPoll::Issued { token, session }) => (
            StatusCode::OK,
            axum::Json(serde_json::json!({
                "status": "approved",
                "token": token,
                "session": session,
            })),
        )
            .into_response(),
        Ok(ManualTokenPoll::Denied) => {
            json_err(StatusCode::FORBIDDEN, "denied", "token creation denied")
        }
        Ok(ManualTokenPoll::Expired) => {
            json_err(StatusCode::GONE, "expired", "token confirmation expired")
        }
        Err(e) => auth_err_resp(e),
    }
}

fn map_confirm_rpc_err(err: RpcBridgeError) -> Response {
    match err {
        RpcBridgeError::Offline => json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "player_offline",
            "device UI unavailable for confirmation",
        ),
        RpcBridgeError::Busy => json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "device_busy",
            "another device confirmation is already active",
        ),
        RpcBridgeError::Rejected(m) => {
            json_err(StatusCode::SERVICE_UNAVAILABLE, "pairing_disabled", &m)
        }
    }
}

async fn protected_stub(
    State(state): State<Arc<AppState>>,
    method: Method,
    headers: HeaderMap,
) -> Response {
    let need_csrf = !matches!(method, Method::GET | Method::HEAD);
    let ctx = match authenticate(&state, &headers, need_csrf) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if state.storage_quiescing.load(Ordering::Relaxed) {
        return json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "storage_busy",
            "storage is quiescing for UMS or unmount",
        );
    }
    if !ctx.has_scope(Scope::Read) {
        return json_err(
            StatusCode::FORBIDDEN,
            "insufficient_scope",
            "requires read scope",
        );
    }
    json_err(
        StatusCode::NOT_IMPLEMENTED,
        "unsupported",
        "endpoint scheduled for ADR-0103 P2/P3",
    )
}

async fn spa_fallback(
    State(state): State<Arc<AppState>>,
    uri: axum::http::Uri,
    headers: HeaderMap,
) -> Response {
    let p = uri.path();
    if p.starts_with("/api/") || p == "/mcp" {
        return json_err(StatusCode::NOT_FOUND, "not_found", "endpoint not found");
    }
    if let Some(resp) = webui::try_serve_spa_or_asset(&state.web_root, p, &headers) {
        return resp;
    }
    (StatusCode::NOT_FOUND, "not found").into_response()
}

fn prefers_english(headers: &HeaderMap) -> bool {
    headers
        .get(header::ACCEPT_LANGUAGE)
        .and_then(|v| v.to_str().ok())
        .and_then(|s| s.split(',').next())
        .map(|first| first.trim().to_ascii_lowercase().starts_with("en"))
        .unwrap_or(false)
}

async fn page_index(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Some(resp) = webui::try_serve_spa_or_asset(&state.web_root, "/", &headers) {
        return resp;
    }
    if prefers_english(&headers) {
        return Html(r#"<!doctype html><html lang="en-US"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>musicOS Web</title><style>body{font-family:system-ui,sans-serif;max-width:480px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}a,button{color:#6cf}button{background:#222;border:1px solid #444;padding:.6rem 1rem;border-radius:6px;cursor:pointer}input{width:100%;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.4rem 0}pre{background:#1a1a1a;padding:.8rem;border-radius:6px;overflow:auto}</style></head><body><h1>musicOS Web (P1)</h1><p id="status">Checking session…</p><p><a href="/pair">Pair Browser</a> · <a href="/pair-agent">Approve Agent</a></p><div id="sessions"></div><script src="/pair.js"></script></body></html>"#).into_response();
    }
    Html(r#"<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>musicOS Web</title><style>body{font-family:system-ui,sans-serif;max-width:480px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}a,button{color:#6cf}button{background:#222;border:1px solid #444;padding:.6rem 1rem;border-radius:6px;cursor:pointer}input{width:100%;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.4rem 0}pre{background:#1a1a1a;padding:.8rem;border-radius:6px;overflow:auto}</style></head><body><h1>musicOS Web (P1)</h1><p id="status">检查会话中…</p><p><a href="/pair">配对浏览器</a> · <a href="/pair-agent">审批 Agent</a></p><div id="sessions"></div><script src="/pair.js"></script></body></html>"#).into_response()
}

async fn page_pair(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Some(resp) = webui::try_serve_spa_or_asset(&state.web_root, "/pair", &headers) {
        return resp;
    }
    if prefers_english(&headers) {
        return Html(r#"<!doctype html><html lang="en-US"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Pair Browser - musicOS</title><style>body{font-family:system-ui,sans-serif;max-width:440px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}input[type=text]{width:100%;font-size:1.5rem;letter-spacing:.2em;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.5rem 0}button{width:100%;padding:.75rem;background:#2a6df4;color:#fff;border:0;border-radius:6px;font-size:1rem;cursor:pointer;margin-top:.8rem}label{display:block;margin:.6rem 0;color:#bbb}</style></head><body><h1>Pair Browser</h1><p>Enter the 8-digit pairing code shown on your Walkman:</p><form id="pair-form"><input id="code" type="text" maxlength="8" autocomplete="one-time-code" placeholder="12345678"><input id="label" type="text" placeholder="Device name (optional)"><label><input id="remember" type="checkbox"> Remember this device (30 days)</label><button type="submit">Pair</button></form><p id="msg"></p><script src="/pair.js"></script></body></html>"#).into_response();
    }
    Html(r#"<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>配对浏览器 - musicOS</title><style>body{font-family:system-ui,sans-serif;max-width:440px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}input[type=text]{width:100%;font-size:1.5rem;letter-spacing:.2em;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.5rem 0}button{width:100%;padding:.75rem;background:#2a6df4;color:#fff;border:0;border-radius:6px;font-size:1rem;cursor:pointer;margin-top:.8rem}label{display:block;margin:.6rem 0;color:#bbb}</style></head><body><h1>配对浏览器</h1><p>请输入 Walkman 屏幕上显示的 8 位配对码：</p><form id="pair-form"><input id="code" type="text" maxlength="8" autocomplete="one-time-code" placeholder="12345678"><input id="label" type="text" placeholder="设备名称（可选）"><label><input id="remember" type="checkbox"> 记住此设备（30 天）</label><button type="submit">确认配对</button></form><p id="msg"></p><script src="/pair.js"></script></body></html>"#).into_response()
}

async fn page_pair_agent(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Some(resp) = webui::try_serve_spa_or_asset(&state.web_root, "/pair-agent", &headers) {
        return resp;
    }
    if prefers_english(&headers) {
        return Html(r#"<!doctype html><html lang="en-US"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Approve Agent - musicOS</title><style>body{font-family:system-ui,sans-serif;max-width:440px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}input[type=text]{width:100%;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.4rem 0}button{width:100%;padding:.75rem;background:#2a6df4;color:#fff;border:0;border-radius:6px;font-size:1rem;cursor:pointer;margin-top:.8rem}label{display:block;margin:.4rem 0}</style></head><body><h1>Approve Agent</h1><form id="agent-form"><input id="agent-code" type="text" maxlength="8" placeholder="8-digit agent pairing code"><label><input type="checkbox" name="scope" value="read" checked> read (read-only)</label><label><input type="checkbox" name="scope" value="write" checked> write (upload / write)</label><label><input type="checkbox" name="scope" value="delete"> delete</label><label><input type="checkbox" name="scope" value="control"> control</label><button type="submit">Approve</button></form><p id="msg"></p><script src="/pair.js"></script></body></html>"#).into_response();
    }
    Html(r#"<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>审批 Agent - musicOS</title><style>body{font-family:system-ui,sans-serif;max-width:440px;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}input[type=text]{width:100%;padding:.6rem;box-sizing:border-box;background:#1c1c1c;color:#fff;border:1px solid #444;border-radius:6px;margin:.4rem 0}button{width:100%;padding:.75rem;background:#2a6df4;color:#fff;border:0;border-radius:6px;font-size:1rem;cursor:pointer;margin-top:.8rem}label{display:block;margin:.4rem 0}</style></head><body><h1>审批 Agent</h1><form id="agent-form"><input id="agent-code" type="text" maxlength="8" placeholder="8 位 Agent 配对码"><label><input type="checkbox" name="scope" value="read" checked> read（只读）</label><label><input type="checkbox" name="scope" value="write" checked> write（上传/写入）</label><label><input type="checkbox" name="scope" value="delete"> delete（删除）</label><label><input type="checkbox" name="scope" value="control"> control（播控 V2）</label><button type="submit">请求批准</button></form><p id="msg"></p><script src="/pair.js"></script></body></html>"#).into_response()
}

async fn asset_pair_js() -> impl IntoResponse {
    (
        StatusCode::OK,
        [(
            header::CONTENT_TYPE,
            HeaderValue::from_static("application/javascript; charset=utf-8"),
        )],
        r#"(() => {
  const isEn = (document.documentElement.lang || navigator.language || '').toLowerCase().startsWith('en');
  const qs = new URLSearchParams(location.search);
  const codeIn = document.getElementById('code');
  if (codeIn && qs.get('code')) codeIn.value = qs.get('code');
  const aCode = document.getElementById('agent-code');
  if (aCode && qs.get('code')) aCode.value = qs.get('code');

  const pairForm = document.getElementById('pair-form');
  if (pairForm) {
    pairForm.addEventListener('submit', async (e) => {
      e.preventDefault();
      const msg = document.getElementById('msg');
      msg.textContent = isEn ? 'Submitting…' : '提交中…';
      const r = await fetch('/api/v1/auth/browser/claim', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          code: codeIn.value.trim(),
          label: (document.getElementById('label').value || '').trim() || undefined,
          remember: document.getElementById('remember').checked
        })
      });
      const j = await r.json();
      if (r.ok) { msg.textContent = isEn ? 'Paired, redirecting…' : '配对成功，正在跳转…'; location.href = '/'; }
      else { msg.textContent = (isEn ? 'Failed: ' : '失败：') + (j.error && j.error.message || r.status); }
    });
  }

  const agentForm = document.getElementById('agent-form');
  if (agentForm) {
    agentForm.addEventListener('submit', async (e) => {
      e.preventDefault();
      const msg = document.getElementById('msg');
      const me = await fetch('/api/v1/auth/me');
      if (!me.ok) { msg.textContent = isEn ? 'Please pair browser first' : '请先配对浏览器'; return; }
      const meJson = await me.json();
      const scopes = [...document.querySelectorAll('input[name=scope]:checked')].map(el => el.value);
      const r = await fetch('/api/v1/auth/agent/approve', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': meJson.csrf_token || '' },
        body: JSON.stringify({ code: aCode.value.trim(), scopes })
      });
      const j = await r.json();
      msg.textContent = r.ok
        ? (isEn ? ('Status: ' + j.status + ' (confirm on Walkman)') : ('状态：' + j.status + '（请在 Walkman 屏幕确认）'))
        : ((isEn ? 'Failed: ' : '失败：') + (j.error && j.error.message || r.status));
    });
  }

  const statusEl = document.getElementById('status');
  if (statusEl) {
    fetch('/api/v1/auth/me').then(async (r) => {
      if (!r.ok) { statusEl.textContent = isEn ? 'Not paired (pair browser first)' : '未配对（请先前往配对浏览器）'; return; }
      const me = await r.json();
      statusEl.textContent = isEn
        ? ('Signed in: ' + me.label + ' (High security: ' + (me.high_security ? 'On' : 'Off') + ')')
        : ('已登录：' + me.label + '（高安全模式：' + (me.high_security ? '开' : '关') + '）');
    });
  }
})();"#,
    )
}
