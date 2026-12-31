//! Stateless MCP Streamable HTTP endpoint (`POST /mcp`, ADR-0103 D4/D6).
//!
//! Shares the exact same `AppState` business layer (`MediaService`, `playlists`,
//! `sync`, `rpc_handle`, and `Scope` checks) as the REST API. Exposes high-level
//! library, sync-plan, file-listing, playlist, and Trash tools — never base64
//! bulk audio uploads.

use std::sync::Arc;
use std::sync::atomic::Ordering;

use axum::extract::State;
use axum::http::header::{self, HeaderMap, HeaderValue};
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};
use serde::Deserialize;
use serde_json::{Value, json};

use crate::api_p2;
use crate::auth::{AuthContext, Scope};
use crate::http::{AppState, authenticate_scoped};
use crate::media::{MAX_SINGLE_PUT_BYTES, RootKind, SPACE_RESERVE_BYTES};
use crate::playlists;
use crate::sync::{SYNC_LEASE_TTL_S, SyncError, SyncPlanRequest, compute_sync_plan};
use crate::uploads::{MAX_CONCURRENT_UPLOADS, RECOMMENDED_CHUNK_BYTES};

const SUPPORTED_VERSIONS: &[&str] = &["2025-03-26", "2024-11-05"];
const SERVER_INSTRUCTIONS: &str = "This Walkman runs musicOS (musicos-webd). Audio files are NOT uploaded as base64 over MCP. To upload songs or albums to /sd or /internal, call `begin_upload_session` (requires write scope) to get the device HTTP `base_url`, a short-lived upload-only Bearer token (`wmu_...`), and exact REST/curl instructions (single PUT <= 32 MiB or chunked /api/v1/uploads for larger files), transfer files via HTTP, then call `commit_upload_session` to revoke the temporary token and trigger a library scan.";

#[derive(Deserialize)]
struct JsonRpcReq {
    jsonrpc: String,
    #[serde(default)]
    id: Option<Value>,
    method: String,
    #[serde(default)]
    params: Value,
}

fn rpc_ok(id: Value, result: Value) -> Response {
    (
        StatusCode::OK,
        axum::Json(json!({
            "jsonrpc": "2.0",
            "id": id,
            "result": result,
        })),
    )
        .into_response()
}

fn rpc_err(id: Value, code: i32, message: &str, data: Option<Value>) -> Response {
    let mut err = json!({
        "code": code,
        "message": message,
    });
    if let Some(d) = data {
        err["data"] = d;
    }
    (
        StatusCode::OK,
        axum::Json(json!({
            "jsonrpc": "2.0",
            "id": id,
            "error": err,
        })),
    )
        .into_response()
}

fn tool_ok(payload: Value) -> Value {
    let text = serde_json::to_string_pretty(&payload).unwrap_or_else(|_| payload.to_string());
    json!({
        "content": [{ "type": "text", "text": text }],
        "structuredContent": payload,
        "isError": false,
    })
}

fn tool_err(code: &str, message: &str) -> Value {
    let payload = json!({ "error": { "code": code, "message": message } });
    let text = serde_json::to_string_pretty(&payload).unwrap_or_else(|_| message.to_string());
    json!({
        "content": [{ "type": "text", "text": text }],
        "structuredContent": payload,
        "isError": true,
    })
}

pub async fn method_not_allowed_mcp(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
) -> Response {
    // ADR-0103 D3: unauthenticated requests to /mcp MUST still return 401.
    if let Err(r) = authenticate_scoped(&state, &headers, Scope::Read, false) {
        return r;
    }
    let mut resp = (
        StatusCode::METHOD_NOT_ALLOWED,
        axum::Json(json!({
            "error": {
                "code": "method_not_allowed",
                "message": "stateless MCP endpoint accepts POST only",
            }
        })),
    )
        .into_response();
    resp.headers_mut()
        .insert(header::ALLOW, HeaderValue::from_static("POST"));
    resp
}

