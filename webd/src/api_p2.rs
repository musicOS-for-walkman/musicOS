//! ADR-0103 P2 REST endpoints: storage, whitelisted files, streaming downloads,
//! resumable chunked uploads, Trash, playlists, library queries, jobs, and sync sessions.

use std::collections::BTreeMap;
use std::fs::{self, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::sync::Arc;
use std::sync::atomic::Ordering;

use axum::body::Body;
use axum::extract::{Path, Query, State};
use axum::http::header::{self, HeaderMap, HeaderValue};
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use http_body_util::BodyExt;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};

use crate::auth::{AuthContext, Scope};
use crate::http::{AppState, authenticate_scoped, json_err};
use crate::media::{MAX_SINGLE_PUT_BYTES, MediaError, RootKind, hex_encode, random_hex_id};
use crate::playlists;
use crate::sync::{
    SYNC_LEASE_TTL_S, SyncError, SyncPlanRequest, UPLOAD_LEASE_TTL_S, compute_sync_plan,
};
use crate::uploads::{UploadError, parse_chunk_offset};

fn media_err_resp(err: MediaError) -> Response {
    match err {
        MediaError::InvalidPath(m) => json_err(StatusCode::BAD_REQUEST, "invalid_path", &m),
        MediaError::NotFound(m) => json_err(StatusCode::NOT_FOUND, "not_found", &m),
        MediaError::ReadOnly(m) => json_err(StatusCode::FORBIDDEN, "read_only", &m),
        MediaError::Conflict {
            code,
            message,
            existing_path,
        } => {
            let mut details = serde_json::Map::new();
            if let Some(p) = existing_path {
                details.insert("existing_path".to_string(), Value::String(p));
            }
            let body = json!({
                "error": {
                    "code": code,
                    "message": message,
                    "details": details,
                }
            });
            (StatusCode::CONFLICT, axum::Json(body)).into_response()
        }
        MediaError::DiskFull {
            required,
            available,
        } => {
            let body = json!({
                "error": {
                    "code": "disk_full",
                    "message": "insufficient storage space",
                    "details": { "required_bytes": required, "available_bytes": available }
                }
            });
            (StatusCode::INSUFFICIENT_STORAGE, axum::Json(body)).into_response()
        }
        MediaError::ChecksumMismatch { expected, actual } => {
            let body = json!({
                "error": {
                    "code": "checksum_mismatch",
                    "message": "uploaded file SHA-256 does not match X-Content-SHA256",
                    "details": { "expected": expected, "actual": actual }
                }
            });
            (StatusCode::UNPROCESSABLE_ENTITY, axum::Json(body)).into_response()
        }
        MediaError::TooLarge(m) => json_err(StatusCode::PAYLOAD_TOO_LARGE, "too_large", &m),
        MediaError::Io(m) => json_err(StatusCode::INTERNAL_SERVER_ERROR, "io_error", &m),
    }
}

fn upload_err_resp(err: UploadError) -> Response {
    match err {
        UploadError::Media(m) => media_err_resp(m),
        UploadError::NotFound => json_err(StatusCode::NOT_FOUND, "not_found", "upload not found"),
        UploadError::Forbidden(m) => json_err(StatusCode::FORBIDDEN, "denied", &m),
        UploadError::TooManyConcurrent => json_err(
            StatusCode::CONFLICT,
            "upload_exists",
            "maximum concurrent uploads (2) reached",
        ),
        UploadError::OffsetMismatch { expected, got } => {
            let body = json!({
                "error": {
                    "code": "conflict",
                    "message": format!("upload offset mismatch: expected {expected}, got {got}"),
                    "details": { "expected_offset": expected, "got_offset": got }
                }
            });
            (StatusCode::CONFLICT, axum::Json(body)).into_response()
        }
        UploadError::BadRequest(m) => json_err(StatusCode::BAD_REQUEST, "bad_request", &m),
        UploadError::StorageChanged => json_err(
            StatusCode::CONFLICT,
            "conflict",
            "storage medium changed or was unmounted; upload invalidated",
        ),
    }
}

fn sync_err_resp(err: SyncError) -> Response {
    match err {
        SyncError::Busy(m) => json_err(StatusCode::CONFLICT, "conflict", &m),
        SyncError::NotFound => {
            json_err(StatusCode::NOT_FOUND, "not_found", "sync session not found")
        }
        SyncError::Forbidden => json_err(
            StatusCode::FORBIDDEN,
            "denied",
            "sync session belongs to another credential",
        ),
        SyncError::Media(m) => media_err_resp(m),
    }
}

fn check_not_quiescing(state: &AppState) -> Result<(), Response> {
    if state.storage_quiescing.load(Ordering::SeqCst) {
        return Err(json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "storage_busy",
            "storage is quiescing for UMS or SD unmount",
        ));
    }
    Ok(())
}

fn renew_lease(state: &AppState, ttl_s: u32) {
    state.sync.lock().unwrap().mark_lease_held(ttl_s > 0);
    state.rpc_handle().set_lease(ttl_s);
}

