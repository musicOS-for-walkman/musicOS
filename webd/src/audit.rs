//! Rotating JSONL audit log for `musicos-webd` (ADR-0103 D3).
//!
//! Records auth, pairing, confirmation, and revocation events in
//! `<data_dir>/audit.jsonl` (0600). Never writes secrets, tokens, or OTPs.

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

use serde::Serialize;

const MAX_AUDIT_BYTES: u64 = 256 * 1024;

#[derive(Debug, Clone)]
pub struct AuditLog {
    path: PathBuf,
}

#[derive(Serialize)]
struct AuditRecord<'a> {
    ts: u64,
    event: &'a str,
    #[serde(skip_serializing_if = "Option::is_none")]
    session_id: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    label: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    scopes: Option<&'a [String]>,
    result: &'a str,
    #[serde(skip_serializing_if = "Option::is_none")]
    detail: Option<&'a str>,
}

impl AuditLog {
    pub fn new(data_dir: PathBuf) -> Self {
        let _ = fs::create_dir_all(&data_dir);
        Self {
            path: data_dir.join("audit.jsonl"),
        }
    }

    pub fn record(
        &self,
        event: &str,
        session_id: Option<&str>,
        label: Option<&str>,
        scopes: Option<&[String]>,
        result: &str,
        detail: Option<&str>,
    ) {
        if let Ok(meta) = fs::metadata(&self.path)
            && meta.len() >= MAX_AUDIT_BYTES
        {
            let rotated = self.path.with_extension("jsonl.1");
            let _ = fs::rename(&self.path, rotated);
        }

        let ts = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let rec = AuditRecord {
            ts,
            event,
            session_id,
            label,
            scopes,
            result,
            detail,
        };
        let Ok(mut line) = serde_json::to_string(&rec) else {
            return;
        };
        line.push('\n');

        let open_res = OpenOptions::new()
            .create(true)
            .append(true)
            .mode(0o600)
            .open(&self.path);
        if let Ok(mut f) = open_res {
            let _ = f.write_all(line.as_bytes());
        }
    }
}
