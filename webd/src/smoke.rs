//! P0 Linux 3.10.26 + ARMv7 compatibility self-test (`--smoke`).
//!
//! Exercises the exact runtime surface required by ADR-0103 D6:
//! - `getrandom` + `HashMap` `RandomState` (verifies `/dev/urandom` fallback on 3.10 `ENOSYS`)
//! - `tokio` `current_thread` runtime, timerfd, `TcpListener`, and `UnixListener`/`UnixStream`
//! - `axum` HTTP/1.1 streaming request body -> `sha2::Sha256` -> `subtle::ConstantTimeEq`
//! - `tokio::fs` write -> `sync_all` (`fsync`) -> atomic `rename` -> `libc::statvfs`
//! - Optional non-root media mount permission probes (`/contents/Music`, `/contents_ext/MUSIC`)

use std::collections::HashMap;
use std::ffi::CString;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};

use axum::Router;
use axum::body::Body;
use axum::http::StatusCode;
use axum::routing::put;
use http_body_util::BodyExt;
use serde::Serialize;
use sha2::{Digest, Sha256};
use subtle::ConstantTimeEq;
use tokio::io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream, UnixListener};

use crate::config::Config;
use crate::rpc_client::RpcClient;

#[derive(Debug, Serialize)]
pub struct SmokeReport {
    pub ok: bool,
    pub uid: u32,
    pub gid: u32,
    pub groups: Vec<u32>,
    pub checks: Vec<CheckResult>,
    pub media_probes: Vec<MediaProbe>,
}

#[derive(Debug, Serialize)]
pub struct CheckResult {
    pub name: &'static str,
    pub ok: bool,
    pub detail: String,
    pub elapsed_ms: u64,
}

#[derive(Debug, Serialize)]
pub struct MediaProbe {
    pub path: String,
    pub exists: bool,
    pub stat_uid: Option<u32>,
    pub stat_gid: Option<u32>,
    pub stat_mode_octal: Option<String>,
    pub readable: bool,
    pub writable: bool,
    pub statvfs_avail_bytes: Option<u64>,
    pub error: Option<String>,
}

pub async fn run_smoke(cfg: &Config) -> SmokeReport {
    let (uid, gid, groups) = process_identity();
    let base_dir = cfg
        .smoke_dir
        .clone()
        .unwrap_or_else(|| PathBuf::from("/tmp"));

    let mut checks = Vec::new();
    checks.push(run_check("getrandom_and_hashmap", check_getrandom()));
    checks.push(run_check("tokio_timer", check_timer().await));
    checks.push(run_check(
        "unix_socket_roundtrip",
        check_unix_socket(&base_dir).await,
    ));
    checks.push(run_check(
        "axum_stream_sha256_fs_rename_statvfs",
        check_axum_stream_and_fs(&base_dir).await,
    ));

    let mut media_probes = Vec::new();
    if cfg.probe_media {
        media_probes.push(probe_media_dir(&cfg.internal_root).await);
        media_probes.push(probe_media_dir(&cfg.sd_root).await);
    }

    let ok = checks.iter().all(|c| c.ok);
    SmokeReport {
        ok,
        uid,
        gid,
        groups,
        checks,
        media_probes,
    }
}

fn run_check(name: &'static str, outcome: Result<(String, u64), (String, u64)>) -> CheckResult {
    match outcome {
        Ok((detail, elapsed_ms)) => CheckResult {
            name,
            ok: true,
            detail,
            elapsed_ms,
        },
        Err((detail, elapsed_ms)) => CheckResult {
            name,
            ok: false,
            detail,
            elapsed_ms,
        },
    }
}