pub async fn post_mcp(
    State(state): State<Arc<AppState>>,
    headers: HeaderMap,
    body: axum::body::Bytes,
) -> Response {
    let ctx = match authenticate_scoped(&state, &headers, Scope::Read, true) {
        Ok(c) => c,
        Err(r) => return r,
    };

    let req: JsonRpcReq = match serde_json::from_slice(&body) {
        Ok(r) => r,
        Err(e) => return rpc_err(Value::Null, -32700, &format!("parse error: {e}"), None),
    };

    if req.jsonrpc != "2.0" {
        return rpc_err(
            req.id.unwrap_or(Value::Null),
            -32600,
            "invalid jsonrpc version (expected 2.0)",
            None,
        );
    }

    // Notifications (no id) return 202 Accepted per MCP Streamable HTTP spec.
    let Some(id) = req.id else {
        return StatusCode::ACCEPTED.into_response();
    };

    match req.method.as_str() {
        "initialize" => {
            let requested = req
                .params
                .get("protocolVersion")
                .and_then(Value::as_str)
                .unwrap_or(SUPPORTED_VERSIONS[0]);
            let negotiated = if SUPPORTED_VERSIONS.contains(&requested) {
                requested
            } else {
                SUPPORTED_VERSIONS[0]
            };
            rpc_ok(
                id,
                json!({
                    "protocolVersion": negotiated,
                    "capabilities": {
                        "tools": { "listChanged": false },
                    },
                    "serverInfo": {
                        "name": "musicos-webd",
                        "version": env!("CARGO_PKG_VERSION"),
                    },
                    "instructions": SERVER_INSTRUCTIONS,
                }),
            )
        }
        "ping" => rpc_ok(id, json!({})),
        "tools/list" => rpc_ok(id, json!({ "tools": tool_definitions() })),
        "tools/call" => {
            let Some(name) = req.params.get("name").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing tool name", None);
            };
            let args = req
                .params
                .get("arguments")
                .cloned()
                .unwrap_or_else(|| json!({}));
            handle_tool_call(&state, &ctx, &headers, id, name, args).await
        }
        other => rpc_err(id, -32601, &format!("unknown method '{other}'"), None),
    }
}

fn require_tool_scope(ctx: &AuthContext, need: Scope) -> Result<(), (i32, &'static str, &'static str)> {
    if ctx.has_scope(need) {
        return Ok(());
    }
    Err((
        -32003,
        "insufficient_scope",
        match need {
            Scope::Read => "requires read scope",
            Scope::Control => "requires control scope",
            Scope::Write => "requires write scope",
            Scope::Delete => "requires delete scope",
            Scope::Manage => "requires manage scope",
        },
    ))
}

fn resolve_base_url(state: &AppState, headers: &HeaderMap) -> String {
    if let Some(host) = headers.get(header::HOST).and_then(|v| v.to_str().ok()) {
        let h = host.trim();
        if !h.is_empty() {
            return format!("http://{h}");
        }
    }
    if let Some(ref ip) = state.lan_ip {
        return format!("http://{ip}:8080");
    }
    format!("http://{}.local:8080", state.hostname)
}

fn sync_tool_err(err: SyncError) -> Value {
    match err {
        SyncError::Busy(m) => tool_err("conflict", &m),
        SyncError::NotFound => tool_err("not_found", "upload session not found"),
        SyncError::Forbidden => tool_err("denied", "upload session belongs to another credential"),
        SyncError::Media(e) => tool_err("media_error", &format!("{e:?}")),
    }
}

