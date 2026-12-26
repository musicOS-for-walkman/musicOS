//! Resumable chunked upload manager (ADR-0103 D4/D5).
//!
//! Guarantees:
//! - Concurrency cap (max 2 active uploads) to keep memory/CPU bounded on MT8590
//! - Owner session binding (another token/session cannot read/patch/complete an upload)
//! - Media identity binding (`st_dev` + root `st_ino`): SD swap or unmount invalidates
//!   the upload immediately rather than committing onto a different card
//! - Target-path commit lock held across the upload lifecycle
//! - Incremental streaming SHA-256 while writing chunks to `<root>/.musicos-tmp/<id>.part`
//! - Synchronous `abort_all_for_quiesce()` drops every open file descriptor before UMS/unmount

use std::collections::HashMap;
use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use serde::Serialize;
use sha2::{Digest, Sha256};

use crate::media::{
    MediaError, MediaIdentity, MediaService, ResolvedPath, RootKind, TargetLockGuard, hex_encode,
    random_hex_id,
};

pub const MAX_CONCURRENT_UPLOADS: usize = 2;
pub const RECOMMENDED_CHUNK_BYTES: usize = 256 * 1024;
pub const UPLOAD_IDLE_TIMEOUT: Duration = Duration::from_secs(600);

#[derive(Debug, Clone, Serialize)]
pub struct UploadInfo {
    pub upload_id: String,
    pub path: String,
    pub offset: u64,
    pub size: u64,
    pub chunk_size: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sync_id: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
pub struct UploadCompleteResult {
    pub path: String,
    pub size: u64,
    pub sha256: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sync_id: Option<String>,
}

#[derive(Debug)]
pub enum UploadError {
    Media(MediaError),
    NotFound,
    Forbidden(String),
    TooManyConcurrent,
    OffsetMismatch { expected: u64, got: u64 },
    BadRequest(String),
    StorageChanged,
}

impl From<MediaError> for UploadError {
    fn from(e: MediaError) -> Self {
        UploadError::Media(e)
    }
}

struct UploadSession {
    upload_id: String,
    owner_session_id: String,
    resolved: ResolvedPath,
    media_id: MediaIdentity,
    temp_path: PathBuf,
    file: File,
    expected_size: u64,
    expected_sha256: Option<String>,
    overwrite: bool,
    sync_id: Option<String>,
    offset: u64,
    hasher: Sha256,
    last_activity: Instant,
    _target_lock: TargetLockGuard,
}

impl UploadSession {
    fn info(&self) -> UploadInfo {
        UploadInfo {
            upload_id: self.upload_id.clone(),
            path: self.resolved.virtual_path.clone(),
            offset: self.offset,
            size: self.expected_size,
            chunk_size: RECOMMENDED_CHUNK_BYTES,
            sync_id: self.sync_id.clone(),
        }
    }
}

#[derive(Default)]
pub struct UploadManager {
    sessions: HashMap<String, UploadSession>,
}

impl UploadManager {
    pub fn active_count(&self) -> usize {
        self.sessions.len()
    }

    pub fn create(
        &mut self,
        media: &MediaService,
        owner_session_id: &str,
        raw_path: &str,
        expected_size: u64,
        expected_sha256: Option<String>,
        overwrite: bool,
        sync_id: Option<String>,
    ) -> Result<UploadInfo, UploadError> {
        self.prune_expired();
        if self.sessions.len() >= MAX_CONCURRENT_UPLOADS {
            return Err(UploadError::TooManyConcurrent);
        }
        if let Some(ref sha) = expected_sha256 {
            if sha.len() != 64 || !sha.bytes().all(|b| b.is_ascii_hexdigit()) {
                return Err(UploadError::BadRequest(
                    "sha256 must be a 64-character hex string".to_string(),
                ));
            }
        }

        let resolved = media.resolve(raw_path)?;
        let media_id = media.ensure_writable_and_space(resolved.root, expected_size)?;
        let target_lock = media.try_lock_target(&resolved.virtual_path)?;
        media.preflight_target_write(&resolved, overwrite, expected_sha256.as_deref())?;

        let upload_id = random_hex_id()?;
        let temp_path = media.make_temp_path(resolved.root, &upload_id)?;
        let file = OpenOptions::new()
            .create_new(true)
            .write(true)
            .open(&temp_path)
            .map_err(|e| MediaError::Io(format!("create upload temp failed: {e}")))?;

        let sess = UploadSession {
            upload_id: upload_id.clone(),
            owner_session_id: owner_session_id.to_string(),
            resolved,
            media_id,
            temp_path,
            file,
            expected_size,
            expected_sha256: expected_sha256.map(|s| s.to_ascii_lowercase()),
            overwrite,
            sync_id,
            offset: 0,
            hasher: Sha256::new(),
            last_activity: Instant::now(),
            _target_lock: target_lock,
        };
        let info = sess.info();
        self.sessions.insert(upload_id, sess);
        Ok(info)
    }

