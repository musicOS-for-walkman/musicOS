//! Minimal NDJSON `AF_UNIX` control-plane client for `musicosd` (`core.sock`).
//!
//! P0 verifies non-blocking `UnixStream` connectivity and framing; P1 will
//! switch to the dedicated `SO_PEERCRED`-verified `webd` RPC role.

use std::path::Path;

use serde_json::{Value, json};
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::net::UnixStream;

pub struct RpcClient {
    reader: BufReader<tokio::net::unix::OwnedReadHalf>,
    writer: tokio::net::unix::OwnedWriteHalf,
    next_id: u64,
}

impl RpcClient {
    pub async fn connect(path: &Path) -> Result<Self, String> {
        let stream = UnixStream::connect(path)
            .await
            .map_err(|e| format!("connect {}: {e}", path.display()))?;
        let (r, w) = stream.into_split();
        Ok(Self {
            reader: BufReader::new(r),
            writer: w,
            next_id: 1,
        })
    }

    pub async fn call(&mut self, method: &str, params: Value) -> Result<Value, String> {
        let id = self.next_id;
        self.next_id += 1;
        let req = json!({
            "id": id,
            "method": method,
            "params": params,
        });
        let mut line = serde_json::to_string(&req).map_err(|e| format!("encode rpc: {e}"))?;
        line.push('\n');
        self.writer
            .write_all(line.as_bytes())
            .await
            .map_err(|e| format!("write rpc {method}: {e}"))?;

        let mut resp_line = String::new();
        loop {
            resp_line.clear();
            let n = self
                .reader
                .read_line(&mut resp_line)
                .await
                .map_err(|e| format!("read rpc {method}: {e}"))?;
            if n == 0 {
                return Err(format!("eof waiting for rpc {method}"));
            }
            let val: Value = serde_json::from_str(resp_line.trim_end())
                .map_err(|e| format!("parse rpc response: {e}"))?;
            // Skip asynchronous event frames while waiting for our request id.
            if val.get("id").and_then(Value::as_u64) == Some(id) {
                return Ok(val);
            }
        }
    }

    pub async fn hello_observer(&mut self) -> Result<Value, String> {
        self.call(
            "session.hello",
            json!({
                "protocol_version": 2,
                "client": "musicos-webd",
                "role": "observer",
                "subscribe": [],
            }),
        )
        .await
    }

    pub async fn ping(&mut self) -> Result<Value, String> {
        self.call("session.ping", json!({})).await
    }
}
