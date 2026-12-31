//! Persistent `AF_UNIX` control-plane bridge to `musicosd` (`role: "webd"`).
//!
//! Responsibilities (ADR-0103 D1/D3/D5):
//! - Connect to `/run/musicos/core.sock` as `role: "webd"` (SO_PEERCRED verified)
//! - Sync `web.changed` (pairing code, high_security, quiescing) into `AppState`
//! - Deliver `web.confirm_result` to `AuthStore`
//! - Handle `web.quiesce` immediately by flipping `storage_quiescing = true` and
//!   replying `web.quiesce_ack` so UMS / SD unmount never hits `EBUSY`
//! - Handle `web.revoke_all` by revoking every session/token immediately
//! - Forward outbound `web.confirm_request`, `web.pair_stop`, and `web.lease`

use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;

use serde_json::{Value, json};
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::net::UnixStream;
use tokio::sync::{mpsc, oneshot, watch};

use crate::http::AppState;

#[derive(Debug)]
pub enum RpcBridgeError {
    Offline,
    Busy,
    Rejected(String),
}

enum OutboundCmd {
    ConfirmRequest {
        confirm_id: String,
        kind: String,
        name: String,
        scopes: String,
        code: String,
        source: String,
        ttl_s: u32,
        reply: oneshot::Sender<Result<(), RpcBridgeError>>,
    },
    PairStop,
    SetLease {
        ttl_s: u32,
    },
    GenericCall {
        method: String,
        params: Value,
        mutating: bool,
        reply: oneshot::Sender<Result<Value, RpcBridgeError>>,
    },
}

#[derive(Clone)]
pub struct RpcHandle {
    tx: mpsc::Sender<OutboundCmd>,
}

impl RpcHandle {
    pub fn disconnected() -> Self {
        let (tx, _rx) = mpsc::channel(1);
        Self { tx }
    }

    pub async fn request_confirm(
        &self,
        confirm_id: String,
        kind: String,
        name: String,
        scopes: String,
        code: String,
        source: String,
        ttl_s: u32,
    ) -> Result<(), RpcBridgeError> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(OutboundCmd::ConfirmRequest {
                confirm_id,
                kind,
                name,
                scopes,
                code,
                source,
                ttl_s,
                reply: reply_tx,
            })
            .await
            .map_err(|_| RpcBridgeError::Offline)?;
        reply_rx.await.unwrap_or(Err(RpcBridgeError::Offline))
    }

    pub fn notify_pair_consumed(&self) {
        let _ = self.tx.try_send(OutboundCmd::PairStop);
    }

    pub fn set_lease(&self, ttl_s: u32) {
        let _ = self.tx.try_send(OutboundCmd::SetLease { ttl_s });
    }

    pub async fn call(
        &self,
        method: &str,
        params: Value,
        mutating: bool,
    ) -> Result<Value, RpcBridgeError> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(OutboundCmd::GenericCall {
                method: method.to_string(),
                params,
                mutating,
                reply: reply_tx,
            })
            .await
            .map_err(|_| RpcBridgeError::Offline)?;
        reply_rx.await.unwrap_or(Err(RpcBridgeError::Offline))
    }

    pub async fn trigger_library_scan(&self) -> Result<Value, RpcBridgeError> {
        self.call("library.scan", json!({}), true).await
    }

    pub async fn playlist_refresh(&self, fs_path: &str) -> Result<Value, RpcBridgeError> {
        self.call("library.playlist_refresh", json!({ "path": fs_path }), true)
            .await
    }
}

pub fn spawn_bridge(
    sock_path: PathBuf,
    state: Arc<AppState>,
    shutdown: watch::Receiver<bool>,
) -> RpcHandle {
    let (tx, rx) = mpsc::channel::<OutboundCmd>(32);
    tokio::spawn(bridge_loop(sock_path, state, rx, shutdown));
    RpcHandle { tx }
}

