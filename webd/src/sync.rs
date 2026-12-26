//! Sync planning (`POST /api/v1/sync/plan`), batch sync sessions (`sync/begin`..`commit`),
//! debounced single-file library scans, and `power_inhibit_mem` lease coordination (ADR-0103 D4/D5).

use std::collections::{HashMap, HashSet};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};

use crate::media::{
    MediaError, MediaService, RootKind, SPACE_RESERVE_BYTES, normalize_and_validate_segment,
    random_hex_id, sha256_file, unix_now,
};

pub const SYNC_IDLE_TIMEOUT: Duration = Duration::from_secs(300);
pub const SINGLE_FILE_SCAN_DEBOUNCE: Duration = Duration::from_secs(3);
pub const UPLOAD_LEASE_TTL_S: u32 = 180;
pub const SYNC_LEASE_TTL_S: u32 = 300;

#[derive(Debug, Deserialize)]
pub struct SyncManifestItem {
    /// Relative path inside root (e.g. `Artist/Album/01.flac`) or full virtual path (`/sd/...`).
    pub path: String,
    pub size: u64,
    #[serde(default)]
    pub sha256: Option<String>,
}

#[derive(Debug, Deserialize)]
pub struct SyncPlanRequest {
    #[serde(default = "default_root_sd")]
    pub root: String,
    pub files: Vec<SyncManifestItem>,
    #[serde(default)]
    pub include_extra: bool,
    #[serde(default)]
    pub verify_sha256: bool,
}

fn default_root_sd() -> String {
    "sd".to_string()
}

#[derive(Debug, Serialize)]
pub struct SyncPlanDiffItem {
    pub path: String,
    pub size: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub device_size: Option<u64>,
    pub reason: &'static str,
}

#[derive(Debug, Serialize)]
pub struct SyncPlanExtraItem {
    pub path: String,
    pub size: u64,
    pub mtime: u64,
}

#[derive(Debug, Serialize)]
pub struct SyncPlanSpace {
    pub required_bytes: u64,
    pub available_bytes: u64,
    pub reserve_bytes: u64,
    pub fits: bool,
}

#[derive(Debug, Serialize)]
pub struct SyncPlanResponse {
    pub root: &'static str,
    pub missing: Vec<SyncPlanDiffItem>,
    pub changed: Vec<SyncPlanDiffItem>,
    pub unchanged_count: usize,
    pub extra: Vec<SyncPlanExtraItem>,
    pub space: SyncPlanSpace,
}

/// Pure read-only comparison of a host manifest against the device's media root.
pub fn compute_sync_plan(
    media: &MediaService,
    req: &SyncPlanRequest,
) -> Result<SyncPlanResponse, MediaError> {
    let root = RootKind::parse(&req.root).ok_or_else(|| {
        MediaError::InvalidPath(format!(
            "invalid sync root '{}' (expected sd|internal)",
            req.root
        ))
    })?;
    let root_status = media.root_status(root);
    if !root_status.mounted {
        return Err(MediaError::NotFound(format!(
            "storage root '{}' is not mounted",
            root.name()
        )));
    }

    let device_files = media.walk_root_files(root)?;
    let mut dev_map: HashMap<String, (String, u64, u64, std::path::PathBuf)> =
        HashMap::with_capacity(device_files.len());
    for (rel, size, mtime, fs_path) in device_files {
        dev_map.insert(rel.to_lowercase(), (rel, size, mtime, fs_path));
    }

    let mut missing = Vec::new();
    let mut changed = Vec::new();
    let mut unchanged_count = 0usize;
    let mut required_bytes: u64 = 0;
    let mut seen_keys = HashSet::with_capacity(req.files.len());

    for item in &req.files {
        let rel = normalize_manifest_rel(root, &item.path)?;
        let key = rel.to_lowercase();
        seen_keys.insert(key.clone());
        let vpath = format!("{}/{rel}", root.prefix());

        match dev_map.get(&key) {
            None => {
                required_bytes = required_bytes.saturating_add(item.size);
                missing.push(SyncPlanDiffItem {
                    path: vpath,
                    size: item.size,
                    device_size: None,
                    reason: "missing",
                });
            }
            Some((_, dev_size, _, fs_path)) => {
                if *dev_size != item.size {
                    required_bytes =
                        required_bytes.saturating_add(item.size.saturating_sub(*dev_size));
                    changed.push(SyncPlanDiffItem {
                        path: vpath,
                        size: item.size,
                        device_size: Some(*dev_size),
                        reason: "size_mismatch",
                    });
                } else if req.verify_sha256
                    && let Some(ref want_sha) = item.sha256
                {
                    let dev_sha = sha256_file(fs_path)
                        .map_err(|e| MediaError::Io(format!("hash failed: {e}")))?;
                    if !dev_sha.eq_ignore_ascii_case(want_sha) {
                        changed.push(SyncPlanDiffItem {
                            path: vpath,
                            size: item.size,
                            device_size: Some(*dev_size),
                            reason: "sha256_mismatch",
                        });
                    } else {
                        unchanged_count += 1;
                    }
                } else {
                    unchanged_count += 1;
                }
            }
        }
    }

    let mut extra = Vec::new();
    if req.include_extra {
        for (key, (rel, size, mtime, _)) in &dev_map {
            if !seen_keys.contains(key) {
                extra.push(SyncPlanExtraItem {
                    path: format!("{}/{rel}", root.prefix()),
                    size: *size,
                    mtime: *mtime,
                });
            }
        }
        extra.sort_by(|a, b| a.path.cmp(&b.path));
    }

    let fits = root_status.available_bytes >= required_bytes.saturating_add(SPACE_RESERVE_BYTES);
    Ok(SyncPlanResponse {
        root: root.name(),
        missing,
        changed,
        unchanged_count,
        extra,
        space: SyncPlanSpace {
            required_bytes,
            available_bytes: root_status.available_bytes,
            reserve_bytes: SPACE_RESERVE_BYTES,
            fits,
        },
    })
}

