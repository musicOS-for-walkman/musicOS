//! Static Web UI serving with pre-compressed `.gz` negotiation, strict path confinement,
//! and SPA fallback (ADR-0103 D3/D6).

use std::fs;
use std::path::{Component, Path, PathBuf};

use axum::http::header::{self, HeaderMap, HeaderValue};
use axum::http::StatusCode;
use axum::response::{IntoResponse, Response};

/// Serve a static asset or SPA fallback from `web_root`.
/// Returns `None` if `web_root/index.html` is absent so the caller can fall back
/// to the minimal built-in P1 pairing HTML (useful in unit tests and bare smoke runs).
pub fn try_serve_spa_or_asset(
    web_root: &Path,
    req_path: &str,
    req_headers: &HeaderMap,
) -> Option<Response> {
    let root_canon = fs::canonicalize(web_root).ok()?;
    let index_path = root_canon.join("index.html");
    if !index_path.is_file() {
        return None;
    }

    let trimmed = req_path.trim_start_matches('/');
    let accepts_gzip = req_headers
        .get(header::ACCEPT_ENCODING)
        .and_then(|v| v.to_str().ok())
        .map(|s| s.split(',').any(|part| part.trim().starts_with("gzip")))
        .unwrap_or(false);

    // Try exact file match inside web_root first (e.g. /assets/index-xxx.js, /favicon.svg).
    if !trimmed.is_empty()
        && let Some(candidate) = safe_join(&root_canon, trimmed)
        && candidate.is_file()
    {
        let immutable = trimmed.starts_with("assets/");
        return Some(serve_file(&candidate, accepts_gzip, immutable));
    }

    // Missing asset under /assets/ should return 404 rather than HTML.
    if trimmed.starts_with("assets/") {
        return Some((StatusCode::NOT_FOUND, "not found").into_response());
    }

    // SPA fallback for client-side routes (/, /pair, /pair-agent, /files, ...).
    Some(serve_file(&index_path, accepts_gzip, false))
}

fn safe_join(root_canon: &Path, rel: &str) -> Option<PathBuf> {
    if rel.contains('\0') || rel.contains('\\') {
        return None;
    }
    let mut joined = root_canon.to_path_buf();
    for comp in Path::new(rel).components() {
        match comp {
            Component::Normal(seg) => joined.push(seg),
            Component::CurDir => {}
            _ => return None,
        }
    }
    let canon = fs::canonicalize(&joined).ok()?;
    if !canon.starts_with(root_canon) {
        return None;
    }
    Some(canon)
}

fn serve_file(path: &Path, accepts_gzip: bool, immutable: bool) -> Response {
    let ct = content_type_for(path);
    let gz_path = PathBuf::from(format!("{}.gz", path.display()));
    let (bytes, is_gzip) = if accepts_gzip && gz_path.is_file() {
        match fs::read(&gz_path) {
            Ok(b) => (b, true),
            Err(_) => match fs::read(path) {
                Ok(b) => (b, false),
                Err(_) => return (StatusCode::NOT_FOUND, "not found").into_response(),
            },
        }
    } else {
        match fs::read(path) {
            Ok(b) => (b, false),
            Err(_) => return (StatusCode::NOT_FOUND, "not found").into_response(),
        }
    };

    let mut resp = (StatusCode::OK, bytes).into_response();
    let h = resp.headers_mut();
    h.insert(header::CONTENT_TYPE, HeaderValue::from_static(ct));
    if is_gzip {
        h.insert(header::CONTENT_ENCODING, HeaderValue::from_static("gzip"));
        h.insert(header::VARY, HeaderValue::from_static("Accept-Encoding"));
    }
    if immutable {
        h.insert(
            header::CACHE_CONTROL,
            HeaderValue::from_static("public, max-age=31536000, immutable"),
        );
    } else {
        h.insert(header::CACHE_CONTROL, HeaderValue::from_static("no-store"));
    }
    resp
}

fn content_type_for(path: &Path) -> &'static str {
    match path
        .extension()
        .and_then(|e| e.to_str())
        .map(|s| s.to_ascii_lowercase())
        .as_deref()
    {
        Some("html") => "text/html; charset=utf-8",
        Some("js") | Some("mjs") => "application/javascript; charset=utf-8",
        Some("css") => "text/css; charset=utf-8",
        Some("json") => "application/json; charset=utf-8",
        Some("svg") => "image/svg+xml",
        Some("png") => "image/png",
        Some("ico") => "image/x-icon",
        Some("woff2") => "font/woff2",
        Some("txt") => "text/plain; charset=utf-8",
        _ => "application/octet-stream",
    }
}