async fn bridge_loop(
    sock_path: PathBuf,
    state: Arc<AppState>,
    mut cmd_rx: mpsc::Receiver<OutboundCmd>,
    mut shutdown: watch::Receiver<bool>,
) {
    let mut op_seq: u64 = 1;
    loop {
        if *shutdown.borrow() {
            break;
        }
        match UnixStream::connect(&sock_path).await {
            Ok(stream) => {
                if let Err(e) =
                    run_session(stream, &state, &mut cmd_rx, &mut shutdown, &mut op_seq).await
                {
                    eprintln!("musicos-webd: core.sock session ended: {e}");
                }
            }
            Err(_) => {
                // Drain queued confirmation requests with Offline while disconnected.
                while let Ok(cmd) = cmd_rx.try_recv() {
                    match cmd {
                        OutboundCmd::ConfirmRequest { reply, .. } => {
                            let _ = reply.send(Err(RpcBridgeError::Offline));
                        }
                        OutboundCmd::GenericCall { reply, .. } => {
                            let _ = reply.send(Err(RpcBridgeError::Offline));
                        }
                        _ => {}
                    }
                }
            }
        }
        if *shutdown.borrow() {
            break;
        }
        tokio::select! {
            _ = tokio::time::sleep(Duration::from_secs(1)) => {}
            _ = shutdown.changed() => {
                if *shutdown.borrow() { break; }
            }
        }
    }
}