fn record_file_mutation(state: &AppState, sync_id: Option<&str>, ctx: &AuthContext) {
    let mut sync = state.sync.lock().unwrap();
    let in_batch = sync.record_mutation(sync_id, &ctx.session_id);
    if in_batch {
        sync.mark_lease_held(true);
        drop(sync);
        state.rpc_handle().set_lease(SYNC_LEASE_TTL_S);
    }
}

/* ---- Storage --------------------------------------------------------- */

pub async fn get_storage(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let sd = state.media.root_status(RootKind::Sd);
    let internal = state.media.root_status(RootKind::Internal);
    let daemon = state
        .rpc_handle()
        .call("storage.get", json!({}), false)
        .await
        .ok();
    let quiescing = state.storage_quiescing.load(Ordering::SeqCst);
    (
        StatusCode::OK,
        axum::Json(json!({
            "quiescing": quiescing,
            "roots": {
                "sd": sd,
                "internal": internal,
            },
            "daemon": daemon,
        })),
    )
        .into_response()
}

/* ---- Files: list / stat / download / put / mkdir / move / delete ----- */

#[derive(Deserialize)]
pub struct ListFilesQuery {
    pub path: Option<String>,
    pub offset: Option<usize>,
    pub limit: Option<usize>,
}

pub async fn get_files_list(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    Query(q): Query<ListFilesQuery>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let offset = q.offset.unwrap_or(0);
    let limit = q.limit.unwrap_or(200).clamp(1, 1000);
    match state.media.list_dir(q.path.as_deref(), offset, limit) {
        Ok((path, entries, total)) => (
            StatusCode::OK,
            axum::Json(json!({
                "path": path,
                "entries": entries,
                "total": total,
                "offset": offset,
                "limit": limit,
            })),
        )
            .into_response(),
        Err(e) => media_err_resp(e),
    }
}

pub async fn head_file(
    State(state): State<Arc<AppState>>,
    Path(raw_path): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let vpath = format!("/{raw_path}");
    match state.media.stat(&vpath) {
        Ok((_, meta)) => {
            let mut resp = StatusCode::OK.into_response();
            let h = resp.headers_mut();
            h.insert(header::CONTENT_LENGTH, HeaderValue::from(meta.size));
            h.insert(header::ACCEPT_RANGES, HeaderValue::from_static("bytes"));
            if let Ok(v) = HeaderValue::from_str(&meta.etag) {
                h.insert(header::ETAG, v);
            }
            h.insert(
                header::CONTENT_TYPE,
                HeaderValue::from_static("application/octet-stream"),
            );
            resp
        }
        Err(e) => media_err_resp(e),
    }
}

pub async fn get_file_download(
    State(state): State<Arc<AppState>>,
    Path(raw_path): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let vpath = format!("/{raw_path}");
    let (mut file, meta) = match state.media.open_for_read(&vpath) {
        Ok(x) => x,
        Err(e) => return media_err_resp(e),
    };

    let total = meta.size;
    let range_hdr = headers
        .get(header::RANGE)
        .and_then(|v| v.to_str().ok())
        .map(String::from);

    let (status, start, len) = if let Some(ref rh) = range_hdr {
        match parse_http_range(rh, total) {
            Some((s, e)) => (StatusCode::PARTIAL_CONTENT, s, e - s + 1),
            None => {
                let mut r = json_err(
                    StatusCode::RANGE_NOT_SATISFIABLE,
                    "bad_request",
                    "invalid byte range",
                );
                if let Ok(v) = HeaderValue::from_str(&format!("bytes */{total}")) {
                    r.headers_mut().insert(header::CONTENT_RANGE, v);
                }
                return r;
            }
        }
    } else {
        (StatusCode::OK, 0, total)
    };

    // Stream via bounded channel from spawn_blocking so memory stays ~64 KiB even for 100 MB FLACs.
    let (tx, rx) = tokio::sync::mpsc::channel::<Result<axum::body::Bytes, std::io::Error>>(4);
    let quiescing_flag = Arc::clone(&state);
    tokio::task::spawn_blocking(move || {
        if start > 0 && let Err(e) = file.seek(SeekFrom::Start(start)) {
            let _ = tx.blocking_send(Err(e));
            return;
        }
        let mut remaining = len;
        let mut buf = vec![0u8; 64 * 1024];
        while remaining > 0 {
            if quiescing_flag.storage_quiescing.load(Ordering::SeqCst) {
                let _ = tx.blocking_send(Err(std::io::Error::other("storage quiescing")));
                return;
            }
            let want = (remaining as usize).min(buf.len());
            match file.read(&mut buf[..want]) {
                Ok(0) => break,
                Ok(n) => {
                    remaining -= n as u64;
                    if tx
                        .blocking_send(Ok(axum::body::Bytes::copy_from_slice(&buf[..n])))
                        .is_err()
                    {
                        return;
                    }
                }
                Err(e) => {
                    let _ = tx.blocking_send(Err(e));
                    return;
                }
            }
        }
    });

    let body = Body::new(MpscBody { rx });
    let mut resp = (status, body).into_response();
    let h = resp.headers_mut();
    h.insert(
        header::CONTENT_TYPE,
        HeaderValue::from_static("application/octet-stream"),
    );
    h.insert(header::CONTENT_LENGTH, HeaderValue::from(len));
    h.insert(header::ACCEPT_RANGES, HeaderValue::from_static("bytes"));
    if let Ok(v) = HeaderValue::from_str(&meta.etag) {
        h.insert(header::ETAG, v);
    }
    if status == StatusCode::PARTIAL_CONTENT
        && let Ok(v) = HeaderValue::from_str(&format!(
            "bytes {}-{}/{total}",
            start,
            start + len.saturating_sub(1)
        ))
    {
        h.insert(header::CONTENT_RANGE, v);
    }
    // Always force attachment download (ADR-0103 D3: never inline HTML/SVG).
    let safe_name = sanitize_disp_filename(&meta.name);
    if let Ok(v) = HeaderValue::from_str(&format!("attachment; filename=\"{safe_name}\"")) {
        h.insert(header::CONTENT_DISPOSITION, v);
    }
    resp
}

