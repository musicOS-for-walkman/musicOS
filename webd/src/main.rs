//! `musicos-webd` — independent Rust HTTP/REST + Web UI + MCP daemon (ADR-0103).

mod api_config;
mod api_p2;
mod audit;
mod auth;
mod config;
mod http;
mod mcp;
mod media;
mod playlists;
mod ratelimit;
mod rpc_bridge;
mod rpc_client;
mod smoke;
mod sync;
mod uploads;
mod webui;

use std::net::SocketAddr;
use std::process::ExitCode;
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use tokio::net::TcpListener;
use tokio::sync::watch;

use crate::audit::AuditLog;
use crate::auth::AuthStore;
use crate::config::{Config, ServiceMode};
use crate::http::{AppState, build_router};
use crate::media::MediaService;
use crate::ratelimit::RateLimiter;
use crate::rpc_bridge::RpcHandle;
use crate::sync::SyncCoordinator;
use crate::uploads::UploadManager;

fn main() -> ExitCode {
    let cfg = match Config::parse_args(std::env::args()) {
        Ok(c) => c,
        Err(msg) => {
            eprintln!("{msg}");
            return if msg.starts_with("Usage:") {
                ExitCode::SUCCESS
            } else {
                ExitCode::from(2)
            };
        }
    };

    // ADR-0103 D6: single-threaded current_thread runtime + bounded blocking pool
    // (2 threads) so disk/hash work cannot starve audio playback on 747.5 MHz single-core.
    let rt = match tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .max_blocking_threads(2)
        .build()
    {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("musicos-webd: failed to build tokio runtime: {e}");
            return ExitCode::FAILURE;
        }
    };

    rt.block_on(async_main(cfg))
}

async fn async_main(cfg: Config) -> ExitCode {
    if cfg.smoke {
        let report = smoke::run_smoke(&cfg).await;
        match serde_json::to_string_pretty(&report) {
            Ok(s) => println!("{s}"),
            Err(e) => eprintln!("musicos-webd: failed to serialize smoke report: {e}"),
        }
        return if report.ok {
            ExitCode::SUCCESS
        } else {
            ExitCode::FAILURE
        };
    }

    if cfg.mode == ServiceMode::Off {
        eprintln!("musicos-webd: mode=off, exiting");
        return ExitCode::SUCCESS;
    }

    let addrs = match cfg.bind_addrs() {
        Ok(a) => a,
        Err(e) => {
            eprintln!("musicos-webd: {e}");
            return ExitCode::from(2);
        }
    };

    let mut listeners: Vec<(SocketAddr, TcpListener)> = Vec::with_capacity(addrs.len());
    for addr in addrs {
        match TcpListener::bind(addr).await {
            Ok(l) => {
                let bound = l.local_addr().unwrap_or(addr);
                eprintln!(
                    "musicos-webd: listening on http://{bound} (mode={})",
                    cfg.mode.as_str()
                );
                listeners.push((bound, l));
            }
            Err(e) => {
                eprintln!("musicos-webd: failed to bind {addr}: {e}");
                return ExitCode::FAILURE;
            }
        }
    }

    let audit = AuditLog::new(cfg.data_dir.clone());
    let auth = AuthStore::load(cfg.data_dir.clone(), audit);
    let media = MediaService::new(cfg.internal_root.clone(), cfg.sd_root.clone());
    media.cleanup_startup_temps();
    let state = Arc::new(AppState {
        model: cfg.model.clone(),
        serial: cfg.serial.clone(),
        hostname: cfg.hostname.clone(),
        lan_ip: cfg.lan_ip.map(|ip| ip.to_string()),
        mode: cfg.mode,
        high_security: AtomicBool::new(cfg.high_security),
        storage_quiescing: AtomicBool::new(false),
        auth: Mutex::new(auth),
        rate: Mutex::new(RateLimiter::default()),
        rpc: Mutex::new(RpcHandle::disconnected()),
        media,
        uploads: Mutex::new(UploadManager::default()),
        sync: Mutex::new(SyncCoordinator::default()),
        web_root: cfg.web_root.clone(),
    });

    let (shutdown_tx, shutdown_rx) = watch::channel(false);
    let rpc_handle = rpc_bridge::spawn_bridge(
        cfg.core_sock.clone(),
        Arc::clone(&state),
        shutdown_rx.clone(),
    );
    state.set_rpc_handle(rpc_handle);

    // Background janitor: prune idle uploads/sync sessions, fire debounced scans, release lease.
    {
        let janitor_state = Arc::clone(&state);
        let mut janitor_stop = shutdown_rx.clone();
        tokio::spawn(async move {
            loop {
                tokio::select! {
                    _ = tokio::time::sleep(Duration::from_secs(2)) => {
                        let active_uploads = {
                            let mut u = janitor_state.uploads.lock().unwrap();
                            u.prune_expired();
                            u.active_count()
                        };
                        let (trigger_scan, release_lease) = {
                            let mut s = janitor_state.sync.lock().unwrap();
                            s.poll_maintenance(active_uploads)
                        };
                        if trigger_scan {
                            let _ = janitor_state.rpc_handle().trigger_library_scan().await;
                        }
                        if release_lease {
                            janitor_state.rpc_handle().set_lease(0);
                        }
                    }
                    _ = janitor_stop.changed() => {
                        if *janitor_stop.borrow() { break; }
                    }
                }
            }
        });
    }

    let router = build_router(state);

    let mut handles = Vec::with_capacity(listeners.len());
    for (bound, listener) in listeners {
        let app = router.clone();
        let mut rx = shutdown_rx.clone();
        handles.push(tokio::spawn(async move {
            let res = axum::serve(listener, app)
                .with_graceful_shutdown(async move {
                    let _ = rx.wait_for(|&stop| stop).await;
                })
                .await;
            if let Err(e) = res {
                eprintln!("musicos-webd: listener {bound} exited with error: {e}");
            }
        }));
    }

    wait_for_shutdown_signal().await;
    eprintln!("musicos-webd: shutdown signal received");
    let _ = shutdown_tx.send(true);
    for h in handles {
        let _ = h.await;
    }
    ExitCode::SUCCESS
}