async fn run_session(
    stream: UnixStream,
    state: &Arc<AppState>,
    cmd_rx: &mut mpsc::Receiver<OutboundCmd>,
    shutdown: &mut watch::Receiver<bool>,
    op_seq: &mut u64,
) -> Result<(), String> {
    let (r, mut writer) = stream.into_split();
    let mut reader = BufReader::new(r);
    let mut next_id: u64 = 1;

    // 1. Handshake as restricted `webd` role.
    let hello_id = next_id;
    next_id += 1;
    send_json(
        &mut writer,
        &json!({
            "id": hello_id,
            "method": "session.hello",
            "params": {
                "protocol_version": 2,
                "client": "musicos-webd",
                "role": "webd",
                "subscribe": [
                    "web.changed",
                    "web.confirm_result",
                    "web.quiesce",
                    "web.revoke_all",
                    "web.sync_request",
                    "library.changed"
                ]
            }
        }),
    )
    .await?;

    let mut line = String::new();
    let hello_resp = read_until_id(&mut reader, &mut line, hello_id, state).await?;
    if hello_resp.get("error").is_some() {
        return Err(format!("hello rejected: {hello_resp}"));
    }
    let mut session_gen = hello_resp
        .pointer("/result/session_generation")
        .cloned()
        .unwrap_or(Value::Null);

    // 2. Fetch initial `web.get` state so pairing code / high_security are synced immediately.
    let init_id = next_id;
    next_id += 1;
    send_json(
        &mut writer,
        &json!({ "id": init_id, "method": "web.get", "params": {} }),
    )
    .await?;
    let init_resp = read_until_id(&mut reader, &mut line, init_id, state).await?;
    if let Some(res) = init_resp.get("result") {
        apply_web_snapshot(state, res);
    }
    // A new connection: musicosd has to be told about the sync apps again.
    state.rpc_link.fetch_add(1, std::sync::atomic::Ordering::SeqCst);

    let mut pending_confirm: HashMap<u64, oneshot::Sender<Result<(), RpcBridgeError>>> =
        HashMap::new();
    let mut pending_calls: HashMap<u64, oneshot::Sender<Result<Value, RpcBridgeError>>> =
        HashMap::new();

    // 3. Multiplex daemon events and outbound RPC calls.
    // Keep `line` intact across `select!` iterations; clear only when a complete line arrives.
    line.clear();
    loop {
        tokio::select! {
            read_res = reader.read_line(&mut line) => {
                let n = read_res.map_err(|e| format!("read: {e}"))?;
                if n == 0 {
                    for (_, tx) in pending_confirm.drain() {
                        let _ = tx.send(Err(RpcBridgeError::Offline));
                    }
                    for (_, tx) in pending_calls.drain() {
                        let _ = tx.send(Err(RpcBridgeError::Offline));
                    }
                    return Err("daemon closed core.sock".to_string());
                }
                let raw_line = std::mem::take(&mut line);
                let Ok(val) = serde_json::from_str::<Value>(raw_line.trim_end()) else {
                    continue;
                };
                if let Some(sg) = val.get("session_generation") {
                    session_gen = sg.clone();
                }
                if let Some(ev) = val.get("event").and_then(Value::as_str) {
                    let data = val.get("data").unwrap_or(&Value::Null);
                    if ev == "web.quiesce" {
                        let qid = data.get("quiesce_id").and_then(Value::as_u64).unwrap_or(0);
                        state.enter_storage_quiesce();
                        let ack_id = next_id;
                        next_id += 1;
                        let _ = send_json(&mut writer, &json!({
                            "id": ack_id,
                            "method": "web.quiesce_ack",
                            "params": { "quiesce_id": qid }
                        })).await;
                    } else {
                        handle_event(state, ev, data);
                    }
                } else if let Some(id) = val.get("id").and_then(Value::as_u64) {
                    if let Some(tx) = pending_confirm.remove(&id) {
                        if let Some(err) = val.get("error") {
                            let code = err.get("code").and_then(Value::as_str).unwrap_or("");
                            let msg = err.get("message").and_then(Value::as_str).unwrap_or("rpc error");
                            let mapped = match code {
                                "NOT_SUPPORTED" => RpcBridgeError::Offline,
                                "BUSY" => RpcBridgeError::Busy,
                                _ => RpcBridgeError::Rejected(format!("{code}: {msg}")),
                            };
                            let _ = tx.send(Err(mapped));
                        } else {
                            let _ = tx.send(Ok(()));
                        }
                    } else if let Some(tx) = pending_calls.remove(&id) {
                        if let Some(err) = val.get("error") {
                            let code = err.get("code").and_then(Value::as_str).unwrap_or("");
                            let msg = err.get("message").and_then(Value::as_str).unwrap_or("rpc error");
                            let mapped = match code {
                                "NOT_SUPPORTED" => RpcBridgeError::Offline,
                                "BUSY" => RpcBridgeError::Busy,
                                _ => RpcBridgeError::Rejected(format!("{code}: {msg}")),
                            };
                            let _ = tx.send(Err(mapped));
                        } else {
                            let res = val.get("result").cloned().unwrap_or(Value::Null);
                            if let Some(sg) = res.get("session_generation") {
                                session_gen = sg.clone();
                            }
                            let _ = tx.send(Ok(res));
                        }
                    }
                }
            }
            maybe_cmd = cmd_rx.recv() => {
                let Some(cmd) = maybe_cmd else { break; };
                match cmd {
                    OutboundCmd::ConfirmRequest {
                        confirm_id, kind, name, scopes, code, source, ttl_s, reply
                    } => {
                        let req_id = next_id;
                        next_id += 1;
                        let payload = json!({
                            "id": req_id,
                            "method": "web.confirm_request",
                            "params": {
                                "confirm_id": confirm_id,
                                "kind": kind,
                                "name": name,
                                "scopes": scopes,
                                "code": code,
                                "source": source,
                                "ttl_s": ttl_s
                            }
                        });
                        if send_json(&mut writer, &payload).await.is_ok() {
                            pending_confirm.insert(req_id, reply);
                        } else {
                            let _ = reply.send(Err(RpcBridgeError::Offline));
                            return Err("write confirm_request failed".to_string());
                        }
                    }
                    OutboundCmd::PairStop => {
                        if session_gen.is_object() {
                            let req_id = next_id;
                            next_id += 1;
                            let op = format!("webd-pair-{}", *op_seq);
                            *op_seq += 1;
                            let _ = send_json(&mut writer, &json!({
                                "id": req_id,
                                "method": "web.pair_stop",
                                "params": {
                                    "op_id": op,
                                    "session_generation": session_gen
                                }
                            })).await;
                        }
                    }
                    OutboundCmd::SetLease { ttl_s } => {
                        let req_id = next_id;
                        next_id += 1;
                        let _ = send_json(&mut writer, &json!({
                            "id": req_id,
                            "method": "web.lease",
                            "params": { "ttl_s": ttl_s }
                        })).await;
                    }
                    OutboundCmd::GenericCall {
                        method,
                        mut params,
                        mutating,
                        reply,
                    } => {
                        let req_id = next_id;
                        next_id += 1;
                        if mutating {
                            if !params.is_object() {
                                params = json!({});
                            }
                            if let Some(obj) = params.as_object_mut() {
                                let op = format!("webd-call-{}", *op_seq);
                                *op_seq += 1;
                                obj.insert("op_id".to_string(), Value::String(op));
                                if session_gen.is_object() {
                                    obj.insert("session_generation".to_string(), session_gen.clone());
                                }
                            }
                        }
                        let payload = json!({
                            "id": req_id,
                            "method": method,
                            "params": params
                        });
                        if send_json(&mut writer, &payload).await.is_ok() {
                            pending_calls.insert(req_id, reply);
                        } else {
                            let _ = reply.send(Err(RpcBridgeError::Offline));
                            return Err("write rpc call failed".to_string());
                        }
                    }
                }
            }
            _ = shutdown.changed() => {
                if *shutdown.borrow() { break; }
            }
        }
    }
    Ok(())
}