#[derive(Deserialize)]
pub struct PutFileQuery {
    pub overwrite: Option<String>,
    pub sync_id: Option<String>,
}

pub async fn put_file_small(
    State(state): State<Arc<AppState>>,
    Path(raw_path): Path<String>,
    Query(q): Query<PutFileQuery>,
    headers: HeaderMap,
    mut body: Body,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    if let Some(ref sid) = q.sync_id
        && let Err(e) = state.sync.lock().unwrap().validate_sync_id(sid, &ctx.session_id)
    {
        return sync_err_resp(e);
    }

    let overwrite = q
        .overwrite
        .as_deref()
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false);
    let if_none_match = headers
        .get(header::IF_NONE_MATCH)
        .and_then(|v| v.to_str().ok())
        .map(|s| s.trim() == "*")
        .unwrap_or(false);
    let effective_overwrite = overwrite && !if_none_match;

    let expected_sha = headers
        .get("x-content-sha256")
        .and_then(|v| v.to_str().ok())
        .map(|s| s.trim().to_ascii_lowercase());
    if let Some(ref sha) = expected_sha
        && (sha.len() != 64 || !sha.bytes().all(|b| b.is_ascii_hexdigit()))
    {
        return json_err(
            StatusCode::BAD_REQUEST,
            "bad_request",
            "X-Content-SHA256 must be 64 hex chars",
        );
    }

    let declared_len = headers
        .get(header::CONTENT_LENGTH)
        .and_then(|v| v.to_str().ok())
        .and_then(|s| s.parse::<u64>().ok())
        .unwrap_or(0);
    if declared_len > MAX_SINGLE_PUT_BYTES {
        return media_err_resp(MediaError::TooLarge(
            "single PUT exceeds 32 MiB; use chunked /api/v1/uploads".to_string(),
        ));
    }

    let vpath = format!("/{raw_path}");
    let resolved = match state.media.resolve(&vpath) {
        Ok(r) => r,
        Err(e) => return media_err_resp(e),
    };
    let media_id = match state
        .media
        .ensure_writable_and_space(resolved.root, declared_len)
    {
        Ok(id) => id,
        Err(e) => return media_err_resp(e),
    };
    let _target_lock = match state.media.try_lock_target(&resolved.virtual_path) {
        Ok(g) => g,
        Err(e) => return media_err_resp(e),
    };
    if let Err(e) =
        state
            .media
            .preflight_target_write(&resolved, effective_overwrite, expected_sha.as_deref())
    {
        return media_err_resp(e);
    }

    let tmp_id = match random_hex_id() {
        Ok(id) => id,
        Err(e) => return media_err_resp(e),
    };
    let temp_path = match state.media.make_temp_path(resolved.root, &tmp_id) {
        Ok(p) => p,
        Err(e) => return media_err_resp(e),
    };
    let mut file = match OpenOptions::new().create_new(true).write(true).open(&temp_path) {
        Ok(f) => f,
        Err(e) => return media_err_resp(MediaError::Io(format!("open temp failed: {e}"))),
    };

    renew_lease(&state, UPLOAD_LEASE_TTL_S);

    let mut hasher = Sha256::new();
    let mut written: u64 = 0;
    while let Some(frame_res) = body.frame().await {
        if state.storage_quiescing.load(Ordering::SeqCst) {
            drop(file);
            let _ = fs::remove_file(&temp_path);
            return json_err(
                StatusCode::SERVICE_UNAVAILABLE,
                "storage_busy",
                "storage quiesced during upload",
            );
        }
        let frame = match frame_res {
            Ok(f) => f,
            Err(e) => {
                drop(file);
                let _ = fs::remove_file(&temp_path);
                return json_err(
                    StatusCode::BAD_REQUEST,
                    "bad_request",
                    &format!("stream read error: {e}"),
                );
            }
        };
        if let Ok(chunk) = frame.into_data() {
            written = written.saturating_add(chunk.len() as u64);
            if written > MAX_SINGLE_PUT_BYTES {
                drop(file);
                let _ = fs::remove_file(&temp_path);
                return media_err_resp(MediaError::TooLarge(
                    "single PUT exceeds 32 MiB; use chunked /api/v1/uploads".to_string(),
                ));
            }
            if let Err(e) = file.write_all(&chunk) {
                drop(file);
                let _ = fs::remove_file(&temp_path);
                return media_err_resp(MediaError::Io(format!("write failed: {e}")));
            }
            hasher.update(&chunk);
        }
    }

    if let Err(e) = file.sync_all() {
        drop(file);
        let _ = fs::remove_file(&temp_path);
        return media_err_resp(MediaError::Io(format!("fsync failed: {e}")));
    }
    drop(file);

    if state.media.media_identity(resolved.root).ok() != Some(media_id) {
        let _ = fs::remove_file(&temp_path);
        return upload_err_resp(UploadError::StorageChanged);
    }

    let actual_sha = hex_encode(&hasher.finalize());
    if let Some(ref want) = expected_sha
        && !actual_sha.eq_ignore_ascii_case(want)
    {
        let _ = fs::remove_file(&temp_path);
        return media_err_resp(MediaError::ChecksumMismatch {
            expected: want.clone(),
            actual: actual_sha,
        });
    }

    if let Err(e) =
        state
            .media
            .commit_temp_file(&temp_path, &resolved, effective_overwrite, &actual_sha)
    {
        let _ = fs::remove_file(&temp_path);
        return media_err_resp(e);
    }

    record_file_mutation(&state, q.sync_id.as_deref(), &ctx);
    (
        StatusCode::CREATED,
        axum::Json(json!({
            "path": resolved.virtual_path,
            "size": written,
            "sha256": actual_sha,
        })),
    )
        .into_response()
}