fn process_identity() -> (u32, u32, Vec<u32>) {
    // SAFETY: POSIX getuid/getgid/getgroups with properly sized buffer.
    unsafe {
        let uid = libc::getuid();
        let gid = libc::getgid();
        let n = libc::getgroups(0, std::ptr::null_mut());
        let mut groups = Vec::new();
        if n > 0 {
            let mut raw = vec![0 as libc::gid_t; n as usize];
            let got = libc::getgroups(n, raw.as_mut_ptr());
            if got > 0 {
                groups.extend(raw[..got as usize].iter().copied());
            }
        }
        (uid, gid, groups)
    }
}

fn check_getrandom() -> Result<(String, u64), (String, u64)> {
    let t0 = Instant::now();
    let mut buf = [0u8; 32];
    if let Err(e) = getrandom::fill(&mut buf) {
        return Err((format!("getrandom::fill failed: {e}"), elapsed_ms(t0)));
    }
    if buf.iter().all(|&b| b == 0) {
        return Err(("getrandom returned all zeros".to_string(), elapsed_ms(t0)));
    }
    let mut map: HashMap<String, u32> = HashMap::new();
    map.insert("musicos".to_string(), 1);
    if map.get("musicos") != Some(&1) {
        return Err(("HashMap lookup failed".to_string(), elapsed_ms(t0)));
    }
    let eq = bool::from(buf.ct_eq(&buf));
    if !eq {
        return Err(("subtle::ct_eq self-check failed".to_string(), elapsed_ms(t0)));
    }
    Ok((
        format!("32B entropy ok (first={:02x}{:02x}), HashMap+subtle ok", buf[0], buf[1]),
        elapsed_ms(t0),
    ))
}

async fn check_timer() -> Result<(String, u64), (String, u64)> {
    let t0 = Instant::now();
    tokio::time::sleep(Duration::from_millis(15)).await;
    let ms = elapsed_ms(t0);
    Ok((format!("slept {ms} ms"), ms))
}

async fn check_unix_socket(base_dir: &Path) -> Result<(String, u64), (String, u64)> {
    let t0 = Instant::now();
    let sock_path = base_dir.join(format!("musicos-webd-smoke-{}.sock", std::process::id()));
    let _ = std::fs::remove_file(&sock_path);

    let listener = match UnixListener::bind(&sock_path) {
        Ok(l) => l,
        Err(e) => return Err((format!("UnixListener::bind {}: {e}", sock_path.display()), elapsed_ms(t0))),
    };

    let srv = tokio::spawn(async move {
        let (conn, _) = listener.accept().await.map_err(|e| format!("accept: {e}"))?;
        let (r, mut w) = conn.into_split();
        let mut lines = tokio::io::BufReader::new(r);
        for _ in 0..2 {
            let mut line = String::new();
            let n = lines
                .read_line(&mut line)
                .await
                .map_err(|e| format!("read: {e}"))?;
            if n == 0 {
                break;
            }
            let req: serde_json::Value =
                serde_json::from_str(line.trim_end()).map_err(|e| format!("json: {e}"))?;
            let id = req.get("id").and_then(serde_json::Value::as_u64).unwrap_or(0);
            let method = req.get("method").and_then(serde_json::Value::as_str).unwrap_or("");
            let resp = match method {
                "session.hello" => serde_json::json!({"id": id, "result": {"protocol_version": 2}}),
                "session.ping" => serde_json::json!({"id": id, "result": {"ok": true}}),
                _ => serde_json::json!({"id": id, "error": {"code": "METHOD_NOT_FOUND"}}),
            };
            let mut out = serde_json::to_string(&resp).map_err(|e| format!("encode: {e}"))?;
            out.push('\n');
            w.write_all(out.as_bytes())
                .await
                .map_err(|e| format!("write: {e}"))?;
        }
        Ok::<(), String>(())
    });

    let res = async {
        let mut client = RpcClient::connect(&sock_path).await?;
        let hello = client.hello_observer().await?;
        if hello["result"]["protocol_version"] != 2 {
            return Err(format!("unexpected hello reply: {hello}"));
        }
        let ping = client.ping().await?;
        if ping["result"]["ok"] != true {
            return Err(format!("unexpected ping reply: {ping}"));
        }
        drop(client);
        srv.await.map_err(|e| format!("join: {e}"))??;
        Ok::<String, String>("AF_UNIX NDJSON hello+ping ok".to_string())
    }
    .await;

    let _ = std::fs::remove_file(&sock_path);
    match res {
        Ok(msg) => Ok((msg, elapsed_ms(t0))),
        Err(err) => Err((err, elapsed_ms(t0))),
    }
}