fn normalize_manifest_rel(root: RootKind, raw: &str) -> Result<String, MediaError> {
    let trimmed = raw.trim();
    let stripped = trimmed
        .strip_prefix(root.prefix())
        .or_else(|| trimmed.strip_prefix(&root.prefix().to_ascii_uppercase()))
        .unwrap_or(trimmed)
        .trim_start_matches('/');
    if stripped.is_empty() || stripped.contains('\0') || stripped.contains('\\') {
        return Err(MediaError::InvalidPath(format!(
            "invalid manifest path '{raw}'"
        )));
    }
    let mut parts = Vec::new();
    for seg in stripped.split('/').filter(|s| !s.is_empty()) {
        parts.push(normalize_and_validate_segment(seg)?);
    }
    if parts.is_empty() {
        return Err(MediaError::InvalidPath("empty manifest path".to_string()));
    }
    Ok(parts.join("/"))
}

#[derive(Debug, Clone, Serialize)]
pub struct SyncSessionInfo {
    pub sync_id: String,
    pub root: &'static str,
    pub label: String,
    pub mutated_files: usize,
    pub started_at: u64,
    pub idle_timeout_s: u64,
}

#[derive(Debug, Clone)]
pub struct ActiveSyncSession {
    pub sync_id: String,
    pub owner_session_id: String,
    pub root: RootKind,
    pub label: String,
    pub mutated_files: usize,
    pub started_at: u64,
    pub last_activity: Instant,
}

impl ActiveSyncSession {
    pub fn info(&self) -> SyncSessionInfo {
        SyncSessionInfo {
            sync_id: self.sync_id.clone(),
            root: self.root.name(),
            label: self.label.clone(),
            mutated_files: self.mutated_files,
            started_at: self.started_at,
            idle_timeout_s: SYNC_IDLE_TIMEOUT.as_secs(),
        }
    }
}

#[derive(Debug)]
pub enum SyncError {
    Busy(String),
    NotFound,
    Forbidden,
    Media(MediaError),
}

impl From<MediaError> for SyncError {
    fn from(e: MediaError) -> Self {
        SyncError::Media(e)
    }
}

#[derive(Default)]
pub struct SyncCoordinator {
    active: Option<ActiveSyncSession>,
    pending_debounced_scan_at: Option<Instant>,
    lease_held: bool,
}