    pub fn get(
        &mut self,
        media: &MediaService,
        upload_id: &str,
        owner_session_id: &str,
    ) -> Result<UploadInfo, UploadError> {
        self.prune_expired();
        let sess = self.sessions.get(upload_id).ok_or(UploadError::NotFound)?;
        if sess.owner_session_id != owner_session_id {
            return Err(UploadError::Forbidden(
                "upload belongs to another session".to_string(),
            ));
        }
        if !media_identity_matches(media, sess.resolved.root, sess.media_id) {
            self.drop_session(upload_id);
            return Err(UploadError::StorageChanged);
        }
        Ok(sess.info())
    }

    pub fn append_chunk(
        &mut self,
        media: &MediaService,
        upload_id: &str,
        owner_session_id: &str,
        offset: u64,
        chunk: &[u8],
    ) -> Result<UploadInfo, UploadError> {
        self.prune_expired();
        {
            let sess = self.sessions.get(upload_id).ok_or(UploadError::NotFound)?;
            if sess.owner_session_id != owner_session_id {
                return Err(UploadError::Forbidden(
                    "upload belongs to another session".to_string(),
                ));
            }
            if !media_identity_matches(media, sess.resolved.root, sess.media_id) {
                self.drop_session(upload_id);
                return Err(UploadError::StorageChanged);
            }
            if offset != sess.offset {
                return Err(UploadError::OffsetMismatch {
                    expected: sess.offset,
                    got: offset,
                });
            }
            let next_off = sess
                .offset
                .checked_add(chunk.len() as u64)
                .ok_or_else(|| UploadError::BadRequest("offset overflow".to_string()))?;
            if next_off > sess.expected_size {
                return Err(UploadError::BadRequest(format!(
                    "chunk exceeds declared upload size ({next_off} > {})",
                    sess.expected_size
                )));
            }
        }

        let sess = self.sessions.get_mut(upload_id).ok_or(UploadError::NotFound)?;
        if !chunk.is_empty() {
            sess.file
                .write_all(chunk)
                .map_err(|e| MediaError::Io(format!("chunk write failed: {e}")))?;
            sess.hasher.update(chunk);
            sess.offset += chunk.len() as u64;
        }
        sess.last_activity = Instant::now();
        Ok(sess.info())
    }

    pub fn complete(
        &mut self,
        media: &MediaService,
        upload_id: &str,
        owner_session_id: &str,
    ) -> Result<UploadCompleteResult, UploadError> {
        self.prune_expired();
        {
            let sess = self.sessions.get(upload_id).ok_or(UploadError::NotFound)?;
            if sess.owner_session_id != owner_session_id {
                return Err(UploadError::Forbidden(
                    "upload belongs to another session".to_string(),
                ));
            }
            if !media_identity_matches(media, sess.resolved.root, sess.media_id) {
                self.drop_session(upload_id);
                return Err(UploadError::StorageChanged);
            }
            if sess.offset != sess.expected_size {
                return Err(UploadError::BadRequest(format!(
                    "upload incomplete: received {} of {} bytes",
                    sess.offset, sess.expected_size
                )));
            }
        }

        let sess = self.sessions.remove(upload_id).ok_or(UploadError::NotFound)?;
        let UploadSession {
            resolved,
            temp_path,
            file,
            expected_size,
            expected_sha256,
            overwrite,
            sync_id,
            hasher,
            _target_lock,
            ..
        } = sess;

        // Flush and close the temp FD before atomic rename.
        if let Err(e) = file.sync_all() {
            drop(file);
            let _ = fs::remove_file(&temp_path);
            return Err(MediaError::Io(format!("fsync failed: {e}")).into());
        }
        drop(file);

        let actual_sha = hex_encode(&hasher.finalize());
        if let Some(ref want) = expected_sha256
            && !actual_sha.eq_ignore_ascii_case(want)
        {
            let _ = fs::remove_file(&temp_path);
            return Err(MediaError::ChecksumMismatch {
                expected: want.clone(),
                actual: actual_sha,
            }
            .into());
        }

        if let Err(e) = media.commit_temp_file(&temp_path, &resolved, overwrite, &actual_sha) {
            let _ = fs::remove_file(&temp_path);
            return Err(e.into());
        }

        Ok(UploadCompleteResult {
            path: resolved.virtual_path,
            size: expected_size,
            sha256: actual_sha,
            sync_id,
        })
    }