async fn send_json(
    writer: &mut tokio::net::unix::OwnedWriteHalf,
    val: &Value,
) -> Result<(), String> {
    let mut s = serde_json::to_string(val).map_err(|e| format!("encode: {e}"))?;
    s.push('\n');
    writer
        .write_all(s.as_bytes())
        .await
        .map_err(|e| format!("write: {e}"))
}

async fn read_until_id(
    reader: &mut BufReader<tokio::net::unix::OwnedReadHalf>,
    line: &mut String,
    want_id: u64,
    state: &Arc<AppState>,
) -> Result<Value, String> {
    loop {
        line.clear();
        let n = reader
            .read_line(line)
            .await
            .map_err(|e| format!("read: {e}"))?;
        if n == 0 {
            return Err("eof during handshake".to_string());
        }
        let val: Value =
            serde_json::from_str(line.trim_end()).map_err(|e| format!("json: {e}"))?;
        if val.get("id").and_then(Value::as_u64) == Some(want_id) {
            return Ok(val);
        }
        if let Some(ev) = val.get("event").and_then(Value::as_str) {
            handle_event(state, ev, val.get("data").unwrap_or(&Value::Null));
        }
    }
}

fn handle_event(state: &Arc<AppState>, ev: &str, data: &Value) {
    match ev {
        "web.changed" => apply_web_snapshot(state, data),
        "web.confirm_result" => {
            if let (Some(cid), Some(dec)) = (
                data.get("confirm_id").and_then(Value::as_str),
                data.get("decision").and_then(Value::as_str),
            ) {
                let mut auth = state.auth.lock().unwrap();
                auth.apply_device_confirm_result(cid, dec);
            }
        }
        "web.revoke_all" => {
            let reason = data
                .get("reason")
                .and_then(Value::as_str)
                .unwrap_or("device_ui");
            let mut auth = state.auth.lock().unwrap();
            auth.revoke_all(reason);
            drop(auth);
            state.sync_requests.lock().unwrap().forget_all();
        }
        "web.sync_request" => crate::sync_request::on_device_event(state, data),
        _ => {}
    }
}

fn apply_web_snapshot(state: &Arc<AppState>, data: &Value) {
    if let Some(hs) = data.get("high_security").and_then(Value::as_i64) {
        state
            .high_security
            .store(hs != 0, std::sync::atomic::Ordering::Relaxed);
    }
    if let Some(q) = data.get("quiescing").and_then(Value::as_i64) {
        state
            .storage_quiescing
            .store(q != 0, std::sync::atomic::Ordering::Relaxed);
    }
    let pair_active = data
        .get("pair_active")
        .and_then(Value::as_i64)
        .unwrap_or(0)
        != 0;
    let pair_code = data
        .get("pair_code")
        .and_then(Value::as_str)
        .unwrap_or("");
    let rem = data
        .get("pair_remaining_s")
        .and_then(Value::as_u64)
        .unwrap_or(0);
    let mut auth = state.auth.lock().unwrap();
    auth.sync_pairing_from_daemon(pair_active, pair_code, rem);
}