async fn handle_tool_call(
    state: &AppState,
    ctx: &AuthContext,
    headers: &HeaderMap,
    id: Value,
    name: &str,
    args: Value,
) -> Response {
    let quiescing = state.storage_quiescing.load(Ordering::SeqCst);

    match name {
        "get_status" => {
            let sd = state.media.root_status(RootKind::Sd);
            let internal = state.media.root_status(RootKind::Internal);
            let active_sync = state.sync.lock().unwrap().active_info();
            let active_uploads = state.uploads.lock().unwrap().active_count();
            rpc_ok(
                id,
                tool_ok(json!({
                    "model": state.model,
                    "serial": state.serial,
                    "hostname": format!("{}.local", state.hostname),
                    "mode": state.mode.as_str(),
                    "high_security": state.high_security.load(Ordering::Relaxed),
                    "quiescing": quiescing,
                    "storage": { "sd": sd, "internal": internal },
                    "active_sync": active_sync,
                    "active_uploads": active_uploads,
                })),
            )
        }
        "list_files" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let path = args.get("path").and_then(Value::as_str);
            let offset = args.get("offset").and_then(Value::as_u64).unwrap_or(0) as usize;
            let limit = args
                .get("limit")
                .and_then(Value::as_u64)
                .unwrap_or(200)
                .clamp(1, 500) as usize;
            match state.media.list_dir(path, offset, limit) {
                Ok((p, entries, total)) => rpc_ok(
                    id,
                    tool_ok(json!({
                        "path": p,
                        "entries": entries,
                        "total": total,
                        "offset": offset,
                        "limit": limit,
                    })),
                ),
                Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
            }
        }
        "search_library" => {
            let (rows, _) = match api_p2::fetch_library_rows_for_mcp(state).await {
                Ok(x) => x,
                Err(msg) => return rpc_ok(id, tool_err("player_offline", &msg)),
            };
            let q = args
                .get("query")
                .and_then(Value::as_str)
                .map(|s| s.to_lowercase());
            let alb = args
                .get("album")
                .and_then(Value::as_str)
                .map(|s| s.to_lowercase());
            let art = args
                .get("artist")
                .and_then(Value::as_str)
                .map(|s| s.to_lowercase());
            let offset = args.get("offset").and_then(Value::as_u64).unwrap_or(0) as usize;
            let limit = args
                .get("limit")
                .and_then(Value::as_u64)
                .unwrap_or(50)
                .clamp(1, 200) as usize;

            let filtered: Vec<Value> = rows
                .into_iter()
                .filter(|row| {
                    let title = row.get("title").and_then(Value::as_str).unwrap_or("");
                    let artist = row.get("artist").and_then(Value::as_str).unwrap_or("");
                    let album = row.get("album").and_then(Value::as_str).unwrap_or("");
                    let path = row.get("path").and_then(Value::as_str).unwrap_or("");
                    if let Some(ref ql) = q
                        && !ql.is_empty()
                        && !title.to_lowercase().contains(ql)
                        && !artist.to_lowercase().contains(ql)
                        && !album.to_lowercase().contains(ql)
                        && !path.to_lowercase().contains(ql)
                    {
                        return false;
                    }
                    if let Some(ref al) = alb
                        && !al.is_empty()
                        && album.to_lowercase() != *al
                    {
                        return false;
                    }
                    if let Some(ref ar) = art
                        && !ar.is_empty()
                        && artist.to_lowercase() != *ar
                    {
                        return false;
                    }
                    true
                })
                .collect();
            let total = filtered.len();
            let page: Vec<Value> = filtered.into_iter().skip(offset).take(limit).collect();
            rpc_ok(
                id,
                tool_ok(json!({
                    "tracks": page,
                    "total": total,
                    "offset": offset,
                    "limit": limit,
                })),
            )
        }
        "get_library_stats" => {
            let (rows, summary) = match api_p2::fetch_library_rows_for_mcp(state).await {
                Ok(x) => x,
                Err(msg) => return rpc_ok(id, tool_err("player_offline", &msg)),
            };
            let total_duration_s: u64 = rows
                .iter()
                .map(|r| r.get("duration").and_then(Value::as_u64).unwrap_or(0))
                .sum();
            let sd = state.media.root_status(RootKind::Sd);
            let internal = state.media.root_status(RootKind::Internal);
            rpc_ok(
                id,
                tool_ok(json!({
                    "summary": summary,
                    "total_duration_s": total_duration_s,
                    "storage": { "sd": sd, "internal": internal },
                })),
            )
        }
        "plan_sync" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let req: SyncPlanRequest = match serde_json::from_value(args) {
                Ok(r) => r,
                Err(e) => return rpc_err(id, -32602, &format!("invalid plan_sync args: {e}"), None),
            };
            match compute_sync_plan(&state.media, &req) {
                Ok(plan) => rpc_ok(id, tool_ok(serde_json::to_value(plan).unwrap_or(Value::Null))),
                Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
            }
        }
        "begin_upload_session" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let root = match args.get("root").and_then(Value::as_str) {
                Some(s) => match RootKind::parse(s) {
                    Some(k) => k,
                    None => {
                        return rpc_err(id, -32602, "root must be 'sd' or 'internal'", None);
                    }
                },
                None => RootKind::Sd,
            };
            let label = args
                .get("label")
                .and_then(Value::as_str)
                .or(Some("mcp-upload"));
            if let Err(e) = state.media.ensure_writable_and_space(root, 0) {
                return rpc_ok(id, tool_err("media_error", &format!("{e:?}")));
            }
            let res = state.sync.lock().unwrap().begin_with_upload_token(
                &ctx.session_id,
                root,
                label,
            );
            match res {
                Ok((info, upload_token, max_ttl_s)) => {
                    api_p2::renew_lease(state, SYNC_LEASE_TTL_S);
                    let base_url = resolve_base_url(state, headers);
                    let root_status = state.media.root_status(root);
                    let root_name = root.name();
                    let sync_id = info.sync_id.clone();
                    rpc_ok(
                        id,
                        tool_ok(json!({
                            "sync_id": sync_id,
                            "root": root_name,
                            "virtual_root": root.prefix(),
                            "base_url": base_url,
                            "upload_token": upload_token,
                            "auth_header": format!("Authorization: Bearer {upload_token}"),
                            "idle_timeout_s": info.idle_timeout_s,
                            "max_ttl_s": max_ttl_s,
                            "limits": {
                                "single_put_max_bytes": MAX_SINGLE_PUT_BYTES,
                                "recommended_chunk_bytes": RECOMMENDED_CHUNK_BYTES,
                                "max_concurrent_uploads": MAX_CONCURRENT_UPLOADS,
                                "available_bytes": root_status.available_bytes,
                                "space_reserve_bytes": SPACE_RESERVE_BYTES,
                            },
                            "endpoints": {
                                "small_file_put": {
                                    "method": "PUT",
                                    "url_template": format!("{base_url}/api/v1/files/{root_name}/<relative_path>?sync_id={sync_id}"),
                                    "max_bytes": MAX_SINGLE_PUT_BYTES,
                                    "optional_query": "overwrite=1",
                                    "optional_headers": ["X-Content-SHA256: <64-hex>"],
                                    "notes": "Parent directories are created automatically. URL-encode path segments containing spaces or special characters. Files > 32 MiB must use chunked_upload.",
                                },
                                "chunked_upload": {
                                    "create": format!("POST {base_url}/api/v1/uploads"),
                                    "status": format!("GET {base_url}/api/v1/uploads/{{upload_id}}"),
                                    "append": format!("PATCH {base_url}/api/v1/uploads/{{upload_id}}"),
                                    "complete": format!("POST {base_url}/api/v1/uploads/{{upload_id}}/complete"),
                                    "cancel": format!("DELETE {base_url}/api/v1/uploads/{{upload_id}}"),
                                    "create_body_example": {
                                        "path": format!("/{root_name}/Artist/Album/track.flac"),
                                        "size": 50000000,
                                        "sha256": "<optional-64-hex>",
                                        "overwrite": false,
                                        "sync_id": sync_id,
                                    },
                                    "append_headers": ["Authorization: Bearer <upload_token>", "Upload-Offset: <byte_offset>"],
                                },
                                "mkdir": format!("POST {base_url}/api/v1/files/mkdir"),
                            },
                            "examples": {
                                "curl_small_file": format!(
                                    "curl -fsS -X PUT -H 'Authorization: Bearer {upload_token}' --data-binary @/local/path/track.flac '{base_url}/api/v1/files/{root_name}/Artist/Album/track.flac?sync_id={sync_id}'"
                                ),
                            },
                            "next_step": "Transfer files over HTTP using upload_token (serial or at most 2 concurrent uploads), then call commit_upload_session with sync_id to revoke the token and trigger a library scan.",
                        })),
                    )
                }
                Err(e) => rpc_ok(id, sync_tool_err(e)),
            }
        }
        "commit_upload_session" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let Some(sync_id) = args.get("sync_id").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing sync_id", None);
            };
            let info = match state.sync.lock().unwrap().commit(sync_id, &ctx.session_id) {
                Ok(i) => i,
                Err(e) => return rpc_ok(id, sync_tool_err(e)),
            };
            let scan_res = state.rpc_handle().trigger_library_scan().await.ok();
            let active_uploads = state.uploads.lock().unwrap().active_count();
            if active_uploads == 0 {
                api_p2::renew_lease(state, 0);
            }
            rpc_ok(
                id,
                tool_ok(json!({
                    "sync_id": info.sync_id,
                    "mutated_files": info.mutated_files,
                    "scan_triggered": scan_res.is_some(),
                    "job_id": "library-scan",
                    "scan": scan_res,
                })),
            )
        }
        "cancel_upload_session" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            let Some(sync_id) = args.get("sync_id").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing sync_id", None);
            };
            let info = match state.sync.lock().unwrap().cancel(sync_id, &ctx.session_id) {
                Ok(i) => i,
                Err(e) => return rpc_ok(id, sync_tool_err(e)),
            };
            let scan_triggered = if info.mutated_files > 0 {
                state.rpc_handle().trigger_library_scan().await.is_ok()
            } else {
                false
            };
            let active_uploads = state.uploads.lock().unwrap().active_count();
            if active_uploads == 0 {
                api_p2::renew_lease(state, 0);
            }
            rpc_ok(
                id,
                tool_ok(json!({
                    "ok": true,
                    "sync_id": info.sync_id,
                    "mutated_files": info.mutated_files,
                    "scan_triggered": scan_triggered,
                })),
            )
        }
        "list_playlists" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let items = playlists::list_playlists(&state.media);
            rpc_ok(id, tool_ok(json!({ "playlists": items })))
        }
        "get_playlist" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let Some(pl_name) = args.get("name").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing playlist name", None);
            };
            match playlists::get_playlist(&state.media, pl_name) {
                Ok(d) => rpc_ok(id, tool_ok(serde_json::to_value(d).unwrap_or(Value::Null))),
                Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
            }
        }
        "manage_playlist" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let Some(action) = args.get("action").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing action (put|add_tracks|delete)", None);
            };
            let Some(pl_name) = args.get("name").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing playlist name", None);
            };
            match action {
                "put" => {
                    if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                        return rpc_err(id, c, m, Some(json!({ "code": k })));
                    }
                    let tracks: Vec<String> = args
                        .get("tracks")
                        .and_then(Value::as_array)
                        .map(|arr| {
                            arr.iter()
                                .filter_map(|v| v.as_str().map(String::from))
                                .collect()
                        })
                        .unwrap_or_default();
                    let root = args
                        .get("root")
                        .and_then(Value::as_str)
                        .and_then(RootKind::parse);
                    match playlists::put_playlist(&state.media, pl_name, &tracks, root) {
                        Ok((detail, fs_path)) => {
                            let _ = state.rpc_handle().playlist_refresh(&fs_path).await;
                            rpc_ok(id, tool_ok(serde_json::to_value(detail).unwrap_or(Value::Null)))
                        }
                        Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
                    }
                }
                "add_tracks" => {
                    if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                        return rpc_err(id, c, m, Some(json!({ "code": k })));
                    }
                    let tracks: Vec<String> = args
                        .get("tracks")
                        .and_then(Value::as_array)
                        .map(|arr| {
                            arr.iter()
                                .filter_map(|v| v.as_str().map(String::from))
                                .collect()
                        })
                        .unwrap_or_default();
                    let pos = args.get("position").and_then(Value::as_u64).map(|n| n as usize);
                    match playlists::add_playlist_tracks(&state.media, pl_name, &tracks, pos) {
                        Ok((detail, fs_path)) => {
                            let _ = state.rpc_handle().playlist_refresh(&fs_path).await;
                            rpc_ok(id, tool_ok(serde_json::to_value(detail).unwrap_or(Value::Null)))
                        }
                        Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
                    }
                }
                "delete" => {
                    if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Delete) {
                        return rpc_err(id, c, m, Some(json!({ "code": k })));
                    }
                    match playlists::delete_playlist(&state.media, pl_name) {
                        Ok(trash_id) => {
                            state.sync.lock().unwrap().record_mutation(None, &ctx.session_id);
                            rpc_ok(id, tool_ok(json!({ "ok": true, "trash_id": trash_id })))
                        }
                        Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
                    }
                }
                other => rpc_err(id, -32602, &format!("invalid action '{other}'"), None),
            }
        }
        "delete_to_trash" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Delete) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let Some(path) = args.get("path").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing path", None);
            };
            match state.media.delete_to_trash(path) {
                Ok(entry) => {
                    state.sync.lock().unwrap().record_mutation(None, &ctx.session_id);
                    rpc_ok(id, tool_ok(json!({ "trashed": entry })))
                }
                Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
            }
        }
        "list_trash" => {
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let items = state.media.list_trash();
            rpc_ok(id, tool_ok(json!({ "items": items })))
        }
        "restore_trash" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            let Some(trash_id) = args.get("id").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing trash id", None);
            };
            let overwrite = args
                .get("overwrite")
                .and_then(Value::as_bool)
                .unwrap_or(false);
            match state.media.restore_trash(trash_id, overwrite) {
                Ok(entry) => {
                    state.sync.lock().unwrap().record_mutation(None, &ctx.session_id);
                    rpc_ok(id, tool_ok(json!({ "restored": entry })))
                }
                Err(e) => rpc_ok(id, tool_err("media_error", &format!("{e:?}"))),
            }
        }
        "trigger_scan" => {
            if let Err((c, k, m)) = require_tool_scope(ctx, Scope::Write) {
                return rpc_err(id, c, m, Some(json!({ "code": k })));
            }
            if quiescing {
                return rpc_ok(id, tool_err("storage_busy", "storage is quiescing"));
            }
            match state.rpc_handle().trigger_library_scan().await {
                Ok(res) => rpc_ok(id, tool_ok(json!({ "job_id": "library-scan", "result": res }))),
                Err(_) => rpc_ok(
                    id,
                    tool_err("player_offline", "musicosd control plane is unavailable"),
                ),
            }
        }
        "get_eq" => match state.rpc_handle().call("eq.get", json!({}), false).await {
            Ok(res) => rpc_ok(id, tool_ok(res)),
            Err(_) => rpc_ok(
                id,
                tool_err("player_offline", "musicosd control plane is unavailable"),
            ),
        },
        "list_eq_profiles" => match state
            .rpc_handle()
            .call("eq.profile_list", json!({}), false)
            .await
        {
            Ok(res) => rpc_ok(id, tool_ok(res)),
            Err(_) => rpc_ok(
                id,
                tool_err("player_offline", "musicosd control plane is unavailable"),
            ),
        },
        "manage_eq_profile" => {
            if !ctx.has_scope(Scope::Write) && !ctx.has_scope(Scope::Control) {
                return rpc_err(
                    id,
                    -32003,
                    "requires write or control scope",
                    Some(json!({ "code": "insufficient_scope" })),
                );
            }
            let Some(action) = args.get("action").and_then(Value::as_str) else {
                return rpc_err(
                    id,
                    -32602,
                    "missing action (load|save_as|update|rename|delete)",
                    None,
                );
            };
            let call_res = match action {
                "load" => {
                    let Some(pid) = args.get("id").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile id", None);
                    };
                    let apply = args.get("apply").and_then(Value::as_bool).unwrap_or(true);
                    state
                        .rpc_handle()
                        .call("eq.profile_load", json!({ "id": pid, "apply": apply }), true)
                        .await
                }
                "save_as" => {
                    let Some(name) = args.get("name").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile name", None);
                    };
                    state
                        .rpc_handle()
                        .call("eq.profile_save", json!({ "name": name }), true)
                        .await
                }
                "update" => {
                    let Some(pid) = args.get("id").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile id", None);
                    };
                    state
                        .rpc_handle()
                        .call("eq.profile_save", json!({ "id": pid }), true)
                        .await
                }
                "rename" => {
                    let Some(pid) = args.get("id").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile id", None);
                    };
                    let Some(name) = args.get("name").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile name", None);
                    };
                    state
                        .rpc_handle()
                        .call("eq.profile_rename", json!({ "id": pid, "name": name }), true)
                        .await
                }
                "delete" => {
                    let Some(pid) = args.get("id").and_then(Value::as_str) else {
                        return rpc_err(id, -32602, "missing profile id", None);
                    };
                    state
                        .rpc_handle()
                        .call("eq.profile_delete", json!({ "id": pid }), true)
                        .await
                }
                other => return rpc_err(id, -32602, &format!("invalid action '{other}'"), None),
            };
            match call_res {
                Ok(v) => rpc_ok(id, tool_ok(v)),
                Err(e) => rpc_ok(id, tool_err("rpc_error", &format!("{e:?}"))),
            }
        }
        "set_eq" => {
            if !ctx.has_scope(Scope::Write) && !ctx.has_scope(Scope::Control) {
                return rpc_err(
                    id,
                    -32003,
                    "requires write or control scope",
                    Some(json!({ "code": "insufficient_scope" })),
                );
            }
            let mut params = args.clone();
            let auto_apply = params
                .as_object_mut()
                .and_then(|o| o.remove("apply"))
                .and_then(|v| v.as_bool())
                .unwrap_or(false);
            if let Err(e) = state.rpc_handle().call("eq.set_curve", params, true).await {
                return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
            }
            let apply_res = if auto_apply {
                match state.rpc_handle().call("eq.apply", json!({}), true).await {
                    Ok(v) => Some(v),
                    Err(e) => return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}"))),
                }
            } else {
                None
            };
            match state.rpc_handle().call("eq.get", json!({}), false).await {
                Ok(eq) => rpc_ok(id, tool_ok(json!({ "eq": eq, "apply": apply_res }))),
                Err(_) => rpc_ok(
                    id,
                    tool_err("player_offline", "musicosd control plane is unavailable"),
                ),
            }
        }
        "get_settings" => {
            let rpc = state.rpc_handle();
            let schema = match rpc.call("settings.schema", json!({}), false).await {
                Ok(v) => v,
                Err(_) => {
                    return rpc_ok(
                        id,
                        tool_err("player_offline", "musicosd control plane is unavailable"),
                    );
                }
            };
            let power = rpc.call("power.get", json!({}), false).await.ok();
            let display = rpc.call("display.get", json!({}), false).await.ok();
            rpc_ok(
                id,
                tool_ok(json!({
                    "settings": schema.get("settings").cloned().unwrap_or_else(|| json!([])),
                    "power": power,
                    "display": display,
                })),
            )
        }
        "set_setting" => {
            if !ctx.has_scope(Scope::Write) && !ctx.has_scope(Scope::Control) {
                return rpc_err(
                    id,
                    -32003,
                    "requires write or control scope",
                    Some(json!({ "code": "insufficient_scope" })),
                );
            }
            let Some(key) = args.get("key").and_then(Value::as_str) else {
                return rpc_err(id, -32602, "missing setting key", None);
            };
            let Some(value) = args.get("value").and_then(Value::as_i64) else {
                return rpc_err(id, -32602, "missing integer setting value", None);
            };
            match state
                .rpc_handle()
                .call("settings.set", json!({ "key": key, "value": value }), true)
                .await
            {
                Ok(v) => rpc_ok(id, tool_ok(v)),
                Err(e) => rpc_ok(id, tool_err("rpc_error", &format!("{e:?}"))),
            }
        }
        "get_dsp" => match state.rpc_handle().call("dsp.get", json!({}), false).await {
            Ok(v) => rpc_ok(id, tool_ok(v)),
            Err(_) => rpc_ok(
                id,
                tool_err("player_offline", "musicosd control plane is unavailable"),
            ),
        },
        "set_dsp" => {
            if !ctx.has_scope(Scope::Write) && !ctx.has_scope(Scope::Control) {
                return rpc_err(
                    id,
                    -32003,
                    "requires write or control scope",
                    Some(json!({ "code": "insufficient_scope" })),
                );
            }
            let Some(obj) = args.as_object() else {
                return rpc_err(id, -32602, "set_dsp arguments must be a JSON object", None);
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
                    return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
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
                    return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
                }
                dispatched = true;
            } else {
                if let Some(pid) = obj.get("provider_id").and_then(Value::as_str) {
                    if let Err(e) = rpc
                        .call("dsp.select", json!({ "provider_id": pid }), true)
                        .await
                    {
                        return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
                    }
                    dispatched = true;
                }
                if let Some(en) = obj.get("enabled").and_then(Value::as_bool) {
                    if let Err(e) = rpc
                        .call("dsp.set_enabled", json!({ "enabled": en }), true)
                        .await
                    {
                        return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
                    }
                    dispatched = true;
                }
                if let Some(routes) = obj.get("routes").and_then(Value::as_object) {
                    if let Err(e) = rpc
                        .call("dsp.set_routes", Value::Object(routes.clone()), true)
                        .await
                    {
                        return rpc_ok(id, tool_err("rpc_error", &format!("{e:?}")));
                    }
                    dispatched = true;
                }
            }
            if !dispatched {
                return rpc_err(
                    id,
                    -32602,
                    "expected enabled, provider_id, effect_id, routes, or reset",
                    None,
                );
            }
            match rpc.call("dsp.get", json!({}), false).await {
                Ok(v) => rpc_ok(id, tool_ok(v)),
                Err(_) => rpc_ok(
                    id,
                    tool_err("player_offline", "musicosd control plane is unavailable"),
                ),
            }
        }
        other => rpc_err(id, -32601, &format!("unknown tool '{other}'"), None),
    }
}