async fn check_axum_stream_and_fs(base_dir: &Path) -> Result<(String, u64), (String, u64)> {
    let t0 = Instant::now();
    let work_dir = base_dir.join(format!("musicos-webd-smoke-{}", std::process::id()));
    if let Err(e) = tokio::fs::create_dir_all(&work_dir).await {
        return Err((format!("create_dir_all: {e}"), elapsed_ms(t0)));
    }

    let tmp_path = Arc::new(work_dir.join(".upload.tmp"));
    let final_path = Arc::new(work_dir.join("track.bin"));

    let tmp_for_handler = Arc::clone(&tmp_path);
    let final_for_handler = Arc::clone(&final_path);

    let app = Router::new().route(
        "/upload",
        put(move |mut body: Body| {
            let tmp = Arc::clone(&tmp_for_handler);
            let dst = Arc::clone(&final_for_handler);
            async move {
                let mut file = tokio::fs::File::create(&*tmp)
                    .await
                    .map_err(|e| (StatusCode::INTERNAL_SERVER_ERROR, format!("create: {e}")))?;
                let mut hasher = Sha256::new();
                let mut total: usize = 0;

                while let Some(frame_res) = body.frame().await {
                    let frame = frame_res
                        .map_err(|e| (StatusCode::BAD_REQUEST, format!("body: {e}")))?;
                    if let Ok(data) = frame.into_data() {
                        hasher.update(&data);
                        file.write_all(&data)
                            .await
                            .map_err(|e| (StatusCode::INTERNAL_SERVER_ERROR, format!("write: {e}")))?;
                        total += data.len();
                    }
                }
                file.sync_all()
                    .await
                    .map_err(|e| (StatusCode::INTERNAL_SERVER_ERROR, format!("fsync: {e}")))?;
                drop(file);

                tokio::fs::rename(&*tmp, &*dst)
                    .await
                    .map_err(|e| (StatusCode::INTERNAL_SERVER_ERROR, format!("rename: {e}")))?;

                let digest = hex_lower(&hasher.finalize());
                Ok::<String, (StatusCode, String)>(format!("{total}:{digest}"))
            }
        }),
    );

    let res = async {
        let listener = TcpListener::bind("127.0.0.1:0")
            .await
            .map_err(|e| format!("TcpListener::bind(127.0.0.1:0): {e}"))?;
        let addr = listener.local_addr().map_err(|e| format!("local_addr: {e}"))?;

        let (tx, rx) = tokio::sync::oneshot::channel::<()>();
        let srv = tokio::spawn(async move {
            axum::serve(listener, app)
                .with_graceful_shutdown(async move {
                    let _ = rx.await;
                })
                .await
        });

        // 128 KiB synthetic payload streamed over raw HTTP/1.1 PUT.
        let payload: Vec<u8> = (0..(128 * 1024)).map(|i| ((i * 31 + 7) & 0xff) as u8).collect();
        let expected_hash = hex_lower(&Sha256::digest(&payload));

        let mut stream = TcpStream::connect(addr)
            .await
            .map_err(|e| format!("TcpStream::connect: {e}"))?;
        let req_head = format!(
            "PUT /upload HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
            payload.len()
        );
        stream
            .write_all(req_head.as_bytes())
            .await
            .map_err(|e| format!("write req head: {e}"))?;
        for chunk in payload.chunks(8192) {
            stream
                .write_all(chunk)
                .await
                .map_err(|e| format!("write chunk: {e}"))?;
        }
        stream.flush().await.map_err(|e| format!("flush: {e}"))?;

        let mut resp = Vec::new();
        stream
            .read_to_end(&mut resp)
            .await
            .map_err(|e| format!("read resp: {e}"))?;
        let _ = tx.send(());
        let _ = srv.await;

        let resp_text = String::from_utf8_lossy(&resp);
        let expected_body = format!("{}:{expected_hash}", payload.len());
        if !resp_text.starts_with("HTTP/1.1 200") || !resp_text.contains(&expected_body) {
            return Err(format!("unexpected HTTP response: {resp_text}"));
        }

        let on_disk = tokio::fs::read(&*final_path)
            .await
            .map_err(|e| format!("read renamed file: {e}"))?;
        let disk_hash = hex_lower(&Sha256::digest(&on_disk));
        if !bool::from(disk_hash.as_bytes().ct_eq(expected_hash.as_bytes())) {
            return Err("renamed file SHA-256 mismatch".to_string());
        }

        let avail = statvfs_avail(&work_dir).map_err(|e| format!("statvfs: {e}"))?;
        Ok::<String, String>(format!(
            "128 KiB stream+fsync+rename ok (sha256={}.., statvfs_avail={} MiB)",
            &expected_hash[..12],
            avail / (1024 * 1024)
        ))
    }
    .await;

    let _ = tokio::fs::remove_dir_all(&work_dir).await;
    match res {
        Ok(msg) => Ok((msg, elapsed_ms(t0))),
        Err(err) => Err((err, elapsed_ms(t0))),
    }
}