#[derive(Deserialize)]
pub struct MkdirBody {
    pub path: String,
}

pub async fn post_files_mkdir(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<MkdirBody>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Write, true) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match state.media.mkdir(&req.path) {
        Ok(path) => (StatusCode::CREATED, axum::Json(json!({ "path": path }))).into_response(),
        Err(e) => media_err_resp(e),
    }
}

#[derive(Deserialize)]
pub struct MoveBody {
    pub from: Option<String>,
    pub to: String,
    #[serde(default)]
    pub overwrite: bool,
    #[serde(default)]
    pub sync_id: Option<String>,
}

pub async fn post_files_move(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<MoveBody>,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let Some(ref from) = req.from else {
        return json_err(StatusCode::BAD_REQUEST, "bad_request", "from is required");
    };
    if let Some(ref sid) = req.sync_id
        && let Err(e) = state.sync.lock().unwrap().validate_sync_id(sid, &ctx.session_id)
    {
        return sync_err_resp(e);
    }
    match state.media.move_path(from, &req.to, req.overwrite) {
        Ok((from_v, to_v)) => {
            record_file_mutation(&state, req.sync_id.as_deref(), &ctx);
            (
                StatusCode::OK,
                axum::Json(json!({ "from": from_v, "to": to_v })),
            )
                .into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

#[derive(Deserialize)]
pub struct DeleteQuery {
    pub sync_id: Option<String>,
}

pub async fn delete_file(
    State(state): State<Arc<AppState>>,
    Path(raw_path): Path<String>,
    Query(q): Query<DeleteQuery>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Delete, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    if let Some(ref sid) = q.sync_id
        && let Err(e) = state.sync.lock().unwrap().validate_sync_id(sid, &ctx.session_id)
    {
        return sync_err_resp(e);
    }
    let vpath = format!("/{raw_path}");
    match state.media.delete_to_trash(&vpath) {
        Ok(entry) => {
            record_file_mutation(&state, q.sync_id.as_deref(), &ctx);
            (StatusCode::OK, axum::Json(json!({ "trashed": entry }))).into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

/* ---- Chunked Resumable Uploads --------------------------------------- */

#[derive(Deserialize)]
pub struct CreateUploadBody {
    pub path: String,
    pub size: u64,
    #[serde(default)]
    pub sha256: Option<String>,
    #[serde(default)]
    pub overwrite: bool,
    #[serde(default)]
    pub sync_id: Option<String>,
}

pub async fn post_upload_create(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<CreateUploadBody>,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    if let Some(ref sid) = req.sync_id
        && let Err(e) = state.sync.lock().unwrap().validate_sync_id(sid, &ctx.session_id)
    {
        return sync_err_resp(e);
    }
    let res = state.uploads.lock().unwrap().create(
        &state.media,
        &ctx.session_id,
        &req.path,
        req.size,
        req.sha256,
        req.overwrite,
        req.sync_id,
    );
    match res {
        Ok(info) => {
            renew_lease(&state, UPLOAD_LEASE_TTL_S);
            (StatusCode::CREATED, axum::Json(info)).into_response()
        }
        Err(e) => upload_err_resp(e),
    }
}

pub async fn get_upload_status(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, false) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match state.uploads.lock().unwrap().get(&state.media, &id, &ctx.session_id) {
        Ok(info) => (StatusCode::OK, axum::Json(info)).into_response(),
        Err(e) => upload_err_resp(e),
    }
}

pub async fn patch_upload_chunk(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let upload_off = headers.get("upload-offset").and_then(|v| v.to_str().ok());
    let content_range = headers
        .get(header::CONTENT_RANGE)
        .and_then(|v| v.to_str().ok());
    let offset = match parse_chunk_offset(upload_off, content_range, body.len() as u64) {
        Ok(o) => o,
        Err(e) => return upload_err_resp(e),
    };

    let res = state.uploads.lock().unwrap().append_chunk(
        &state.media,
        &id,
        &ctx.session_id,
        offset,
        &body,
    );
    match res {
        Ok(info) => {
            renew_lease(&state, UPLOAD_LEASE_TTL_S);
            (StatusCode::OK, axum::Json(info)).into_response()
        }
        Err(e) => upload_err_resp(e),
    }
}

pub async fn post_upload_complete(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let res = state
        .uploads
        .lock()
        .unwrap()
        .complete(&state.media, &id, &ctx.session_id);
    match res {
        Ok(done) => {
            record_file_mutation(&state, done.sync_id.as_deref(), &ctx);
            (StatusCode::OK, axum::Json(done)).into_response()
        }
        Err(e) => upload_err_resp(e),
    }
}

pub async fn delete_upload_cancel(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    match state.uploads.lock().unwrap().cancel(&id, &ctx.session_id) {
        Ok(()) => (StatusCode::OK, axum::Json(json!({ "ok": true }))).into_response(),
        Err(e) => upload_err_resp(e),
    }
}

/* ---- Trash ----------------------------------------------------------- */

pub async fn get_trash_list(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let items = state.media.list_trash();
    (StatusCode::OK, axum::Json(json!({ "items": items }))).into_response()
}

#[derive(Deserialize)]
pub struct RestoreQuery {
    pub overwrite: Option<String>,
}

pub async fn post_trash_restore(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    Query(q): Query<RestoreQuery>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let overwrite = q
        .overwrite
        .as_deref()
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false);
    match state.media.restore_trash(&id, overwrite) {
        Ok(entry) => {
            record_file_mutation(&state, None, &ctx);
            (StatusCode::OK, axum::Json(json!({ "restored": entry }))).into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

pub async fn post_trash_empty(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Delete, true) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match state.media.empty_trash() {
        Ok(removed) => (
            StatusCode::OK,
            axum::Json(json!({ "ok": true, "removed": removed })),
        )
            .into_response(),
        Err(e) => media_err_resp(e),
    }
}

/* ---- Sync Plan & Batch Sessions -------------------------------------- */

pub async fn post_sync_plan(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<SyncPlanRequest>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match compute_sync_plan(&state.media, &req) {
        Ok(plan) => (StatusCode::OK, axum::Json(plan)).into_response(),
        Err(e) => media_err_resp(e),
    }
}

#[derive(Deserialize)]
pub struct SyncBeginBody {
    #[serde(default)]
    pub root: Option<String>,
    #[serde(default)]
    pub label: Option<String>,
}

pub async fn post_sync_begin(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<SyncBeginBody>,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let root = match req.root.as_deref() {
        Some(s) => match RootKind::parse(s) {
            Some(k) => k,
            None => {
                return json_err(
                    StatusCode::BAD_REQUEST,
                    "bad_request",
                    "root must be sd or internal",
                );
            }
        },
        None => RootKind::Sd,
    };
    if let Err(e) = state.media.ensure_writable_and_space(root, 0) {
        return media_err_resp(e);
    }
    let res = state
        .sync
        .lock()
        .unwrap()
        .begin(&ctx.session_id, root, req.label.as_deref());
    match res {
        Ok(info) => {
            renew_lease(&state, SYNC_LEASE_TTL_S);
            (StatusCode::CREATED, axum::Json(info)).into_response()
        }
        Err(e) => sync_err_resp(e),
    }
}

pub async fn get_sync_status(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let active = state.sync.lock().unwrap().active_info();
    let active_uploads = state.uploads.lock().unwrap().active_count();
    (
        StatusCode::OK,
        axum::Json(json!({
            "active_session": active,
            "active_uploads": active_uploads,
            "quiescing": state.storage_quiescing.load(Ordering::SeqCst),
        })),
    )
        .into_response()
}

pub async fn post_sync_commit(
    State(state): State<Arc<AppState>>,
    Path(sync_id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let info = match state.sync.lock().unwrap().commit(&sync_id, &ctx.session_id) {
        Ok(i) => i,
        Err(e) => return sync_err_resp(e),
    };
    let scan_res = state.rpc_handle().trigger_library_scan().await.ok();
    let active_uploads = state.uploads.lock().unwrap().active_count();
    if active_uploads == 0 {
        renew_lease(&state, 0);
    }
    (
        StatusCode::OK,
        axum::Json(json!({
            "sync_id": info.sync_id,
            "mutated_files": info.mutated_files,
            "scan_triggered": scan_res.is_some(),
            "job_id": "library-scan",
            "scan": scan_res,
        })),
    )
        .into_response()
}

pub async fn delete_sync_cancel(
    State(state): State<Arc<AppState>>,
    Path(sync_id): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Write, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    let info = match state.sync.lock().unwrap().cancel(&sync_id, &ctx.session_id) {
        Ok(i) => i,
        Err(e) => return sync_err_resp(e),
    };
    if info.mutated_files > 0 {
        let _ = state.rpc_handle().trigger_library_scan().await;
    }
    let active_uploads = state.uploads.lock().unwrap().active_count();
    if active_uploads == 0 {
        renew_lease(&state, 0);
    }
    (
        StatusCode::OK,
        axum::Json(json!({
            "ok": true,
            "sync_id": info.sync_id,
            "mutated_files": info.mutated_files,
        })),
    )
        .into_response()
}

/* ---- Library & Jobs (via musicosd core.sock RPC) --------------------- */

pub(crate) async fn fetch_library_rows_for_mcp(
    state: &AppState,
) -> Result<(Vec<Value>, Value), String> {
    let rpc = state.rpc_handle();
    let mut rows = Vec::new();
    let mut offset = 0usize;
    let mut summary = Value::Null;
    loop {
        let res = rpc
            .call(
                "library.list",
                json!({ "offset": offset, "limit": 256 }),
                false,
            )
            .await
            .map_err(|_| "musicosd control plane is unavailable".to_string())?;
        let total = res.get("total").and_then(Value::as_u64).unwrap_or(0) as usize;
        if summary.is_null() {
            summary = json!({
                "total": total,
                "visible": res.get("visible").and_then(Value::as_u64).unwrap_or(0),
                "scanning": res.get("scanning").and_then(Value::as_i64).unwrap_or(0) != 0,
                "scan_done": res.get("scan_done").and_then(Value::as_i64).unwrap_or(0),
                "scan_total": res.get("scan_total").and_then(Value::as_i64).unwrap_or(0),
            });
        }
        let batch = res
            .get("rows")
            .and_then(Value::as_array)
            .cloned()
            .unwrap_or_default();
        let got = batch.len();
        rows.extend(batch);
        offset += got;
        if got == 0 || offset >= total {
            break;
        }
    }
    Ok((rows, summary))
}

async fn fetch_all_library_rows(state: &AppState) -> Result<(Vec<Value>, Value), Response> {
    fetch_library_rows_for_mcp(state).await.map_err(|msg| {
        json_err(StatusCode::SERVICE_UNAVAILABLE, "player_offline", &msg)
    })
}

#[derive(Deserialize)]
pub struct LibraryQuery {
    pub query: Option<String>,
    pub album: Option<String>,
    pub artist: Option<String>,
    pub offset: Option<usize>,
    pub limit: Option<usize>,
}

pub async fn get_library_tracks(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    Query(q): Query<LibraryQuery>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let (rows, _) = match fetch_all_library_rows(&state).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    let q_low = q.query.as_deref().map(|s| s.to_lowercase());
    let alb_low = q.album.as_deref().map(|s| s.to_lowercase());
    let art_low = q.artist.as_deref().map(|s| s.to_lowercase());

    let filtered: Vec<Value> = rows
        .into_iter()
        .filter(|row| {
            let title = row.get("title").and_then(Value::as_str).unwrap_or("");
            let artist = row.get("artist").and_then(Value::as_str).unwrap_or("");
            let album = row.get("album").and_then(Value::as_str).unwrap_or("");
            let path = row.get("path").and_then(Value::as_str).unwrap_or("");
            if let Some(ref ql) = q_low
                && !ql.is_empty()
                && !title.to_lowercase().contains(ql)
                && !artist.to_lowercase().contains(ql)
                && !album.to_lowercase().contains(ql)
                && !path.to_lowercase().contains(ql)
            {
                return false;
            }
            if let Some(ref al) = alb_low
                && !al.is_empty()
                && album.to_lowercase() != *al
            {
                return false;
            }
            if let Some(ref ar) = art_low
                && !ar.is_empty()
                && artist.to_lowercase() != *ar
            {
                return false;
            }
            true
        })
        .collect();

    let total = filtered.len();
    let offset = q.offset.unwrap_or(0);
    let limit = q.limit.unwrap_or(100).clamp(1, 500);
    let page: Vec<Value> = filtered.into_iter().skip(offset).take(limit).collect();
    (
        StatusCode::OK,
        axum::Json(json!({
            "tracks": page,
            "total": total,
            "offset": offset,
            "limit": limit,
        })),
    )
        .into_response()
}

#[derive(Serialize)]
struct AlbumRow {
    album: String,
    album_artist: String,
    track_count: usize,
    total_duration_s: u64,
}

pub async fn get_library_albums(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    Query(q): Query<LibraryQuery>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let (rows, _) = match fetch_all_library_rows(&state).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    let mut map: BTreeMap<String, AlbumRow> = BTreeMap::new();
    for row in rows {
        let album = row
            .get("album")
            .and_then(Value::as_str)
            .unwrap_or("Unknown Album")
            .to_string();
        let aa = row
            .get("album_artist")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .or_else(|| row.get("artist").and_then(Value::as_str))
            .unwrap_or("Unknown Artist")
            .to_string();
        let dur = row.get("duration").and_then(Value::as_u64).unwrap_or(0);
        let key = album.to_lowercase();
        let entry = map.entry(key).or_insert_with(|| AlbumRow {
            album,
            album_artist: aa,
            track_count: 0,
            total_duration_s: 0,
        });
        entry.track_count += 1;
        entry.total_duration_s += dur;
    }
    let q_low = q.query.as_deref().map(|s| s.to_lowercase());
    let all: Vec<AlbumRow> = map
        .into_values()
        .filter(|a| {
            q_low
                .as_ref()
                .map(|ql| {
                    ql.is_empty()
                        || a.album.to_lowercase().contains(ql)
                        || a.album_artist.to_lowercase().contains(ql)
                })
                .unwrap_or(true)
        })
        .collect();
    let total = all.len();
    let offset = q.offset.unwrap_or(0);
    let limit = q.limit.unwrap_or(100).clamp(1, 500);
    let page: Vec<AlbumRow> = all.into_iter().skip(offset).take(limit).collect();
    (
        StatusCode::OK,
        axum::Json(json!({
            "albums": page,
            "total": total,
            "offset": offset,
            "limit": limit,
        })),
    )
        .into_response()
}

#[derive(Serialize)]
struct ArtistRow {
    artist: String,
    track_count: usize,
    album_count: usize,
}

pub async fn get_library_artists(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    Query(q): Query<LibraryQuery>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let (rows, _) = match fetch_all_library_rows(&state).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    let mut map: BTreeMap<String, (String, usize, std::collections::HashSet<String>)> =
        BTreeMap::new();
    for row in rows {
        let artist = row
            .get("artist")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .unwrap_or("Unknown Artist")
            .to_string();
        let album = row
            .get("album")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_lowercase();
        let key = artist.to_lowercase();
        let e = map
            .entry(key)
            .or_insert_with(|| (artist, 0, std::collections::HashSet::new()));
        e.1 += 1;
        if !album.is_empty() {
            e.2.insert(album);
        }
    }
    let q_low = q.query.as_deref().map(|s| s.to_lowercase());
    let all: Vec<ArtistRow> = map
        .into_values()
        .map(|(artist, track_count, albums)| ArtistRow {
            artist,
            track_count,
            album_count: albums.len(),
        })
        .filter(|a| {
            q_low
                .as_ref()
                .map(|ql| ql.is_empty() || a.artist.to_lowercase().contains(ql))
                .unwrap_or(true)
        })
        .collect();
    let total = all.len();
    let offset = q.offset.unwrap_or(0);
    let limit = q.limit.unwrap_or(100).clamp(1, 500);
    let page: Vec<ArtistRow> = all.into_iter().skip(offset).take(limit).collect();
    (
        StatusCode::OK,
        axum::Json(json!({
            "artists": page,
            "total": total,
            "offset": offset,
            "limit": limit,
        })),
    )
        .into_response()
}

pub async fn get_library_stats(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let (rows, summary) = match fetch_all_library_rows(&state).await {
        Ok(x) => x,
        Err(r) => return r,
    };
    let total_duration_s: u64 = rows
        .iter()
        .map(|r| r.get("duration").and_then(Value::as_u64).unwrap_or(0))
        .sum();
    let sd = state.media.root_status(RootKind::Sd);
    let internal = state.media.root_status(RootKind::Internal);
    (
        StatusCode::OK,
        axum::Json(json!({
            "summary": summary,
            "total_duration_s": total_duration_s,
            "storage": { "sd": sd, "internal": internal },
        })),
    )
        .into_response()
}

pub async fn post_library_scan(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Write, true) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match state.rpc_handle().trigger_library_scan().await {
        Ok(res) => (
            StatusCode::ACCEPTED,
            axum::Json(json!({
                "job_id": "library-scan",
                "status": if res.get("scanning").and_then(Value::as_i64).unwrap_or(0) != 0 {
                    "running"
                } else {
                    "started"
                },
                "result": res,
            })),
        )
            .into_response(),
        Err(_) => json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "player_offline",
            "musicosd control plane is unavailable",
        ),
    }
}

pub async fn get_job_status(
    State(state): State<Arc<AppState>>,
    Path(id): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if id != "library-scan" {
        return json_err(StatusCode::NOT_FOUND, "not_found", "unknown job id");
    }
    match state
        .rpc_handle()
        .call("library.scan_status", json!({}), false)
        .await
    {
        Ok(res) => {
            let scanning = res.get("scanning").and_then(Value::as_i64).unwrap_or(0) != 0;
            (
                StatusCode::OK,
                axum::Json(json!({
                    "job_id": "library-scan",
                    "status": if scanning { "running" } else { "idle" },
                    "done": res.get("scan_done").and_then(Value::as_i64).unwrap_or(0),
                    "total": res.get("scan_total").and_then(Value::as_i64).unwrap_or(0),
                    "tracks": res.get("tracks").and_then(Value::as_i64).unwrap_or(0),
                    "visible": res.get("visible").and_then(Value::as_i64).unwrap_or(0),
                })),
            )
                .into_response()
        }
        Err(_) => json_err(
            StatusCode::SERVICE_UNAVAILABLE,
            "player_offline",
            "musicosd control plane is unavailable",
        ),
    }
}

/* ---- Playlists ------------------------------------------------------- */

pub async fn get_playlists(State(state): State<Arc<AppState>>, headers: HeaderMap) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let items = playlists::list_playlists(&state.media);
    (StatusCode::OK, axum::Json(json!({ "playlists": items }))).into_response()
}

pub async fn get_playlist_detail(
    State(state): State<Arc<AppState>>,
    Path(name): Path<String>,
    headers: HeaderMap,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match playlists::get_playlist(&state.media, &name) {
        Ok(detail) => (StatusCode::OK, axum::Json(detail)).into_response(),
        Err(e) => media_err_resp(e),
    }
}

#[derive(Deserialize)]
pub struct PutPlaylistBody {
    pub tracks: Vec<String>,
    #[serde(default)]
    pub root: Option<String>,
}

pub async fn put_playlist(
    State(state): State<Arc<AppState>>,
    Path(name): Path<String>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<PutPlaylistBody>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Write, true) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    let pref = req.root.as_deref().and_then(RootKind::parse);
    match playlists::put_playlist(&state.media, &name, &req.tracks, pref) {
        Ok((detail, fs_path)) => {
            let _ = state.rpc_handle().playlist_refresh(&fs_path).await;
            (StatusCode::OK, axum::Json(detail)).into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

#[derive(Deserialize)]
pub struct AddPlaylistTracksBody {
    pub tracks: Vec<String>,
    #[serde(default)]
    pub position: Option<usize>,
}

pub async fn post_playlist_tracks(
    State(state): State<Arc<AppState>>,
    Path(name): Path<String>,
    headers: HeaderMap,
    axum::Json(req): axum::Json<AddPlaylistTracksBody>,
) -> Response {
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Write, true) {
        return r;
    }
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match playlists::add_playlist_tracks(&state.media, &name, &req.tracks, req.position) {
        Ok((detail, fs_path)) => {
            let _ = state.rpc_handle().playlist_refresh(&fs_path).await;
            (StatusCode::OK, axum::Json(detail)).into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

pub async fn delete_playlist(
    State(state): State<Arc<AppState>>,
    Path(name): Path<String>,
    headers: HeaderMap,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Delete, true) {
        Ok(c) => c,
        Err(r) => return r,
    };
    if let Err(r) = check_not_quiescing(&state) {
        return r;
    }
    match playlists::delete_playlist(&state.media, &name) {
        Ok(trash_id) => {
            record_file_mutation(&state, None, &ctx);
            (
                StatusCode::OK,
                axum::Json(json!({ "ok": true, "trash_id": trash_id })),
            )
                .into_response()
        }
        Err(e) => media_err_resp(e),
    }
}

/* ---- Helpers --------------------------------------------------------- */

fn parse_http_range(raw: &str, total: u64) -> Option<(u64, u64)> {
    if total == 0 {
        return None;
    }
    let rest = raw.trim().strip_prefix("bytes=")?;
    if rest.contains(',') {
        return None;
    }
    let (s, e) = rest.split_once('-')?;
    if s.is_empty() {
        let suffix: u64 = e.trim().parse().ok()?;
        if suffix == 0 {
            return None;
        }
        let start = total.saturating_sub(suffix);
        return Some((start, total - 1));
    }
    let start: u64 = s.trim().parse().ok()?;
    if start >= total {
        return None;
    }
    let end = if e.trim().is_empty() {
        total - 1
    } else {
        e.trim().parse::<u64>().ok()?.min(total - 1)
    };
    if end < start {
        return None;
    }
    Some((start, end))
}

fn sanitize_disp_filename(name: &str) -> String {
    let mut out = String::with_capacity(name.len());
    for ch in name.chars() {
        if ch.is_ascii_alphanumeric() || matches!(ch, '.' | '-' | '_' | ' ') {
            out.push(ch);
        } else {
            out.push('_');
        }
    }
    if out.is_empty() {
        "download.bin".to_string()
    } else {
        out
    }
}

struct MpscBody {
    rx: tokio::sync::mpsc::Receiver<Result<axum::body::Bytes, std::io::Error>>,
}

impl axum::body::HttpBody for MpscBody {
    type Data = axum::body::Bytes;
    type Error = std::io::Error;

    fn poll_frame(
        mut self: std::pin::Pin<&mut Self>,
        cx: &mut std::task::Context<'_>,
    ) -> std::task::Poll<Option<Result<http_body::Frame<Self::Data>, Self::Error>>> {
        match self.rx.poll_recv(cx) {
            std::task::Poll::Ready(Some(Ok(bytes))) => {
                std::task::Poll::Ready(Some(Ok(http_body::Frame::data(bytes))))
            }
            std::task::Poll::Ready(Some(Err(e))) => std::task::Poll::Ready(Some(Err(e))),
            std::task::Poll::Ready(None) => std::task::Poll::Ready(None),
            std::task::Poll::Pending => std::task::Poll::Pending,
        }
    }
}