fn tool_definitions() -> Value {
    json!([
        {
            "name": "get_status",
            "description": "Get Walkman model, exposure mode, storage volumes, and active sync/upload state.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "list_files",
            "description": "List files and directories under whitelisted /sd or /internal media roots.",
            "inputSchema": {
                "type": "object",
                "properties": {
                    "path": { "type": "string", "description": "Virtual path such as /sd or /internal/Artist" },
                    "offset": { "type": "integer", "minimum": 0 },
                    "limit": { "type": "integer", "minimum": 1, "maximum": 500 }
                }
            }
        },
        {
            "name": "search_library",
            "description": "Search indexed tracks in musicosd by query, album, or artist.",
            "inputSchema": {
                "type": "object",
                "properties": {
                    "query": { "type": "string" },
                    "album": { "type": "string" },
                    "artist": { "type": "string" },
                    "offset": { "type": "integer", "minimum": 0 },
                    "limit": { "type": "integer", "minimum": 1, "maximum": 200 }
                }
            }
        },
        {
            "name": "get_library_stats",
            "description": "Get music library track counts, scan status, total duration, and storage usage.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "plan_sync",
            "description": "Compare a host file manifest against /sd or /internal without mutating files. Use begin_upload_session to get an HTTP upload URL and short-lived upload token for actual audio transfer, then commit_upload_session.",
            "inputSchema": {
                "type": "object",
                "required": ["files"],
                "properties": {
                    "root": { "type": "string", "enum": ["sd", "internal"], "default": "sd" },
                    "files": {
                        "type": "array",
                        "items": {
                            "type": "object",
                            "required": ["path", "size"],
                            "properties": {
                                "path": { "type": "string" },
                                "size": { "type": "integer", "minimum": 0 },
                                "sha256": { "type": "string" }
                            }
                        }
                    },
                    "include_extra": { "type": "boolean" },
                    "verify_sha256": { "type": "boolean" }
                }
            }
        },
        {
            "name": "begin_upload_session",
            "description": "Start a song/file upload session on /sd or /internal (requires write scope). Returns the device HTTP base_url, a short-lived upload-only Bearer token (wmu_...), storage limits, and exact curl/REST upload instructions (single PUT <= 32 MiB or chunked /api/v1/uploads for larger files). Call commit_upload_session when finished.",
            "inputSchema": {
                "type": "object",
                "properties": {
                    "root": { "type": "string", "enum": ["sd", "internal"], "default": "sd" },
                    "label": { "type": "string", "description": "Optional short label for this upload batch (max 48 chars)" }
                }
            }
        },
        {
            "name": "commit_upload_session",
            "description": "Finish an active upload session, revoke its temporary upload token, release the sleep-inhibit lease, and trigger an incremental library scan (requires write scope).",
            "inputSchema": {
                "type": "object",
                "required": ["sync_id"],
                "properties": {
                    "sync_id": { "type": "string" }
                }
            }
        },
        {
            "name": "cancel_upload_session",
            "description": "Cancel an active upload session, revoke its temporary upload token, and release the sleep-inhibit lease (requires write scope).",
            "inputSchema": {
                "type": "object",
                "required": ["sync_id"],
                "properties": {
                    "sync_id": { "type": "string" }
                }
            }
        },
        {
            "name": "list_playlists",
            "description": "List .m3u playlists across /sd and /internal.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "get_playlist",
            "description": "Read track entries in a named .m3u playlist.",
            "inputSchema": {
                "type": "object",
                "required": ["name"],
                "properties": { "name": { "type": "string" } }
            }
        },
        {
            "name": "manage_playlist",
            "description": "Create/replace (put), append tracks (add_tracks), or soft-delete (delete) a .m3u playlist.",
            "inputSchema": {
                "type": "object",
                "required": ["action", "name"],
                "properties": {
                    "action": { "type": "string", "enum": ["put", "add_tracks", "delete"] },
                    "name": { "type": "string" },
                    "tracks": { "type": "array", "items": { "type": "string" } },
                    "root": { "type": "string", "enum": ["sd", "internal"] },
                    "position": { "type": "integer", "minimum": 0 }
                }
            }
        },
        {
            "name": "delete_to_trash",
            "description": "Move a whitelisted file or directory under /sd or /internal into same-volume Trash (requires delete scope).",
            "inputSchema": {
                "type": "object",
                "required": ["path"],
                "properties": { "path": { "type": "string" } }
            }
        },
        {
            "name": "list_trash",
            "description": "List recoverable items currently in Trash.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "restore_trash",
            "description": "Restore a soft-deleted item from Trash back to its original path (requires write scope).",
            "inputSchema": {
                "type": "object",
                "required": ["id"],
                "properties": {
                    "id": { "type": "string" },
                    "overwrite": { "type": "boolean" }
                }
            }
        },
        {
            "name": "trigger_scan",
            "description": "Trigger an incremental music library scan in musicosd (requires write scope).",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "get_eq",
            "description": "Get the Walkman 5-band hardware PEQ curve, active profile, preamp, and tone-clock state.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "list_eq_profiles",
            "description": "List saved per-headphone PEQ profiles and the currently active profile.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "manage_eq_profile",
            "description": "Load, save_as, update, rename, or delete a named per-headphone PEQ profile.",
            "inputSchema": {
                "type": "object",
                "required": ["action"],
                "properties": {
                    "action": { "type": "string", "enum": ["load", "save_as", "update", "rename", "delete"] },
                    "id": { "type": "string" },
                    "name": { "type": "string", "maxLength": 24 },
                    "apply": { "type": "boolean", "default": true }
                }
            }
        },
        {
            "name": "set_eq",
            "description": "Update the 5-band hardware PEQ curve (and optionally apply to hardware tone RAM).",
            "inputSchema": {
                "type": "object",
                "properties": {
                    "preamp_auto": { "type": "boolean" },
                    "preamp_db": { "type": "number", "minimum": -24, "maximum": 0 },
                    "apply": { "type": "boolean", "default": false },
                    "bands": {
                        "type": "array",
                        "items": {
                            "type": "object",
                            "required": ["index"],
                            "properties": {
                                "index": { "type": "integer", "minimum": 0, "maximum": 4 },
                                "type": { "type": "string", "enum": ["low_shelf", "peak", "high_shelf", "notch", "all_pass"] },
                                "fc": { "type": "number", "minimum": 20, "maximum": 20000 },
                                "q": { "type": "number", "minimum": 0.1, "maximum": 10.0 },
                                "gain": { "type": "number", "minimum": -12, "maximum": 12 },
                                "on": { "type": "boolean" }
                            }
                        }
                    }
                }
            }
        },
        {
            "name": "get_settings",
            "description": "Get all device settings (audio, playback, storage, power, and display).",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "set_setting",
            "description": "Update a scalar device setting by key (e.g. sound.high_gain, sound.balance, playback.persist).",
            "inputSchema": {
                "type": "object",
                "required": ["key", "value"],
                "properties": {
                    "key": { "type": "string" },
                    "value": { "type": "integer" }
                }
            }
        },
        {
            "name": "get_dsp",
            "description": "Get external audio DSP provider status, active provider, runtime state, latency, and self-describing effect/parameter schemas.",
            "inputSchema": { "type": "object", "properties": {} }
        },
        {
            "name": "set_dsp",
            "description": "Update audio DSP master enable, select a provider, tune an effect's enabled state/params, toggle extra audio route opt-ins (mix/usbdac/btsink), or reset defaults (requires write or control scope).",
            "inputSchema": {
                "type": "object",
                "properties": {
                    "enabled": { "type": "boolean", "description": "Master DSP enable (or per-effect enable when effect_id is provided)" },
                    "provider_id": { "type": "string", "description": "Provider ID to select or target" },
                    "effect_id": { "type": "string", "description": "Effect ID to configure or reset" },
                    "params": { "type": "object", "description": "Flat map of typed effect parameters matching get_dsp schema" },
                    "routes": {
                        "type": "object",
                        "description": "Optional per-route opt-in flags (mix, usbdac, btsink)",
                        "properties": {
                            "mix": { "type": "boolean" },
                            "usbdac": { "type": "boolean" },
                            "btsink": { "type": "boolean" }
                        }
                    },
                    "reset": { "type": "boolean", "description": "When true, reset the targeted effect or provider to defaults" }
                }
            }
        }
    ])
}