async fn wait_for_shutdown_signal() {
    #[cfg(unix)]
    {
        use tokio::signal::unix::{SignalKind, signal};
        let mut sigterm = signal(SignalKind::terminate()).ok();
        let mut sigint = signal(SignalKind::interrupt()).ok();
        tokio::select! {
            _ = async {
                if let Some(ref mut s) = sigterm {
                    s.recv().await;
                } else {
                    std::future::pending::<()>().await;
                }
            } => {}
            _ = async {
                if let Some(ref mut s) = sigint {
                    s.recv().await;
                } else {
                    std::future::pending::<()>().await;
                }
            } => {}
        }
    }
    #[cfg(not(unix))]
    {
        let _ = tokio::signal::ctrl_c().await;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use axum::body::Body;
    use axum::http::{Method, Request, StatusCode, header};
    use http_body_util::BodyExt;
    use tower::ServiceExt;

    fn make_state(high_security: bool) -> Arc<AppState> {
        let dir = std::env::temp_dir().join(format!(
            "musicos-webd-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let audit = AuditLog::new(dir.clone());
        let auth = AuthStore::load(dir.clone(), audit);
        let internal_root = dir.join("internal");
        let sd_root = dir.join("sd");
        let _ = std::fs::create_dir_all(&internal_root);
        let _ = std::fs::create_dir_all(&sd_root);
        Arc::new(AppState {
            model: "NW-ZX300A".to_string(),
            serial: "000001".to_string(),
            hostname: "walkman-demo".to_string(),
            lan_ip: Some("192.0.2.10".to_string()),
            mode: ServiceMode::Lan,
            high_security: AtomicBool::new(high_security),
            storage_quiescing: AtomicBool::new(false),
            auth: Mutex::new(auth),
            rate: Mutex::new(RateLimiter::default()),
            rpc: Mutex::new(RpcHandle::disconnected()),
            media: MediaService::new(internal_root, sd_root),
            uploads: Mutex::new(UploadManager::default()),
            sync: Mutex::new(SyncCoordinator::default()),
            web_root: dir.join("web"),
        })
    }

    async fn body_json(resp: axum::response::Response) -> serde_json::Value {
        let bytes = resp.into_body().collect().await.unwrap().to_bytes();
        serde_json::from_slice(&bytes).unwrap()
    }

    #[test]
    fn mode_bind_addrs_contract() {
        let off = Config::parse_args(["musicos-webd", "--mode", "off"].map(String::from)).unwrap();
        assert!(off.bind_addrs().unwrap().is_empty());

        let tunnel =
            Config::parse_args(["musicos-webd", "--mode", "tunnel", "--port", "8080"].map(String::from))
                .unwrap();
        assert_eq!(
            tunnel.bind_addrs().unwrap(),
            vec!["127.0.0.1:8080".parse().unwrap()]
        );

        let lan_missing =
            Config::parse_args(["musicos-webd", "--mode", "lan"].map(String::from)).unwrap();
        assert!(lan_missing.bind_addrs().is_err());

        let lan = Config::parse_args(
            ["musicos-webd", "--mode", "lan", "--lan-ip", "192.0.2.42", "--port", "8080"]
                .map(String::from),
        )
        .unwrap();
        assert_eq!(
            lan.bind_addrs().unwrap(),
            vec![
                "192.0.2.42:8080".parse().unwrap(),
                "127.0.0.1:8080".parse().unwrap(),
            ]
        );
    }

    #[test]
    fn host_guard_security_headers_and_default_deny() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(true);
            let app = build_router(state);

            // DNS rebinding Host rejected.
            let bad_host = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/status")
                        .header(header::HOST, "evil.example.com:8080")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(bad_host.status(), StatusCode::BAD_REQUEST);

            // Allowed Host passes with security headers and zero CORS.
            let resp = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/status")
                        .header(header::HOST, "walkman-demo.local:8080")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(resp.status(), StatusCode::OK);
            assert_eq!(resp.headers().get(header::X_FRAME_OPTIONS).unwrap(), "DENY");
            assert_eq!(
                resp.headers().get(header::X_CONTENT_TYPE_OPTIONS).unwrap(),
                "nosniff"
            );
            assert!(resp.headers().get(header::ACCESS_CONTROL_ALLOW_ORIGIN).is_none());
            let json = body_json(resp).await;
            assert_eq!(json["auth"]["all_apis_authenticated"], true);
            assert_eq!(json["auth"]["oauth2"], false);

            for protected in ["/api/v1/library/tracks", "/api/v1/files", "/mcp"] {
                let r = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .uri(protected)
                            .header(header::HOST, "127.0.0.1:8080")
                            .body(Body::empty())
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                assert_eq!(r.status(), StatusCode::UNAUTHORIZED, "route {protected}");
                assert!(r.headers().get(header::WWW_AUTHENTICATE).is_some());
            }
        });
    }

    #[test]
    fn browser_pairing_csrf_agent_flow_and_revocation() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            // High-security off for standalone HTTP test; device confirmation path tested via RPC bridge.
            let state = make_state(false);
            state
                .auth
                .lock()
                .unwrap()
                .sync_pairing_from_daemon(true, "87654321", 300);
            let app = build_router(Arc::clone(&state));

            // Wrong code -> 401.
            let bad = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/browser/claim")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"code":"00000000"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(bad.status(), StatusCode::UNAUTHORIZED);

            // Valid code -> 200 + HttpOnly SameSite=Strict cookie + Max-Age on remember=true.
            let ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/browser/claim")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"code":"87654321","label":"Arch Firefox","remember":true}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(ok.status(), StatusCode::OK);
            let set_cookie = ok
                .headers()
                .get(header::SET_COOKIE)
                .unwrap()
                .to_str()
                .unwrap()
                .to_string();
            assert!(set_cookie.contains("HttpOnly"));
            assert!(set_cookie.contains("SameSite=Strict"));
            assert!(set_cookie.contains("Max-Age="));
            let cookie_pair = set_cookie.split(';').next().unwrap().to_string();
            let claim_json = body_json(ok).await;
            let csrf = claim_json["csrf_token"].as_str().unwrap().to_string();

            // Reusing the same code fails (single-use).
            let reuse = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/browser/claim")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"code":"87654321"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(reuse.status(), StatusCode::UNAUTHORIZED);

            // Agent cannot request `manage` scope.
            let bad_agent = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/request")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"name":"evil","scopes":["read","manage"]}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(bad_agent.status(), StatusCode::FORBIDDEN);

            // Agent requests read+write.
            let areq = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/request")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"name":"beets-sync","scopes":["read","write"]}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(areq.status(), StatusCode::CREATED);
            let areq_j = body_json(areq).await;
            let req_id = areq_j["request_id"].as_str().unwrap().to_string();
            let user_code = areq_j["user_code"].as_str().unwrap().to_string();
            let poll_secret = areq_j["poll_secret"].as_str().unwrap().to_string();

            // Browser approve without CSRF fails (403).
            let no_csrf = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/approve")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::COOKIE, &cookie_pair)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(format!(
                            r#"{{"code":"{user_code}","scopes":["read","write"]}}"#
                        )))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(no_csrf.status(), StatusCode::FORBIDDEN);

            // Browser approve with CSRF + exact Origin succeeds.
            let appr = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/approve")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::ORIGIN, "http://127.0.0.1:8080")
                        .header(header::COOKIE, &cookie_pair)
                        .header("x-csrf-token", &csrf)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(format!(
                            r#"{{"code":"{user_code}","scopes":["read","write"]}}"#
                        )))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(appr.status(), StatusCode::OK);

            // Agent polls and receives one-time `wmk_...` token.
            let poll = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri(format!("/api/v1/auth/agent/request/{req_id}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header("x-poll-secret", &poll_secret)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(poll.status(), StatusCode::OK);
            let poll_j = body_json(poll).await;
            let token = poll_j["token"].as_str().unwrap().to_string();
            assert!(token.starts_with("wmk_"));

            // Agent token can read `/auth/me` but CANNOT call `manage` `/auth/sessions`.
            let agent_sessions = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/auth/sessions")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, format!("Bearer {token}"))
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(agent_sessions.status(), StatusCode::FORBIDDEN);

            // Device-side revoke_all immediately invalidates both browser & agent credentials.
            state.auth.lock().unwrap().revoke_all("test");
            let revoked = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/auth/me")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, format!("Bearer {token}"))
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(revoked.status(), StatusCode::UNAUTHORIZED);
        });
    }

    #[test]
    fn smoke_self_test_passes_on_host() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .max_blocking_threads(2)
            .build()
            .unwrap();
        let cfg = Config {
            smoke: true,
            smoke_dir: Some(std::env::temp_dir()),
            ..Config::default()
        };
        let report = rt.block_on(smoke::run_smoke(&cfg));
        assert!(report.ok, "smoke report failed: {report:?}");
    }

    #[test]
    fn rpc_bridge_confirm_quiesce_and_revoke_all() {
        use std::sync::atomic::Ordering;
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
        use tokio::net::UnixListener;

        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let sock_path = std::env::temp_dir().join(format!(
                "musicos-webd-bridge-{}-{}.sock",
                std::process::id(),
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            let _ = std::fs::remove_file(&sock_path);
            let listener = UnixListener::bind(&sock_path).unwrap();

            let state = make_state(true);
            let (shutdown_tx, shutdown_rx) = watch::channel(false);
            let handle = rpc_bridge::spawn_bridge(
                sock_path.clone(),
                Arc::clone(&state),
                shutdown_rx.clone(),
            );
            state.set_rpc_handle(handle);
            let app = build_router(Arc::clone(&state));

            // Mock musicosd task: answers session.hello, web.get, web.confirm_request,
            // web.pair_stop, web.quiesce_ack, and pushes events.
            let (quiesce_ack_tx, quiesce_ack_rx) = tokio::sync::oneshot::channel::<u64>();
            let (confirm_seen_tx, confirm_seen_rx) = tokio::sync::oneshot::channel::<String>();
            let (send_ev_tx, mut send_ev_rx) = tokio::sync::mpsc::unbounded_channel::<String>();
            let mock_task = tokio::spawn(async move {
                let (stream, _) = listener.accept().await.unwrap();
                let (r, mut w) = stream.into_split();
                let mut lines = BufReader::new(r).lines();
                let mut quiesce_ack_tx = Some(quiesce_ack_tx);
                let mut confirm_seen_tx = Some(confirm_seen_tx);

                loop {
                    tokio::select! {
                        ev = send_ev_rx.recv() => {
                            if let Some(line) = ev {
                                w.write_all(line.as_bytes()).await.unwrap();
                                w.write_all(b"\n").await.unwrap();
                                w.flush().await.unwrap();
                            } else {
                                break;
                            }
                        }
                        line = lines.next_line() => {
                            let Some(line) = line.unwrap() else { break };
                            let v: serde_json::Value = serde_json::from_str(&line).unwrap();
                            let id = v["id"].as_u64().unwrap_or(0);
                            let method = v["method"].as_str().unwrap_or("");
                            match method {
                                "session.hello" => {
                                    assert_eq!(v["params"]["role"], "webd");
                                    let resp = serde_json::json!({"id": id, "result": {"protocol_version": 2}});
                                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                                    w.write_all(b"\n").await.unwrap();
                                }
                                "web.get" => {
                                    let resp = serde_json::json!({
                                        "id": id,
                                        "result": {
                                            "high_security": 1,
                                            "pair_active": 1,
                                            "pair_code": "87654321",
                                            "pair_remaining_s": 240,
                                            "quiescing": 0
                                        }
                                    });
                                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                                    w.write_all(b"\n").await.unwrap();
                                }
                                "web.confirm_request" => {
                                    let cid = v["params"]["confirm_id"].as_str().unwrap().to_string();
                                    if let Some(tx) = confirm_seen_tx.take() {
                                        let _ = tx.send(cid.clone());
                                    }
                                    let resp = serde_json::json!({"id": id, "result": {"ok": true, "confirm_id": cid}});
                                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                                    w.write_all(b"\n").await.unwrap();
                                }
                                "web.quiesce_ack" => {
                                    let qid = v["params"]["quiesce_id"].as_u64().unwrap_or(0);
                                    if let Some(tx) = quiesce_ack_tx.take() {
                                        let _ = tx.send(qid);
                                    }
                                    let resp = serde_json::json!({"id": id, "result": {"ok": true, "quiesce_id": qid}});
                                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                                    w.write_all(b"\n").await.unwrap();
                                }
                                _ => {
                                    let resp = serde_json::json!({"id": id, "result": {"ok": true}});
                                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                                    w.write_all(b"\n").await.unwrap();
                                }
                            }
                            w.flush().await.unwrap();
                        }
                    }
                }
            });

            // Wait briefly for initial web.get sync to populate pairing code "87654321".
            for _ in 0..40 {
                if state.auth.lock().unwrap().pairing_active() {
                    break;
                }
                tokio::time::sleep(std::time::Duration::from_millis(25)).await;
            }
            assert!(state.auth.lock().unwrap().pairing_active());

            // 1. Browser claims session.
            let claim = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/browser/claim")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::ORIGIN, "http://127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"code":"87654321","label":"Firefox"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(claim.status(), StatusCode::OK);
            let set_cookie = claim
                .headers()
                .get(header::SET_COOKIE)
                .unwrap()
                .to_str()
                .unwrap()
                .to_string();
            let cookie_pair = set_cookie.split(';').next().unwrap().to_string();
            let csrf = body_json(claim).await["csrf_token"]
                .as_str()
                .unwrap()
                .to_string();

            // 2. Agent requests pairing; browser approves under high_security=true -> 202.
            let areq = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/request")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"name":"Codex","scopes":["read","write"]}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(areq.status(), StatusCode::CREATED);
            let areq_j = body_json(areq).await;
            let req_id = areq_j["request_id"].as_str().unwrap().to_string();
            let user_code = areq_j["user_code"].as_str().unwrap().to_string();
            let poll_secret = areq_j["poll_secret"].as_str().unwrap().to_string();

            let appr = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/auth/agent/approve")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::ORIGIN, "http://127.0.0.1:8080")
                        .header(header::COOKIE, &cookie_pair)
                        .header("x-csrf-token", &csrf)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(format!(
                            r#"{{"code":"{user_code}","scopes":["read","write"]}}"#
                        )))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(appr.status(), StatusCode::ACCEPTED);
            let confirm_id = tokio::time::timeout(
                std::time::Duration::from_secs(2),
                confirm_seen_rx,
            )
            .await
            .unwrap()
            .unwrap();

            // 3. Mock musicosd pushes web.confirm_result(approved) -> agent gets one-time token.
            send_ev_tx
                .send(
                    serde_json::json!({
                        "event": "web.confirm_result",
                        "seq": 2,
                        "data": {"confirm_id": confirm_id, "decision": "approved"}
                    })
                    .to_string(),
                )
                .unwrap();
            let mut token = String::new();
            for _ in 0..40 {
                let poll = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .uri(format!("/api/v1/auth/agent/request/{req_id}"))
                            .header(header::HOST, "127.0.0.1:8080")
                            .header("x-poll-secret", &poll_secret)
                            .body(Body::empty())
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                let status = poll.status();
                let j = body_json(poll).await;
                if status == StatusCode::OK {
                    token = j["token"].as_str().unwrap().to_string();
                    break;
                }
                tokio::time::sleep(std::time::Duration::from_millis(25)).await;
            }
            assert!(token.starts_with("wmk_"));

            // Second poll must NOT replay the secret token.
            let poll2 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri(format!("/api/v1/auth/agent/request/{req_id}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header("x-poll-secret", &poll_secret)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_ne!(poll2.status(), StatusCode::OK);

            // 4. Synchronous UMS quiesce event -> web.quiesce_ack + status.storage_quiescing=true.
            send_ev_tx
                .send(
                    serde_json::json!({
                        "event": "web.quiesce",
                        "seq": 3,
                        "data": {"quiesce_id": 7}
                    })
                    .to_string(),
                )
                .unwrap();
            let acked_qid = tokio::time::timeout(
                std::time::Duration::from_secs(2),
                quiesce_ack_rx,
            )
            .await
            .unwrap()
            .unwrap();
            assert_eq!(acked_qid, 7);
            assert!(state.storage_quiescing.load(Ordering::SeqCst));

            // 5. web.revoke_all event immediately invalidates the issued agent token.
            send_ev_tx
                .send(
                    serde_json::json!({
                        "event": "web.revoke_all",
                        "seq": 4,
                        "data": {"reason": "device_ui"}
                    })
                    .to_string(),
                )
                .unwrap();
            for _ in 0..40 {
                let me = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .uri("/api/v1/auth/me")
                            .header(header::HOST, "127.0.0.1:8080")
                            .header(header::AUTHORIZATION, format!("Bearer {token}"))
                            .body(Body::empty())
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                if me.status() == StatusCode::UNAUTHORIZED {
                    break;
                }
                tokio::time::sleep(std::time::Duration::from_millis(25)).await;
            }
            let me_final = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/auth/me")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, format!("Bearer {token}"))
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(me_final.status(), StatusCode::UNAUTHORIZED);

            let _ = shutdown_tx.send(true);
            drop(send_ev_tx);
            let _ = mock_task.await;
            let _ = std::fs::remove_file(&sock_path);
        });
    }

    fn mint_test_token(state: &AppState, name: &str, scopes: Vec<crate::auth::Scope>) -> String {
        let mut auth = state.auth.lock().unwrap();
        match auth
            .create_manual_token(name, scopes, "test", false)
            .unwrap()
        {
            crate::auth::ManualTokenCreate::Issued { token, .. } => token,
            _ => panic!("expected immediate token"),
        }
    }

    #[test]
    fn p2_path_guard_nfc_symlink_and_case_conflict() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(false);
            let tok = mint_test_token(
                &state,
                "rw",
                vec![
                    crate::auth::Scope::Read,
                    crate::auth::Scope::Write,
                    crate::auth::Scope::Delete,
                ],
            );
            let authz = format!("Bearer {tok}");
            let app = build_router(Arc::clone(&state));

            // Create a symlink inside SD pointing outside media whitelist.
            let evil_link = state.media.root_path(crate::media::RootKind::Sd).join("escape.flac");
            let _ = std::os::unix::fs::symlink("/etc/hosts", &evil_link);

            // Symlink read & delete rejected.
            for (method, uri) in [
                (Method::GET, "/api/v1/files/sd/escape.flac"),
                (Method::DELETE, "/api/v1/files/sd/escape.flac"),
                (Method::PUT, "/api/v1/files/sd/CON.flac"),
                (Method::PUT, "/api/v1/files/sd/bad:name.flac"),
                (Method::PUT, "/api/v1/files/sd/trailing."),
                (Method::GET, "/api/v1/files/etc/passwd"),
            ] {
                let r = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .method(method)
                            .uri(uri)
                            .header(header::HOST, "127.0.0.1:8080")
                            .header(header::AUTHORIZATION, &authz)
                            .body(Body::empty())
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                assert_eq!(r.status(), StatusCode::BAD_REQUEST, "expected 400 for {uri}");
            }

            // Unicode NFC: NFD `か\u{3099}.flac` (%E3%81%8B%E3%82%99) normalizes to NFC `が.flac`.
            let nfd_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/%E3%81%8B%E3%82%99.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::from("kana-data"))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(nfd_put.status(), StatusCode::CREATED);
            let nfd_j = body_json(nfd_put).await;
            assert_eq!(nfd_j["path"], "/sd/が.flac");
            assert!(state.media.root_path(crate::media::RootKind::Sd).join("が.flac").exists());

            // Case-insensitive conflict check (`Track.flac` vs `track.flac`).
            let p1 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/Track.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::from("aaa"))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(p1.status(), StatusCode::CREATED);

            let p2 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/track.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::from("bbb"))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(p2.status(), StatusCode::CONFLICT);
        });
    }

    #[test]
    fn p2_files_put_range_download_move_and_trash_scopes() {
        use sha2::{Digest, Sha256};

        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(false);
            let rw_tok = mint_test_token(
                &state,
                "rw-only",
                vec![crate::auth::Scope::Read, crate::auth::Scope::Write],
            );
            let full_tok = mint_test_token(
                &state,
                "rwd",
                vec![
                    crate::auth::Scope::Read,
                    crate::auth::Scope::Write,
                    crate::auth::Scope::Delete,
                ],
            );
            let rw_authz = format!("Bearer {rw_tok}");
            let full_authz = format!("Bearer {full_tok}");
            let app = build_router(Arc::clone(&state));

            let payload = b"0123456789ABCDEF";
            let sha = crate::media::hex_encode(&Sha256::digest(payload));

            // Bad SHA-256 -> 422 checksum_mismatch.
            let bad_sha = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/Album/song.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header("x-content-sha256", "0".repeat(64))
                        .body(Body::from(&payload[..]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(bad_sha.status(), StatusCode::UNPROCESSABLE_ENTITY);

            // Good SHA-256 -> 201 Created.
            let ok_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/Album/song.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header("x-content-sha256", &sha)
                        .body(Body::from(&payload[..]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(ok_put.status(), StatusCode::CREATED);

            // Duplicate content without overwrite -> 409 duplicate.
            let dup = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/Album/song.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header("x-content-sha256", &sha)
                        .body(Body::from(&payload[..]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dup.status(), StatusCode::CONFLICT);
            assert_eq!(body_json(dup).await["error"]["code"], "duplicate");

            // HEAD + Range 206 download + attachment header.
            let head = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::HEAD)
                        .uri("/api/v1/files/sd/Album/song.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(head.status(), StatusCode::OK);
            assert_eq!(head.headers().get(header::CONTENT_LENGTH).unwrap(), "16");

            let dl = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/files/sd/Album/song.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::RANGE, "bytes=2-5")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dl.status(), StatusCode::PARTIAL_CONTENT);
            assert!(
                dl.headers()
                    .get(header::CONTENT_DISPOSITION)
                    .unwrap()
                    .to_str()
                    .unwrap()
                    .starts_with("attachment;")
            );
            assert_eq!(
                dl.headers().get(header::CONTENT_TYPE).unwrap(),
                "application/octet-stream"
            );
            let part = dl.into_body().collect().await.unwrap().to_bytes();
            assert_eq!(&part[..], b"2345");

            // Move file.
            let mv = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/files/move")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"from":"/sd/Album/song.flac","to":"/sd/Album/renamed.flac"}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(mv.status(), StatusCode::OK);

            // Delete requires `delete` scope (rw-only token -> 403 insufficient_scope).
            let del_denied = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::DELETE)
                        .uri("/api/v1/files/sd/Album/renamed.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(del_denied.status(), StatusCode::FORBIDDEN);

            // Delete with delete scope -> Trash -> Restore -> Delete -> Empty.
            let del_ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::DELETE)
                        .uri("/api/v1/files/sd/Album/renamed.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &full_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(del_ok.status(), StatusCode::OK);
            let trash_id = body_json(del_ok).await["trashed"]["id"]
                .as_str()
                .unwrap()
                .to_string();

            let rest = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri(format!("/api/v1/trash/{trash_id}/restore"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(rest.status(), StatusCode::OK);
            assert!(
                state
                    .media
                    .root_path(crate::media::RootKind::Sd)
                    .join("Album/renamed.flac")
                    .exists()
            );

            let del2 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::DELETE)
                        .uri("/api/v1/files/sd/Album/renamed.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &full_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(del2.status(), StatusCode::OK);

            let empty = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/trash/empty")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &full_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(empty.status(), StatusCode::OK);
            assert_eq!(body_json(empty).await["removed"], 1);
        });
    }

    #[test]
    fn p2_chunked_uploads_owner_concurrency_and_quiesce() {
        use sha2::{Digest, Sha256};

        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(false);
            let tok1 = mint_test_token(&state, "u1", vec![crate::auth::Scope::Write]);
            let tok2 = mint_test_token(&state, "u2", vec![crate::auth::Scope::Write]);
            let auth1 = format!("Bearer {tok1}");
            let auth2 = format!("Bearer {tok2}");
            let app = build_router(Arc::clone(&state));

            let data = b"hello-chunk!";
            let sha = crate::media::hex_encode(&Sha256::digest(data));

            // Create chunked upload.
            let c1 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/uploads")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(format!(
                            r#"{{"path":"/sd/Big/track.flac","size":12,"sha256":"{sha}"}}"#
                        )))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(c1.status(), StatusCode::CREATED);
            let uid = body_json(c1).await["upload_id"].as_str().unwrap().to_string();

            // Other token cannot read/patch upload -> 403.
            let steal = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri(format!("/api/v1/uploads/{uid}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth2)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(steal.status(), StatusCode::FORBIDDEN);

            // Chunk 1 via Upload-Offset.
            let p1 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri(format!("/api/v1/uploads/{uid}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header("upload-offset", "0")
                        .body(Body::from(&data[..6]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(p1.status(), StatusCode::OK);
            assert_eq!(body_json(p1).await["offset"], 6);

            // Wrong offset -> 409 conflict with expected_offset.
            let bad_off = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri(format!("/api/v1/uploads/{uid}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header("upload-offset", "0")
                        .body(Body::from(&data[..6]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(bad_off.status(), StatusCode::CONFLICT);
            assert_eq!(body_json(bad_off).await["error"]["details"]["expected_offset"], 6);

            // Chunk 2 via Content-Range.
            let p2 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri(format!("/api/v1/uploads/{uid}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header(header::CONTENT_RANGE, "bytes 6-11/12")
                        .body(Body::from(&data[6..]))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(p2.status(), StatusCode::OK);

            // Complete -> atomic rename + verified SHA-256.
            let done = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri(format!("/api/v1/uploads/{uid}/complete"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(done.status(), StatusCode::OK);
            assert_eq!(body_json(done).await["sha256"], sha);

            // Concurrency cap (max 2) + quiesce immediately aborts active uploads.
            for idx in 1..=2 {
                let r = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .method(Method::POST)
                            .uri("/api/v1/uploads")
                            .header(header::HOST, "127.0.0.1:8080")
                            .header(header::AUTHORIZATION, &auth1)
                            .header(header::CONTENT_TYPE, "application/json")
                            .body(Body::from(format!(
                                r#"{{"path":"/sd/c{idx}.flac","size":100}}"#
                            )))
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                assert_eq!(r.status(), StatusCode::CREATED);
            }
            let r3 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/uploads")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"path":"/sd/c3.flac","size":100}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(r3.status(), StatusCode::CONFLICT);

            state.enter_storage_quiesce();
            assert_eq!(state.uploads.lock().unwrap().active_count(), 0);
            let blocked = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/uploads")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &auth1)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"path":"/sd/c4.flac","size":100}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(blocked.status(), StatusCode::SERVICE_UNAVAILABLE);
        });
    }

    #[test]
    fn p2_sync_plan_batch_session_playlists_and_library_rpc() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
        use tokio::net::UnixListener;

        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let sock_path = std::env::temp_dir().join(format!(
                "musicos-webd-p2-{}-{}.sock",
                std::process::id(),
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            let _ = std::fs::remove_file(&sock_path);
            let listener = UnixListener::bind(&sock_path).unwrap();

            let state = make_state(false);
            let tok = mint_test_token(
                &state,
                "beets",
                vec![
                    crate::auth::Scope::Read,
                    crate::auth::Scope::Write,
                    crate::auth::Scope::Delete,
                ],
            );
            let authz = format!("Bearer {tok}");

            let (shutdown_tx, shutdown_rx) = watch::channel(false);
            let handle = rpc_bridge::spawn_bridge(
                sock_path.clone(),
                Arc::clone(&state),
                shutdown_rx.clone(),
            );
            state.set_rpc_handle(handle);
            let app = build_router(Arc::clone(&state));

            let scan_calls = Arc::new(AtomicUsize::new(0));
            let pl_refresh_calls = Arc::new(AtomicUsize::new(0));
            let scan_calls_m = Arc::clone(&scan_calls);
            let pl_refresh_m = Arc::clone(&pl_refresh_calls);

            let mock_task = tokio::spawn(async move {
                let (stream, _) = listener.accept().await.unwrap();
                let (r, mut w) = stream.into_split();
                let mut lines = BufReader::new(r).lines();
                while let Some(line) = lines.next_line().await.unwrap() {
                    let v: serde_json::Value = serde_json::from_str(&line).unwrap();
                    let id = v["id"].as_u64().unwrap_or(0);
                    let method = v["method"].as_str().unwrap_or("");
                    let result = match method {
                        "session.hello" => serde_json::json!({
                            "protocol_version": 2,
                            "session_generation": {"daemon_instance": "abcd1234", "library_generation": 1, "queue_epoch": 1}
                        }),
                        "web.get" => serde_json::json!({"high_security": 0, "quiescing": 0}),
                        "storage.get" => serde_json::json!({"sd_mounted": true, "ums_active": false}),
                        "library.list" => serde_json::json!({
                            "total": 2,
                            "visible": 2,
                            "scanning": 0,
                            "scan_done": 2,
                            "scan_total": 2,
                            "rows": [
                                {"id": 1, "title": "Blue Train", "artist": "John Coltrane", "album": "Blue Train", "album_artist": "John Coltrane", "duration": 640, "path": "/sd/Blue Train.flac"},
                                {"id": 2, "title": "So What", "artist": "Miles Davis", "album": "Kind of Blue", "album_artist": "Miles Davis", "duration": 562, "path": "/sd/So What.flac"}
                            ]
                        }),
                        "library.scan" => {
                            scan_calls_m.fetch_add(1, Ordering::SeqCst);
                            serde_json::json!({"started": true, "scanning": 1, "tracks": 2})
                        }
                        "library.scan_status" => serde_json::json!({
                            "scanning": 0, "scan_done": 2, "scan_total": 2, "tracks": 2, "visible": 2
                        }),
                        "library.playlist_refresh" => {
                            pl_refresh_m.fetch_add(1, Ordering::SeqCst);
                            serde_json::json!({"ok": true})
                        }
                        _ => serde_json::json!({"ok": true}),
                    };
                    let resp = serde_json::json!({"id": id, "result": result});
                    w.write_all(resp.to_string().as_bytes()).await.unwrap();
                    w.write_all(b"\n").await.unwrap();
                    w.flush().await.unwrap();
                }
            });

            // Wait for bridge handshake.
            for _ in 0..40 {
                if state
                    .rpc_handle()
                    .call("storage.get", serde_json::json!({}), false)
                    .await
                    .is_ok()
                {
                    break;
                }
                tokio::time::sleep(Duration::from_millis(25)).await;
            }

            // Seed one existing file on SD for sync/plan diff.
            let sd = state.media.root_path(crate::media::RootKind::Sd);
            std::fs::write(sd.join("keep.flac"), b"1234").unwrap();
            std::fs::write(sd.join("old.flac"), b"old").unwrap();

            // 1. POST /sync/plan
            let plan = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/sync/plan")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"root":"sd","include_extra":true,"files":[
                                {"path":"keep.flac","size":4},
                                {"path":"new.flac","size":10}
                            ]}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(plan.status(), StatusCode::OK);
            let pj = body_json(plan).await;
            assert_eq!(pj["unchanged_count"], 1);
            assert_eq!(pj["missing"].as_array().unwrap().len(), 1);
            assert_eq!(pj["extra"].as_array().unwrap().len(), 1);
            assert_eq!(pj["space"]["fits"], true);

            // 2. Batch sync session: begin -> PUT with sync_id -> commit triggers ONE library.scan.
            let begin = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/sync/begin")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"root":"sd","label":"beets"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(begin.status(), StatusCode::CREATED);
            let sid = body_json(begin).await["sync_id"]
                .as_str()
                .unwrap()
                .to_string();

            let up = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri(format!("/api/v1/files/sd/new.flac?sync_id={sid}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::from("0123456789"))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(up.status(), StatusCode::CREATED);
            assert_eq!(scan_calls.load(Ordering::SeqCst), 0);

            let commit = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri(format!("/api/v1/sync/{sid}/commit"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(commit.status(), StatusCode::OK);
            let cj = body_json(commit).await;
            assert_eq!(cj["mutated_files"], 1);
            assert_eq!(cj["scan_triggered"], true);
            assert_eq!(scan_calls.load(Ordering::SeqCst), 1);

            // 3. Playlists CRUD + musicosd library.playlist_refresh.
            let pl_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/playlists/Jazz")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"tracks":["/sd/keep.flac"]}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(pl_put.status(), StatusCode::OK);
            assert_eq!(pl_refresh_calls.load(Ordering::SeqCst), 1);

            let pl_add = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/playlists/Jazz/tracks")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"tracks":["/sd/new.flac"]}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(pl_add.status(), StatusCode::OK);
            assert_eq!(body_json(pl_add).await["tracks"].as_array().unwrap().len(), 2);

            // 4. Library tracks/albums/artists/stats + jobs + storage.
            let tr = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/library/tracks?query=coltrane")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(tr.status(), StatusCode::OK);
            assert_eq!(body_json(tr).await["total"], 1);

            let alb = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/library/albums")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(alb.status(), StatusCode::OK);
            assert_eq!(body_json(alb).await["total"], 2);

            let job = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/jobs/library-scan")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(job.status(), StatusCode::OK);
            assert_eq!(body_json(job).await["status"], "idle");

            let _ = shutdown_tx.send(true);
            let _ = mock_task.await;
            let _ = std::fs::remove_file(&sock_path);
        });
    }

    #[test]
    fn p3_mcp_streamable_http_tools_scopes_and_quiesce() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(false);
            let app = build_router(Arc::clone(&state));

            // 1. Unauthenticated GET & POST /mcp must return 401.
            let unauth_post = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":1,"method":"initialize"}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(unauth_post.status(), StatusCode::UNAUTHORIZED);

            let unauth_get = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::GET)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(unauth_get.status(), StatusCode::UNAUTHORIZED);

            // Issue two Bearer tokens: rw (no delete) and full (read+write+delete).
            let rw_tok = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token(
                    "mcp-rw",
                    vec![crate::auth::Scope::Read, crate::auth::Scope::Write],
                    "test",
                    false,
                )
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, .. } => token,
                _ => panic!("expected immediate issue"),
            };
            let full_tok = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token(
                    "mcp-full",
                    vec![
                        crate::auth::Scope::Read,
                        crate::auth::Scope::Write,
                        crate::auth::Scope::Delete,
                    ],
                    "test",
                    false,
                )
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, .. } => token,
                _ => panic!("expected immediate issue"),
            };
            let rw_authz = format!("Bearer {rw_tok}");
            let full_authz = format!("Bearer {full_tok}");

            // Authenticated GET /mcp returns 405 Method Not Allowed (stateless).
            let get_405 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::GET)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(get_405.status(), StatusCode::METHOD_NOT_ALLOWED);

            // initialize + notification + tools/list
            let init = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26"}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(init.status(), StatusCode::OK);
            let init_j = body_json(init).await;
            assert_eq!(init_j["result"]["protocolVersion"], "2025-03-26");
            assert_eq!(init_j["result"]["serverInfo"]["name"], "musicos-webd");
            assert!(
                init_j["result"]["instructions"]
                    .as_str()
                    .unwrap_or("")
                    .contains("begin_upload_session")
            );

            let notif = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","method":"notifications/initialized"}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(notif.status(), StatusCode::ACCEPTED);

            let tools = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"jsonrpc":"2.0","id":2,"method":"tools/list"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            let tools_j = body_json(tools).await;
            assert_eq!(tools_j["result"]["tools"].as_array().unwrap().len(), 23);

            // Seed a file under /sd and call manage_playlist + plan_sync + scope-checked delete.
            std::fs::write(
                state.media.root_path(crate::media::RootKind::Sd).join("01.flac"),
                b"fLaCdemo",
            )
            .unwrap();

            let pl_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"manage_playlist","arguments":{"action":"put","name":"AgentList","tracks":["/sd/01.flac"]}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let pl_j = body_json(pl_put).await;
            assert_eq!(pl_j["result"]["isError"], false);
            assert_eq!(pl_j["result"]["structuredContent"]["name"], "AgentList");

            // delete_to_trash with rw token (lacks delete scope) must fail with -32003.
            let del_denied = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"delete_to_trash","arguments":{"path":"/sd/01.flac"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let dd_j = body_json(del_denied).await;
            assert_eq!(dd_j["error"]["code"], -32003);
            assert_eq!(dd_j["error"]["data"]["code"], "insufficient_scope");

            // delete_to_trash with delete scope succeeds, then restore_trash brings it back.
            let del_ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &full_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"delete_to_trash","arguments":{"path":"/sd/01.flac"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let do_j = body_json(del_ok).await;
            assert_eq!(do_j["result"]["isError"], false);
            let trash_id = do_j["result"]["structuredContent"]["trashed"]["id"]
                .as_str()
                .unwrap()
                .to_string();

            let rest_ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            serde_json::json!({
                                "jsonrpc": "2.0",
                                "id": 6,
                                "method": "tools/call",
                                "params": {
                                    "name": "restore_trash",
                                    "arguments": { "id": trash_id }
                                }
                            })
                            .to_string(),
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(body_json(rest_ok).await["result"]["isError"], false);

            // Quiescing blocks storage MCP tools cleanly.
            state.enter_storage_quiesce();
            let q_res = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"list_files","arguments":{"path":"/sd"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let q_j = body_json(q_res).await;
            assert_eq!(q_j["result"]["isError"], true);
            assert_eq!(
                q_j["result"]["structuredContent"]["error"]["code"],
                "storage_busy"
            );
        });
    }

    #[test]
    fn p3_static_webui_spa_fallback_and_gzip() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(true);
            let assets_dir = state.web_root.join("assets");
            std::fs::create_dir_all(&assets_dir).unwrap();
            std::fs::write(
                state.web_root.join("index.html"),
                b"<!doctype html><div id=\"root\">SPA</div>",
            )
            .unwrap();
            std::fs::write(assets_dir.join("app.js"), b"console.log('plain');").unwrap();
            std::fs::write(assets_dir.join("app.js.gz"), b"FAKEGZBYTES").unwrap();

            let app = build_router(Arc::clone(&state));

            // SPA route /files serves index.html with no-store.
            let spa = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/files")
                        .header(header::HOST, "127.0.0.1:8080")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(spa.status(), StatusCode::OK);
            assert_eq!(spa.headers().get(header::CACHE_CONTROL).unwrap(), "no-store");
            let spa_body = spa.into_body().collect().await.unwrap().to_bytes();
            assert!(String::from_utf8_lossy(&spa_body).contains("SPA"));

            // Hashed asset with Accept-Encoding: gzip serves pre-compressed .gz + immutable cache.
            let gz = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/assets/app.js")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::ACCEPT_ENCODING, "gzip, deflate")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(gz.status(), StatusCode::OK);
            assert_eq!(gz.headers().get(header::CONTENT_ENCODING).unwrap(), "gzip");
            assert!(
                gz.headers()
                    .get(header::CACHE_CONTROL)
                    .unwrap()
                    .to_str()
                    .unwrap()
                    .contains("immutable")
            );
            let gz_body = gz.into_body().collect().await.unwrap().to_bytes();
            assert_eq!(&gz_body[..], b"FAKEGZBYTES");

            // Missing asset under /assets/ returns 404 (not index.html).
            let miss = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/assets/missing.js")
                        .header(header::HOST, "127.0.0.1:8080")
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(miss.status(), StatusCode::NOT_FOUND);
        });
    }

    #[test]
    fn p3_eq_and_settings_rest_and_mcp() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let sock_path = std::env::temp_dir().join(format!(
                "musicos-webd-eq-test-{}-{}.sock",
                std::process::id(),
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            let _ = std::fs::remove_file(&sock_path);
            let listener = tokio::net::UnixListener::bind(&sock_path).unwrap();

            let mock_task = tokio::spawn(async move {
                use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
                let (stream, _) = listener.accept().await.unwrap();
                let (rd, mut wr) = stream.into_split();
                let mut reader = BufReader::new(rd);
                let mut line = String::new();
                while reader.read_line(&mut line).await.unwrap_or(0) > 0 {
                    let v: serde_json::Value = serde_json::from_str(&line).unwrap();
                    let id = v["id"].as_u64().unwrap_or(0);
                    let method = v["method"].as_str().unwrap_or("");
                    let reply = match method {
                        "session.hello" => serde_json::json!({
                            "id": id,
                            "result": { "web": { "high_security": false } }
                        }),
                        "eq.get" => serde_json::json!({
                            "id": id,
                            "result": {
                                "available": true,
                                "state": 1,
                                "message": "ok",
                                "has_stock": true,
                                "applied_comp_db": 2.5,
                                "family": 0,
                                "view": 1,
                                "preamp_auto": 1,
                                "preamp_db": -2.5,
                                "dirty": 0,
                                "bands": [
                                    { "index": 0, "type": "low_shelf", "fc": 80.0, "q": 0.7, "gain": 3.0, "on": 1 }
                                ]
                            }
                        }),
                        "eq.set_curve" => serde_json::json!({ "id": id, "result": { "ok": true } }),
                        "eq.apply" => serde_json::json!({
                            "id": id,
                            "result": { "queued": true, "seq": 7 }
                        }),
                        "eq.profile_list" => serde_json::json!({
                            "id": id,
                            "result": {
                                "active_id": "p0001",
                                "active_name": "HD 600",
                                "profiles": [
                                    { "id": "p0001", "name": "HD 600", "enabled": 5 },
                                    { "id": "p0002", "name": "IE 900", "enabled": 3 }
                                ]
                            }
                        }),
                        "eq.profile_save" => serde_json::json!({
                            "id": id,
                            "result": { "ok": true, "id": "p0003", "name": v["params"]["name"] }
                        }),
                        "eq.profile_load" => serde_json::json!({
                            "id": id,
                            "result": { "ok": true, "id": v["params"]["id"], "name": "IE 900", "queued": true, "seq": 8 }
                        }),
                        "settings.schema" => serde_json::json!({
                            "id": id,
                            "result": {
                                "settings": [
                                    { "group": "声音", "key": "sound.high_gain", "title": "高增益", "type": "bool", "min": 0, "max": 1, "value": 0 }
                                ]
                            }
                        }),
                        "power.get" => serde_json::json!({
                            "id": id,
                            "result": { "backlight_pct": 80, "dim_after_s": 30 }
                        }),
                        "display.get" => serde_json::json!({
                            "id": id,
                            "result": { "hw_accel": 1, "home": 1 }
                        }),
                        "region.get" => serde_json::json!({
                            "id": id,
                            "result": { "timezone": "Asia/Shanghai", "locale": "zh-CN", "clock_24h": 1, "ntp_auto": 1 }
                        }),
                        "region.set" => serde_json::json!({
                            "id": id,
                            "result": {
                                "timezone": v["params"].get("timezone").and_then(|x| x.as_str()).unwrap_or("Asia/Shanghai"),
                                "locale": v["params"].get("locale").and_then(|x| x.as_str()).unwrap_or("zh-CN"),
                                "clock_24h": 1,
                                "ntp_auto": 1
                            }
                        }),
                        "settings.set" => serde_json::json!({
                            "id": id,
                            "result": { "ok": true, "key": v["params"]["key"] }
                        }),
                        "dsp.get" => {
                            let param = serde_json::json!({
                                "key": "wet_mix",
                                "title": "Wet Mix",
                                "unit": "%",
                                "group": "spatial",
                                "type": "float",
                                "min": 0.0,
                                "max": 100.0,
                                "step": 1.0,
                                "default": 25.0,
                                "value": 25.0
                            });
                            let effect = serde_json::json!({
                                "id": "room_reverb",
                                "title": "Room Reverb",
                                "description": "Freeverb-style reverb",
                                "group": "spatial",
                                "enabled": true,
                                "default_enabled": true,
                                "changes_output_rate": false,
                                "effective_state": "active",
                                "bypass_reason": "",
                                "headroom_db": 0.0,
                                "params": [param]
                            });
                            let provider = serde_json::json!({
                                "id": "reverb",
                                "name": "Room Reverb",
                                "version": "1.0.0",
                                "vendor": "musicOS",
                                "is_addon": false,
                                "probed": true,
                                "effects": [effect]
                            });
                            serde_json::json!({
                                "id": id,
                                "result": {
                                    "available": true,
                                    "enabled": true,
                                    "selected_provider": "reverb",
                                    "active_provider": "reverb",
                                    "state": "idle",
                                    "bypass_reason": "",
                                    "latency_frames": 0,
                                    "latency_ms": 0.0,
                                    "in_rate": 0,
                                    "out_rate": 0,
                                    "stream_channels": 2,
                                    "headroom_db": 0.0,
                                    "error": "",
                                    "routes": { "mix": false, "usbdac": false, "btsink": false },
                                    "providers": [provider]
                                }
                            })
                        }
                        "dsp.set_enabled" | "dsp.select" | "dsp.set_effect" | "dsp.set_routes" | "dsp.reset" => {
                            serde_json::json!({ "id": id, "result": { "ok": true } })
                        }
                        _ => serde_json::json!({ "id": id, "result": { "ok": true } }),
                    };
                    wr.write_all(format!("{reply}\n").as_bytes()).await.unwrap();
                    line.clear();
                }
            });

            let state = make_state(false);
            let (shutdown_tx, shutdown_rx) = watch::channel(false);
            let rpc = rpc_bridge::spawn_bridge(sock_path.clone(), Arc::clone(&state), shutdown_rx);
            state.set_rpc_handle(rpc);
            tokio::time::sleep(Duration::from_millis(80)).await;

            let app = build_router(Arc::clone(&state));
            let ro_tok = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token("ro", vec![crate::auth::Scope::Read], "test", false)
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, .. } => token,
                _ => panic!("expected issue"),
            };
            let ctl_tok = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token(
                    "ctl",
                    vec![crate::auth::Scope::Read, crate::auth::Scope::Control],
                    "test",
                    false,
                )
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, .. } => token,
                _ => panic!("expected issue"),
            };
            let ro_authz = format!("Bearer {ro_tok}");
            let ctl_authz = format!("Bearer {ctl_tok}");

            // GET /api/v1/eq & GET /api/v1/settings succeed with read scope.
            let eq_r = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/eq")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(eq_r.status(), StatusCode::OK);
            assert_eq!(body_json(eq_r).await["available"], true);

            let set_r = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/settings")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(set_r.status(), StatusCode::OK);
            let set_j = body_json(set_r).await;
            assert_eq!(set_j["power"]["backlight_pct"], 80);
            assert_eq!(set_j["display"]["hw_accel"], 1);
            assert_eq!(set_j["region"]["locale"], "zh-CN");

            // Read-only token cannot mutate EQ or settings (403).
            let eq_deny = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/eq")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"preamp_auto":true}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(eq_deny.status(), StatusCode::FORBIDDEN);

            // Control token can update & apply EQ and patch settings.
            let eq_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/eq")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"preamp_auto":true,"apply":true,"bands":[{"index":0,"type":"low_shelf","fc":80,"q":0.7,"gain":3.0,"on":true}]}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(eq_put.status(), StatusCode::OK);
            assert_eq!(body_json(eq_put).await["apply"]["seq"], 7);

            let patch_s = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/settings")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"key":"sound.high_gain","value":1}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(patch_s.status(), StatusCode::OK);

            let patch_reg = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/settings/region")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"locale":"en-US"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(patch_reg.status(), StatusCode::OK);
            assert_eq!(body_json(patch_reg).await["locale"], "en-US");

            // MCP set_eq with control token works.
            let mcp_eq = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"set_eq","arguments":{"preamp_auto":true,"apply":true}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(body_json(mcp_eq).await["result"]["isError"], false);

            // Profile list + create + load via REST.
            let prof_list = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/eq/profiles")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(prof_list.status(), StatusCode::OK);
            let pl_j = body_json(prof_list).await;
            assert_eq!(pl_j["active_id"], "p0001");
            assert_eq!(pl_j["profiles"].as_array().unwrap().len(), 2);

            let prof_load = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/eq/profiles/p0002/load")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"apply":true}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(prof_load.status(), StatusCode::OK);
            assert_eq!(body_json(prof_load).await["load"]["seq"], 8);

            // GET /api/v1/dsp succeeds with read scope; PATCH requires write/control.
            let dsp_get = app
                .clone()
                .oneshot(
                    Request::builder()
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_get.status(), StatusCode::OK);
            let dsp_j = body_json(dsp_get).await;
            assert_eq!(dsp_j["available"], true);
            assert_eq!(dsp_j["selected_provider"], "reverb");

            let dsp_deny = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"enabled":false}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_deny.status(), StatusCode::FORBIDDEN);

            let dsp_bad = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_bad.status(), StatusCode::BAD_REQUEST);

            let dsp_patch = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"provider_id":"reverb","effect_id":"room_reverb","enabled":true,"params":{"wet_mix":40.0}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_patch.status(), StatusCode::OK);
            assert_eq!(body_json(dsp_patch).await["selected_provider"], "reverb");

            let dsp_reset = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"reset":true,"provider_id":"reverb"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_reset.status(), StatusCode::OK);

            let dsp_routes = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri("/api/v1/dsp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"routes":{"mix":true,"usbdac":true}}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(dsp_routes.status(), StatusCode::OK);
            assert!(body_json(dsp_routes).await["routes"].is_object());

            // MCP tools: get_dsp (read) + set_dsp (write/control only, bad params rejected).
            let mcp_list = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":10,"method":"tools/list","params":{}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let mcp_list_j = body_json(mcp_list).await;
            let tool_names: Vec<&str> = mcp_list_j["result"]["tools"]
                .as_array()
                .unwrap()
                .iter()
                .filter_map(|t| t["name"].as_str())
                .collect();
            assert!(tool_names.contains(&"get_dsp"));
            assert!(tool_names.contains(&"set_dsp"));

            let mcp_get_dsp = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"get_dsp","arguments":{}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(mcp_get_dsp.status(), StatusCode::OK);
            let mcp_get_dsp_j = body_json(mcp_get_dsp).await;
            assert_eq!(mcp_get_dsp_j["result"]["isError"], false);
            assert!(
                mcp_get_dsp_j["result"]["content"][0]["text"]
                    .as_str()
                    .unwrap()
                    .contains("\"selected_provider\": \"reverb\"")
            );

            let mcp_set_deny = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"set_dsp","arguments":{"enabled":true}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(body_json(mcp_set_deny).await["error"]["code"], -32003);

            let mcp_set_bad = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"set_dsp","arguments":{}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(body_json(mcp_set_bad).await["error"]["code"], -32602);

            let mcp_set_ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"set_dsp","arguments":{"provider_id":"reverb","effect_id":"room_reverb","enabled":true,"params":{"wet_mix":35.0}}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let mcp_set_ok_j = body_json(mcp_set_ok).await;
            assert_eq!(mcp_set_ok_j["result"]["isError"], false);

            let mcp_set_routes = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ctl_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"set_dsp","arguments":{"routes":{"mix":true,"btsink":true}}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(body_json(mcp_set_routes).await["result"]["isError"], false);

            let _ = shutdown_tx.send(true);
            let _ = mock_task.await;
            let _ = std::fs::remove_file(&sock_path);
        });
    }

    #[test]
    fn p3_mcp_upload_session_token_scope_transfer_and_revocation() {
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        rt.block_on(async {
            let state = make_state(false);
            let app = build_router(Arc::clone(&state));

            let ro_tok = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token("mcp-ro", vec![crate::auth::Scope::Read], "test", false)
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, .. } => token,
                _ => panic!("expected immediate issue"),
            };
            let (rw_tok, rw_sess_id) = match state
                .auth
                .lock()
                .unwrap()
                .create_manual_token(
                    "mcp-rw",
                    vec![crate::auth::Scope::Read, crate::auth::Scope::Write],
                    "test",
                    false,
                )
                .unwrap()
            {
                crate::auth::ManualTokenCreate::Issued { token, session } => (token, session.id),
                _ => panic!("expected immediate issue"),
            };
            let ro_authz = format!("Bearer {ro_tok}");
            let rw_authz = format!("Bearer {rw_tok}");

            // 1. Read-only token cannot start an upload session (-32003 insufficient_scope).
            let ro_begin = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &ro_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"begin_upload_session","arguments":{"root":"sd"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(ro_begin.status(), StatusCode::OK);
            let ro_j = body_json(ro_begin).await;
            assert_eq!(ro_j["error"]["code"], -32003);

            // 2. Write token opens an upload session on /sd and gets a wmu_... token + base_url.
            let begin = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"begin_upload_session","arguments":{"root":"sd","label":"album-batch"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(begin.status(), StatusCode::OK);
            let begin_j = body_json(begin).await;
            assert_eq!(begin_j["result"]["isError"], false);
            let sc = &begin_j["result"]["structuredContent"];
            let sync_id = sc["sync_id"].as_str().unwrap().to_string();
            let upload_token = sc["upload_token"].as_str().unwrap().to_string();
            assert!(upload_token.starts_with(&format!("wmu_{sync_id}_")));
            assert_eq!(sc["base_url"], "http://127.0.0.1:8080");
            assert_eq!(sc["root"], "sd");
            assert_eq!(sc["virtual_root"], "/sd");
            let up_authz = format!("Bearer {upload_token}");

            // 3. Upload a small file via PUT using ONLY the temporary upload_token (even omitting ?sync_id).
            let put_ok = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/Artist/Album/01.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .body(Body::from(b"fLaC-small-track".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(put_ok.status(), StatusCode::CREATED);
            assert!(
                state
                    .media
                    .root_path(crate::media::RootKind::Sd)
                    .join("Artist/Album/01.flac")
                    .exists()
            );

            // 4. Chunked upload via /api/v1/uploads using ONLY upload_token.
            let c_up = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/uploads")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"path":"/sd/Artist/Album/02.flac","size":10,"overwrite":false}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(c_up.status(), StatusCode::CREATED);
            let c_up_j = body_json(c_up).await;
            let upload_id = c_up_j["upload_id"].as_str().unwrap().to_string();
            assert_eq!(c_up_j["sync_id"], sync_id);

            let p_up = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PATCH)
                        .uri(format!("/api/v1/uploads/{upload_id}"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .header("upload-offset", "0")
                        .body(Body::from(b"0123456789".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(p_up.status(), StatusCode::OK);

            let done_up = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri(format!("/api/v1/uploads/{upload_id}/complete"))
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .body(Body::empty())
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(done_up.status(), StatusCode::OK);

            // 5. Security boundaries for wmu_... token:
            //    - Cannot write to a different root (/internal).
            let wrong_root_put = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/internal/sneak.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .body(Body::from(b"nope".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(wrong_root_put.status(), StatusCode::FORBIDDEN);

            let wrong_root_mkdir = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/api/v1/files/mkdir")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(r#"{"path":"/internal/nope"}"#))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(wrong_root_mkdir.status(), StatusCode::FORBIDDEN);

            //    - Cannot pass a mismatched sync_id.
            let wrong_sid = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/other.flac?sync_id=deadbeef")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .body(Body::from(b"nope".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(wrong_sid.status(), StatusCode::FORBIDDEN);

            //    - Rejected on non-upload endpoints (DELETE, GET download, /mcp, /api/v1/auth/me).
            for (method, uri) in [
                (Method::DELETE, "/api/v1/files/sd/Artist/Album/01.flac"),
                (Method::GET, "/api/v1/files/sd/Artist/Album/01.flac"),
                (Method::GET, "/api/v1/auth/me"),
                (Method::POST, "/mcp"),
            ] {
                let resp = app
                    .clone()
                    .oneshot(
                        Request::builder()
                            .method(method)
                            .uri(uri)
                            .header(header::HOST, "127.0.0.1:8080")
                            .header(header::AUTHORIZATION, &up_authz)
                            .body(Body::empty())
                            .unwrap(),
                    )
                    .await
                    .unwrap();
                assert_eq!(
                    resp.status(),
                    StatusCode::UNAUTHORIZED,
                    "wmu token must be rejected on {uri}"
                );
            }

            // 6. Commit via MCP: reports 2 mutated files and revokes the temporary upload token.
            let commit = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            serde_json::json!({
                                "jsonrpc": "2.0",
                                "id": 3,
                                "method": "tools/call",
                                "params": {
                                    "name": "commit_upload_session",
                                    "arguments": { "sync_id": sync_id }
                                }
                            })
                            .to_string(),
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(commit.status(), StatusCode::OK);
            let commit_j = body_json(commit).await;
            assert_eq!(commit_j["result"]["isError"], false);
            assert_eq!(commit_j["result"]["structuredContent"]["mutated_files"], 2);

            let after_commit = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/after-commit.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up_authz)
                        .body(Body::from(b"late".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(after_commit.status(), StatusCode::UNAUTHORIZED);

            // 7. Start a second upload session, verify cancel_upload_session revokes the wmu_ token.
            let begin_cancel = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"begin_upload_session","arguments":{"root":"sd"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let bc_j = body_json(begin_cancel).await;
            let cancel_sid = bc_j["result"]["structuredContent"]["sync_id"]
                .as_str()
                .unwrap()
                .to_string();
            let cancel_tok = bc_j["result"]["structuredContent"]["upload_token"]
                .as_str()
                .unwrap()
                .to_string();
            let cancel_authz = format!("Bearer {cancel_tok}");

            let do_cancel = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            serde_json::json!({
                                "jsonrpc": "2.0",
                                "id": 5,
                                "method": "tools/call",
                                "params": {
                                    "name": "cancel_upload_session",
                                    "arguments": { "sync_id": cancel_sid }
                                }
                            })
                            .to_string(),
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(do_cancel.status(), StatusCode::OK);
            assert_eq!(body_json(do_cancel).await["result"]["isError"], false);

            let after_cancel = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/after-cancel.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &cancel_authz)
                        .body(Body::from(b"cancelled".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(after_cancel.status(), StatusCode::UNAUTHORIZED);

            // 8. Start another upload session, then revoke the parent agent session -> wmu_ fails immediately.
            let begin2 = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::POST)
                        .uri("/mcp")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &rw_authz)
                        .header(header::CONTENT_TYPE, "application/json")
                        .body(Body::from(
                            r#"{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"begin_upload_session","arguments":{"root":"sd"}}}"#,
                        ))
                        .unwrap(),
                )
                .await
                .unwrap();
            let begin2_j = body_json(begin2).await;
            let up2_token = begin2_j["result"]["structuredContent"]["upload_token"]
                .as_str()
                .unwrap()
                .to_string();
            let up2_authz = format!("Bearer {up2_token}");

            state
                .auth
                .lock()
                .unwrap()
                .revoke_session(&rw_sess_id, "test")
                .unwrap();

            let after_revoke = app
                .clone()
                .oneshot(
                    Request::builder()
                        .method(Method::PUT)
                        .uri("/api/v1/files/sd/after-revoke.flac")
                        .header(header::HOST, "127.0.0.1:8080")
                        .header(header::AUTHORIZATION, &up2_authz)
                        .body(Body::from(b"revoked".as_slice()))
                        .unwrap(),
                )
                .await
                .unwrap();
            assert_eq!(after_revoke.status(), StatusCode::UNAUTHORIZED);
        });
    }
}