async fn probe_media_dir(path: &Path) -> MediaProbe {
    let path_str = path.display().to_string();
    let meta = match std::fs::metadata(path) {
        Ok(m) => m,
        Err(e) => {
            return MediaProbe {
                path: path_str,
                exists: false,
                stat_uid: None,
                stat_gid: None,
                stat_mode_octal: None,
                readable: false,
                writable: false,
                statvfs_avail_bytes: None,
                error: Some(format!("stat: {e}")),
            };
        }
    };

    let readable = std::fs::read_dir(path).is_ok();
    let avail = statvfs_avail(path).ok();

    let probe_file = path.join(format!(".musicos-webd-probe-{}", std::process::id()));
    let (writable, write_err) = match tokio::fs::File::create(&probe_file).await {
        Ok(mut f) => {
            let r = async {
                f.write_all(b"ok").await?;
                f.sync_all().await?;
                Ok::<(), std::io::Error>(())
            }
            .await;
            drop(f);
            let _ = tokio::fs::remove_file(&probe_file).await;
            match r {
                Ok(()) => (true, None),
                Err(e) => (false, Some(format!("write/fsync: {e}"))),
            }
        }
        Err(e) => (false, Some(format!("create probe: {e}"))),
    };

    MediaProbe {
        path: path_str,
        exists: true,
        stat_uid: Some(meta.uid()),
        stat_gid: Some(meta.gid()),
        stat_mode_octal: Some(format!("{:04o}", meta.mode() & 0o7777)),
        readable,
        writable,
        statvfs_avail_bytes: avail,
        error: write_err,
    }
}

pub fn statvfs_avail(path: &Path) -> Result<u64, String> {
    let c_path = CString::new(path.as_os_str().as_bytes())
        .map_err(|_| "path contains interior NUL".to_string())?;
    let mut vfs: libc::statvfs = unsafe { std::mem::zeroed() };
    let rc = unsafe { libc::statvfs(c_path.as_ptr(), &mut vfs) };
    if rc != 0 {
        return Err(std::io::Error::last_os_error().to_string());
    }
    let frsize = if vfs.f_frsize > 0 {
        vfs.f_frsize as u64
    } else {
        vfs.f_bsize as u64
    };
    Ok((vfs.f_bavail as u64).saturating_mul(frsize))
}

fn hex_lower(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

fn elapsed_ms(t0: Instant) -> u64 {
    t0.elapsed().as_millis() as u64
}