impl SyncCoordinator {
    pub fn begin(
        &mut self,
        owner_session_id: &str,
        root: RootKind,
        label: Option<&str>,
    ) -> Result<SyncSessionInfo, SyncError> {
        if let Some(ref cur) = self.active {
            if cur.last_activity.elapsed() <= SYNC_IDLE_TIMEOUT {
                return Err(SyncError::Busy(format!(
                    "sync session '{}' is already active",
                    cur.sync_id
                )));
            }
            self.active = None;
        }
        let sync_id = random_hex_id()?;
        let clean_label = label
            .unwrap_or("sync")
            .chars()
            .filter(|c| !c.is_control())
            .take(48)
            .collect::<String>();
        let sess = ActiveSyncSession {
            sync_id,
            owner_session_id: owner_session_id.to_string(),
            root,
            label: if clean_label.is_empty() {
                "sync".to_string()
            } else {
                clean_label
            },
            mutated_files: 0,
            started_at: unix_now(),
            last_activity: Instant::now(),
        };
        let info = sess.info();
        self.active = Some(sess);
        // Suppress any pending single-file debounced scan until commit.
        self.pending_debounced_scan_at = None;
        self.lease_held = true;
        Ok(info)
    }

    pub fn active_info(&self) -> Option<SyncSessionInfo> {
        self.active.as_ref().map(ActiveSyncSession::info)
    }

    pub fn validate_sync_id(
        &mut self,
        sync_id: &str,
        owner_session_id: &str,
    ) -> Result<(), SyncError> {
        let Some(ref mut sess) = self.active else {
            return Err(SyncError::NotFound);
        };
        if sess.sync_id != sync_id {
            return Err(SyncError::NotFound);
        }
        if sess.owner_session_id != owner_session_id {
            return Err(SyncError::Forbidden);
        }
        sess.last_activity = Instant::now();
        Ok(())
    }

    /// Record a completed file mutation (upload/put/move/delete/restore).
    /// Returns `true` if the mutation belonged to a batch sync session (suppressing per-file scan).
    pub fn record_mutation(&mut self, sync_id: Option<&str>, owner_session_id: &str) -> bool {
        if let Some(sid) = sync_id
            && let Some(ref mut sess) = self.active
            && sess.sync_id == sid
            && sess.owner_session_id == owner_session_id
        {
            sess.mutated_files += 1;
            sess.last_activity = Instant::now();
            return true;
        }
        if self.active.is_none() {
            self.pending_debounced_scan_at = Some(Instant::now() + SINGLE_FILE_SCAN_DEBOUNCE);
        }
        false
    }

    pub fn commit(
        &mut self,
        sync_id: &str,
        owner_session_id: &str,
    ) -> Result<SyncSessionInfo, SyncError> {
        let Some(ref sess) = self.active else {
            return Err(SyncError::NotFound);
        };
        if sess.sync_id != sync_id {
            return Err(SyncError::NotFound);
        }
        if sess.owner_session_id != owner_session_id {
            return Err(SyncError::Forbidden);
        }
        let info = sess.info();
        self.active = None;
        self.pending_debounced_scan_at = None;
        Ok(info)
    }

    pub fn cancel(
        &mut self,
        sync_id: &str,
        owner_session_id: &str,
    ) -> Result<SyncSessionInfo, SyncError> {
        self.commit(sync_id, owner_session_id)
    }

    pub fn mark_lease_held(&mut self, held: bool) {
        self.lease_held = held;
    }

    pub fn clear_for_quiesce(&mut self) {
        self.active = None;
        self.pending_debounced_scan_at = None;
        self.lease_held = false;
    }

    /// Periodic tick called by background janitor.
    /// Returns `(should_trigger_scan, should_release_lease)`.
    pub fn poll_maintenance(&mut self, active_uploads: usize) -> (bool, bool) {
        let now = Instant::now();
        let mut trigger_scan = false;

        if let Some(ref sess) = self.active
            && now.duration_since(sess.last_activity) > SYNC_IDLE_TIMEOUT
        {
            if sess.mutated_files > 0 {
                trigger_scan = true;
            }
            self.active = None;
        }

        if self.active.is_none()
            && active_uploads == 0
            && let Some(due) = self.pending_debounced_scan_at
            && now >= due
        {
            self.pending_debounced_scan_at = None;
            trigger_scan = true;
        }

        let release_lease = self.lease_held && self.active.is_none() && active_uploads == 0;
        if release_lease {
            self.lease_held = false;
        }
        (trigger_scan, release_lease)
    }
}