    pub fn cancel(
        &mut self,
        upload_id: &str,
        owner_session_id: &str,
    ) -> Result<(), UploadError> {
        let sess = self.sessions.get(upload_id).ok_or(UploadError::NotFound)?;
        if sess.owner_session_id != owner_session_id {
            return Err(UploadError::Forbidden(
                "upload belongs to another session".to_string(),
            ));
        }
        self.drop_session(upload_id);
        Ok(())
    }

    /// Drop every active upload FD immediately before UMS / SD unmount (ADR-0103 D5).
    pub fn abort_all_for_quiesce(&mut self) -> usize {
        let ids: Vec<String> = self.sessions.keys().cloned().collect();
        let n = ids.len();
        for id in ids {
            self.drop_session(&id);
        }
        n
    }

    pub fn prune_expired(&mut self) -> usize {
        let now = Instant::now();
        let stale: Vec<String> = self
            .sessions
            .iter()
            .filter(|(_, s)| now.duration_since(s.last_activity) > UPLOAD_IDLE_TIMEOUT)
            .map(|(k, _)| k.clone())
            .collect();
        let n = stale.len();
        for id in stale {
            self.drop_session(&id);
        }
        n
    }

    fn drop_session(&mut self, upload_id: &str) {
        if let Some(sess) = self.sessions.remove(upload_id) {
            let temp_path = sess.temp_path.clone();
            drop(sess);
            let _ = fs::remove_file(&temp_path);
        }
    }
}

fn media_identity_matches(media: &MediaService, root: RootKind, want: MediaIdentity) -> bool {
    media
        .media_identity(root)
        .map(|cur| cur == want)
        .unwrap_or(false)
}

/// Parse `Content-Range: bytes <start>-<end>/<total>` or `Upload-Offset: <n>` header.
pub fn parse_chunk_offset(
    upload_offset: Option<&str>,
    content_range: Option<&str>,
    chunk_len: u64,
) -> Result<u64, UploadError> {
    if let Some(off_s) = upload_offset {
        return off_s
            .trim()
            .parse::<u64>()
            .map_err(|_| UploadError::BadRequest("invalid Upload-Offset header".to_string()));
    }
    if let Some(cr) = content_range {
        let rest = cr
            .trim()
            .strip_prefix("bytes ")
            .ok_or_else(|| UploadError::BadRequest("invalid Content-Range prefix".to_string()))?;
        let (range_part, _total) = rest
            .split_once('/')
            .ok_or_else(|| UploadError::BadRequest("invalid Content-Range format".to_string()))?;
        let (start_s, end_s) = range_part
            .split_once('-')
            .ok_or_else(|| UploadError::BadRequest("invalid Content-Range bounds".to_string()))?;
        let start: u64 = start_s
            .trim()
            .parse()
            .map_err(|_| UploadError::BadRequest("invalid Content-Range start".to_string()))?;
        let end: u64 = end_s
            .trim()
            .parse()
            .map_err(|_| UploadError::BadRequest("invalid Content-Range end".to_string()))?;
        if chunk_len > 0 && end.saturating_sub(start).saturating_add(1) != chunk_len {
            return Err(UploadError::BadRequest(
                "Content-Range length does not match body size".to_string(),
            ));
        }
        return Ok(start);
    }
    Err(UploadError::BadRequest(
        "Upload-Offset or Content-Range header is required".to_string(),
    ))
}
