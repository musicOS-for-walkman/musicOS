//! Whitelisted media root access, path/symlink/NFC/exFAT guard, target commit locks,
//! streaming file I/O, and same-volume Trash recycling (ADR-0103 D1/D4/D5).
//!
//! All file/directory operations go through `MediaService`, which enforces:
//! - Only two whitelisted roots: `/sd` (`cfg.sd_root`) and `/internal` (`cfg.internal_root`)
//! - Unicode NFC normalization (Kana dakuten/handakuten, Hangul LV/LVT, Latin combining marks)
//! - Rejection of `..`, backslashes, control chars, VFAT/exFAT illegal chars & DOS reserved names
//! - Component-by-component `lstat` (`symlink_metadata`) symlink escape rejection
//! - Case-insensitive sibling collision checks (VFAT/exFAT consistency even on ext4 host tests)
//! - Process-local target-path mutex locks to uphold no-overwrite semantics on Linux 3.10
//!   (where `renameat2(RENAME_NOREPLACE)` is absent and VFAT/exFAT lack hard links)
//! - Pre-flight `statvfs` space checks with safety reserve (`507 disk_full`)
//! - Same-volume Trash recycling under `<root>/.musicos-trash/` (hidden from `musicosd` scanner)

use std::collections::HashSet;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub const TMP_DIR_NAME: &str = ".musicos-tmp";
pub const TRASH_DIR_NAME: &str = ".musicos-trash";
/// Reserve at least 8 MiB free so FAT/exFAT metadata updates and OS logs never starve.
pub const SPACE_RESERVE_BYTES: u64 = 8 * 1024 * 1024;
/// Maximum size accepted by single-shot `PUT /api/v1/files/{*path}` (32 MiB; larger files use `/uploads`).
pub const MAX_SINGLE_PUT_BYTES: u64 = 32 * 1024 * 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum RootKind {
    Sd,
    Internal,
}

impl RootKind {
    pub fn prefix(self) -> &'static str {
        match self {
            RootKind::Sd => "/sd",
            RootKind::Internal => "/internal",
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            RootKind::Sd => "sd",
            RootKind::Internal => "internal",
        }
    }

    pub fn parse(s: &str) -> Option<Self> {
        match s.to_ascii_lowercase().as_str() {
            "sd" => Some(RootKind::Sd),
            "internal" => Some(RootKind::Internal),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MediaIdentity {
    pub dev: u64,
    pub ino: u64,
}

#[derive(Debug, Clone, Serialize)]
pub struct RootStatus {
    pub name: &'static str,
    pub virtual_path: &'static str,
    pub fs_path: String,
    pub mounted: bool,
    pub writable: bool,
    pub total_bytes: u64,
    pub used_bytes: u64,
    pub available_bytes: u64,
}

#[derive(Debug, Clone)]
pub struct ResolvedPath {
    pub root: RootKind,
    pub root_fs: PathBuf,
    /// Normalized relative components inside the root (empty means root itself).
    pub components: Vec<String>,
    /// Canonical virtual path, e.g. `/sd/Artist/Album/01.flac` or `/sd`.
    pub virtual_path: String,
    /// Resolved filesystem path under `root_fs`.
    pub fs_path: PathBuf,
}

#[derive(Debug, Clone, Serialize)]
pub struct DirEntryItem {
    pub name: String,
    pub path: String,
    pub kind: &'static str,
    pub size: u64,
    pub mtime: u64,
}

#[derive(Debug, Clone, Serialize)]
pub struct FileMeta {
    pub path: String,
    pub name: String,
    pub kind: &'static str,
    pub size: u64,
    pub mtime: u64,
    pub etag: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct TrashEntry {
    pub id: String,
    pub root: RootKind,
    pub original_path: String,
    pub name: String,
    pub kind: String,
    pub size: u64,
    pub deleted_at: u64,
}

#[derive(Debug)]
pub enum MediaError {
    InvalidPath(String),
    NotFound(String),
    ReadOnly(String),
    Conflict {
        code: &'static str,
        message: String,
        existing_path: Option<String>,
    },
    DiskFull {
        required: u64,
        available: u64,
    },
    ChecksumMismatch {
        expected: String,
        actual: String,
    },
    TooLarge(String),
    Io(String),
}

impl MediaError {
    pub fn conflict(msg: impl Into<String>) -> Self {
        Self::Conflict {
            code: "conflict",
            message: msg.into(),
            existing_path: None,
        }
    }

    pub fn duplicate(existing_path: String) -> Self {
        Self::Conflict {
            code: "duplicate",
            message: "identical file already exists at destination".to_string(),
            existing_path: Some(existing_path),
        }
    }
}

/// RAII guard for per-target-path commit lock (compensates for missing Linux 3.10 `renameat2`).
pub struct TargetLockGuard {
    locks: Arc<Mutex<HashSet<String>>>,
    key: String,
}

impl Drop for TargetLockGuard {
    fn drop(&mut self) {
        if let Ok(mut set) = self.locks.lock() {
            set.remove(&self.key);
        }
    }
}

pub struct MediaService {
    sd_root: PathBuf,
    internal_root: PathBuf,
    target_locks: Arc<Mutex<HashSet<String>>>,
}

impl MediaService {
    pub fn new(internal_root: PathBuf, sd_root: PathBuf) -> Self {
        Self {
            sd_root,
            internal_root,
            target_locks: Arc::new(Mutex::new(HashSet::new())),
        }
    }

    pub fn root_path(&self, kind: RootKind) -> &Path {
        match kind {
            RootKind::Sd => &self.sd_root,
            RootKind::Internal => &self.internal_root,
        }
    }

    /// Clean leftover temp files under `<root>/.musicos-tmp/` on startup (ADR-0103 D4).
    pub fn cleanup_startup_temps(&self) {
        for kind in [RootKind::Sd, RootKind::Internal] {
            let tmp_dir = self.root_path(kind).join(TMP_DIR_NAME);
            if let Ok(entries) = fs::read_dir(&tmp_dir) {
                for entry in entries.flatten() {
                    let p = entry.path();
                    if p.is_file() {
                        let _ = fs::remove_file(&p);
                    }
                }
            }
        }
    }

    /// Acquire a process-local exclusive lock for a canonical lowercase virtual target path.
    pub fn try_lock_target(&self, virtual_path: &str) -> Result<TargetLockGuard, MediaError> {
        let key = virtual_path.to_lowercase();
        let mut set = self.target_locks.lock().unwrap();
        if !set.insert(key.clone()) {
            return Err(MediaError::Conflict {
                code: "upload_exists",
                message: "another write operation is already active for this path".to_string(),
                existing_path: None,
            });
        }
        Ok(TargetLockGuard {
            locks: Arc::clone(&self.target_locks),
            key,
        })
    }

    pub fn media_identity(&self, kind: RootKind) -> Result<MediaIdentity, MediaError> {
        let p = self.root_path(kind);
        let meta = fs::metadata(p).map_err(|e| {
            MediaError::NotFound(format!("storage root '{}' unavailable: {e}", kind.name()))
        })?;
        if !meta.is_dir() {
            return Err(MediaError::NotFound(format!(
                "storage root '{}' is not a directory",
                kind.name()
            )));
        }
        Ok(MediaIdentity {
            dev: meta.dev(),
            ino: meta.ino(),
        })
    }

    pub fn root_status(&self, kind: RootKind) -> RootStatus {
        let p = self.root_path(kind);
        let mounted = fs::metadata(p).map(|m| m.is_dir()).unwrap_or(false);
        let writable = mounted && is_dir_writable(p);
        let (total_bytes, available_bytes) = if mounted {
            statvfs_space(p).unwrap_or((0, 0))
        } else {
            (0, 0)
        };
        let used_bytes = total_bytes.saturating_sub(available_bytes);
        RootStatus {
            name: kind.name(),
            virtual_path: kind.prefix(),
            fs_path: p.display().to_string(),
            mounted,
            writable,
            total_bytes,
            used_bytes,
            available_bytes,
        }
    }

    pub fn ensure_writable_and_space(
        &self,
        kind: RootKind,
        required_bytes: u64,
    ) -> Result<MediaIdentity, MediaError> {
        let id = self.media_identity(kind)?;
        let root = self.root_path(kind);
        if !is_dir_writable(root) {
            return Err(MediaError::ReadOnly(format!(
                "storage root '{}' is read-only",
                kind.name()
            )));
        }
        let (_, avail) = statvfs_space(root).map_err(|e| MediaError::Io(e.to_string()))?;
        let needed = required_bytes.saturating_add(SPACE_RESERVE_BYTES);
        if avail < needed {
            return Err(MediaError::DiskFull {
                required: needed,
                available: avail,
            });
        }
        Ok(id)
    }

    /// Resolve a user-supplied virtual path (`/sd/...` or `/internal/...`) with full validation.
    pub fn resolve(&self, raw: &str) -> Result<ResolvedPath, MediaError> {
        let trimmed = raw.trim();
        if trimmed.is_empty() || trimmed.contains('\0') || trimmed.contains('\\') {
            return Err(MediaError::InvalidPath("empty or malformed path".to_string()));
        }
        let stripped = trimmed.trim_start_matches('/');
        if stripped.is_empty() {
            return Err(MediaError::InvalidPath(
                "specify /sd/... or /internal/...".to_string(),
            ));
        }

        let mut raw_parts = stripped.split('/').filter(|s| !s.is_empty());
        let first = raw_parts
            .next()
            .ok_or_else(|| MediaError::InvalidPath("missing storage root".to_string()))?;

        let (root, skip_music_alias) = match first.to_ascii_lowercase().as_str() {
            "sd" => (RootKind::Sd, true),
            "internal" => (RootKind::Internal, true),
            _ => {
                return Err(MediaError::InvalidPath(format!(
                    "root '{first}' is outside media whitelist (use /sd or /internal)"
                )));
            }
        };

        let mut components = Vec::new();
        let mut is_first_sub = true;
        for seg in raw_parts {
            if is_first_sub
                && skip_music_alias
                && (seg.eq_ignore_ascii_case("music") && trimmed.starts_with("/SD/"))
            {
                // Compatibility alias for legacy `/SD/Music/...` docs.
                is_first_sub = false;
                continue;
            }
            is_first_sub = false;
            let norm = normalize_and_validate_segment(seg)?;
            components.push(norm);
        }

        let root_fs = self.root_path(root).to_path_buf();
        // Verify root exists and is not a symlink itself.
        let root_meta = fs::symlink_metadata(&root_fs).map_err(|e| {
            MediaError::NotFound(format!("storage root '{}' not mounted: {e}", root.name()))
        })?;
        if root_meta.file_type().is_symlink() || !root_meta.is_dir() {
            return Err(MediaError::InvalidPath(format!(
                "storage root '{}' is invalid",
                root.name()
            )));
        }

        // Walk existing prefix components with `lstat` to reject any symlink traversal.
        let mut cur = root_fs.clone();
        for comp in &components {
            cur.push(comp);
            match fs::symlink_metadata(&cur) {
                Ok(m) => {
                    if m.file_type().is_symlink() {
                        return Err(MediaError::InvalidPath(
                            "symlink traversal is forbidden".to_string(),
                        ));
                    }
                }
                Err(e) if e.kind() == io::ErrorKind::NotFound => {
                    // Remaining components do not exist yet (valid for write/mkdir).
                    // Still continue building `cur`.
                }
                Err(e) => {
                    return Err(MediaError::Io(format!("stat failed: {e}")));
                }
            }
        }

        let virtual_path = if components.is_empty() {
            root.prefix().to_string()
        } else {
            format!("{}/{}", root.prefix(), components.join("/"))
        };

        Ok(ResolvedPath {
            root,
            root_fs,
            components,
            virtual_path,
            fs_path: cur,
        })
    }

    /// Map a real daemon filesystem path (e.g., `/contents_ext/MUSIC/a.flac`) back to a virtual path.
    pub fn fs_to_virtual(&self, fs_path: &str) -> Option<String> {
        let p = Path::new(fs_path);
        for kind in [RootKind::Sd, RootKind::Internal] {
            let root = self.root_path(kind);
            if let Ok(rel) = p.strip_prefix(root) {
                let s = rel.to_string_lossy();
                if s.is_empty() {
                    return Some(kind.prefix().to_string());
                }
                return Some(format!("{}/{}", kind.prefix(), s));
            }
        }
        None
    }

    /// List root directory `/` or a directory under `/sd` / `/internal`.
    pub fn list_dir(
        &self,
        raw_path: Option<&str>,
        offset: usize,
        limit: usize,
    ) -> Result<(String, Vec<DirEntryItem>, usize), MediaError> {
        let trimmed = raw_path.unwrap_or("/").trim();
        if trimmed.is_empty() || trimmed == "/" {
            let mut items = Vec::new();
            for kind in [RootKind::Sd, RootKind::Internal] {
                let st = self.root_status(kind);
                if st.mounted {
                    items.push(DirEntryItem {
                        name: kind.name().to_string(),
                        path: kind.prefix().to_string(),
                        kind: "dir",
                        size: 0,
                        mtime: 0,
                    });
                }
            }
            let total = items.len();
            let page = items.into_iter().skip(offset).take(limit).collect();
            return Ok(("/".to_string(), page, total));
        }

        let resolved = self.resolve(trimmed)?;
        let meta = fs::symlink_metadata(&resolved.fs_path)
            .map_err(|_| MediaError::NotFound("directory not found".to_string()))?;
        if meta.file_type().is_symlink() {
            return Err(MediaError::InvalidPath("symlink forbidden".to_string()));
        }
        if !meta.is_dir() {
            return Err(MediaError::InvalidPath("path is not a directory".to_string()));
        }

        let mut items = Vec::new();
        let rd = fs::read_dir(&resolved.fs_path)
            .map_err(|e| MediaError::Io(format!("read_dir failed: {e}")))?;
        for entry in rd.flatten() {
            let name = entry.file_name().to_string_lossy().into_owned();
            if name == TMP_DIR_NAME || name == TRASH_DIR_NAME || name.starts_with('.') {
                continue;
            }
            let Ok(m) = fs::symlink_metadata(entry.path()) else {
                continue;
            };
            if m.file_type().is_symlink() {
                continue;
            }
            let kind = if m.is_dir() { "dir" } else { "file" };
            let child_vpath = if resolved.virtual_path == "/" {
                format!("/{name}")
            } else {
                format!("{}/{name}", resolved.virtual_path)
            };
            items.push(DirEntryItem {
                name,
                path: child_vpath,
                kind,
                size: if m.is_file() { m.len() } else { 0 },
                mtime: m.mtime().max(0) as u64,
            });
        }
        items.sort_by(|a, b| {
            let ad = a.kind != "dir";
            let bd = b.kind != "dir";
            ad.cmp(&bd)
                .then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase()))
        });
        let total = items.len();
        let page = items.into_iter().skip(offset).take(limit).collect();
        Ok((resolved.virtual_path, page, total))
    }

    pub fn stat(&self, raw_path: &str) -> Result<(ResolvedPath, FileMeta), MediaError> {
        let resolved = self.resolve(raw_path)?;
        let meta = fs::symlink_metadata(&resolved.fs_path)
            .map_err(|_| MediaError::NotFound("file not found".to_string()))?;
        if meta.file_type().is_symlink() {
            return Err(MediaError::InvalidPath("symlink forbidden".to_string()));
        }
        let mtime = meta.mtime().max(0) as u64;
        let size = if meta.is_file() { meta.len() } else { 0 };
        let name = resolved
            .components
            .last()
            .cloned()
            .unwrap_or_else(|| resolved.root.name().to_string());
        let fm = FileMeta {
            path: resolved.virtual_path.clone(),
            name,
            kind: if meta.is_dir() { "dir" } else { "file" },
            size,
            mtime,
            etag: format!("\"{size:x}-{mtime:x}\""),
        };
        Ok((resolved, fm))
    }

    /// Open a regular file for reading with `O_NOFOLLOW`.
    pub fn open_for_read(&self, raw_path: &str) -> Result<(File, FileMeta), MediaError> {
        let (resolved, fm) = self.stat(raw_path)?;
        if fm.kind != "file" {
            return Err(MediaError::InvalidPath("cannot download a directory".to_string()));
        }
        let file = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW)
            .open(&resolved.fs_path)
            .map_err(|e| {
                if e.raw_os_error() == Some(libc::ELOOP) {
                    MediaError::InvalidPath("symlink forbidden".to_string())
                } else if e.kind() == io::ErrorKind::NotFound {
                    MediaError::NotFound("file not found".to_string())
                } else {
                    MediaError::Io(format!("open failed: {e}"))
                }
            })?;
        Ok((file, fm))
    }

    /// Ensure parent directories exist under a writable root (with case-conflict checks).
    pub fn ensure_parent_dirs(&self, resolved: &ResolvedPath) -> Result<PathBuf, MediaError> {
        if resolved.components.is_empty() {
            return Err(MediaError::InvalidPath(
                "cannot target storage root directly".to_string(),
            ));
        }
        let mut cur = resolved.root_fs.clone();
        for comp in &resolved.components[..resolved.components.len() - 1] {
            let next = cur.join(comp);
            match fs::symlink_metadata(&next) {
                Ok(m) => {
                    if m.file_type().is_symlink() {
                        return Err(MediaError::InvalidPath("symlink forbidden".to_string()));
                    }
                    if !m.is_dir() {
                        return Err(MediaError::conflict(format!(
                            "parent '{comp}' exists as a file"
                        )));
                    }
                }
                Err(e) if e.kind() == io::ErrorKind::NotFound => {
                    check_case_conflict(&cur, comp)?;
                    fs::create_dir(&next)
                        .map_err(|ce| MediaError::Io(format!("create_dir failed: {ce}")))?;
                }
                Err(e) => return Err(MediaError::Io(format!("stat failed: {e}"))),
            }
            cur = next;
        }
        Ok(cur)
    }

    pub fn mkdir(&self, raw_path: &str) -> Result<String, MediaError> {
        let resolved = self.resolve(raw_path)?;
        if resolved.components.is_empty() {
            return Err(MediaError::InvalidPath(
                "cannot create storage root".to_string(),
            ));
        }
        let _id = self.ensure_writable_and_space(resolved.root, 0)?;
        let parent = self.ensure_parent_dirs(&resolved)?;
        let leaf = resolved.components.last().unwrap();
        if resolved.fs_path.exists() {
            let m = fs::symlink_metadata(&resolved.fs_path)
                .map_err(|e| MediaError::Io(e.to_string()))?;
            if m.is_dir() {
                return Ok(resolved.virtual_path);
            }
            return Err(MediaError::conflict("a file exists at this path"));
        }
        check_case_conflict(&parent, leaf)?;
        fs::create_dir(&resolved.fs_path)
            .map_err(|e| MediaError::Io(format!("mkdir failed: {e}")))?;
        Ok(resolved.virtual_path)
    }

    /// Ensure `<root>/.musicos-tmp` exists and return a fresh temp file path.
    pub fn make_temp_path(&self, kind: RootKind, id: &str) -> Result<PathBuf, MediaError> {
        let tmp_dir = self.root_path(kind).join(TMP_DIR_NAME);
        if !tmp_dir.exists() {
            fs::create_dir_all(&tmp_dir)
                .map_err(|e| MediaError::Io(format!("create tmp dir failed: {e}")))?;
        }
        Ok(tmp_dir.join(format!("{id}.part")))
    }

    /// Check overwrite / duplicate / case-conflict rules before committing to `resolved`.
    pub fn preflight_target_write(
        &self,
        resolved: &ResolvedPath,
        overwrite: bool,
        expected_sha256: Option<&str>,
    ) -> Result<(), MediaError> {
        if resolved.components.is_empty() {
            return Err(MediaError::InvalidPath(
                "cannot write directly to storage root".to_string(),
            ));
        }
        let parent = resolved.fs_path.parent().unwrap_or(&resolved.root_fs);
        let leaf = resolved.components.last().unwrap();
        if parent.exists() {
            check_case_conflict(parent, leaf)?;
        }
        if let Ok(meta) = fs::symlink_metadata(&resolved.fs_path) {
            if meta.file_type().is_symlink() {
                return Err(MediaError::InvalidPath("symlink forbidden".to_string()));
            }
            if meta.is_dir() {
                return Err(MediaError::conflict("target path is a directory"));
            }
            if !overwrite {
                if let Some(want) = expected_sha256
                    && let Ok(existing_sha) = sha256_file(&resolved.fs_path)
                    && existing_sha.eq_ignore_ascii_case(want)
                {
                    return Err(MediaError::duplicate(resolved.virtual_path.clone()));
                }
                return Err(MediaError::conflict(
                    "file already exists (pass ?overwrite=1 to replace)",
                ));
            }
        }
        Ok(())
    }

    /// Atomically commit a synced temp file on the same filesystem into `resolved`.
    /// Caller MUST hold `TargetLockGuard` for `resolved.virtual_path`.
    pub fn commit_temp_file(
        &self,
        temp_path: &Path,
        resolved: &ResolvedPath,
        overwrite: bool,
        actual_sha256: &str,
    ) -> Result<(), MediaError> {
        self.preflight_target_write(resolved, overwrite, Some(actual_sha256))?;
        let parent = self.ensure_parent_dirs(resolved)?;
        fs::rename(temp_path, &resolved.fs_path)
            .map_err(|e| MediaError::Io(format!("atomic rename failed: {e}")))?;
        sync_dir(&parent);
        Ok(())
    }

    /// Rename / move a file or directory within the same whitelisted storage root.
    pub fn move_path(
        &self,
        from_raw: &str,
        to_raw: &str,
        overwrite: bool,
    ) -> Result<(String, String), MediaError> {
        let from = self.resolve(from_raw)?;
        let to = self.resolve(to_raw)?;
        if from.components.is_empty() || to.components.is_empty() {
            return Err(MediaError::InvalidPath("cannot move a storage root".to_string()));
        }
        if from.root != to.root {
            return Err(MediaError::InvalidPath(
                "cross-volume move is not supported; copy then delete instead".to_string(),
            ));
        }
        let _id = self.ensure_writable_and_space(from.root, 0)?;
        let _lock_to = self.try_lock_target(&to.virtual_path)?;
        if !from.fs_path.exists() {
            return Err(MediaError::NotFound("source path not found".to_string()));
        }
        let parent = self.ensure_parent_dirs(&to)?;
        let leaf = to.components.last().unwrap();
        if from.fs_path != to.fs_path {
            if from.virtual_path.to_lowercase() != to.virtual_path.to_lowercase() {
                check_case_conflict(&parent, leaf)?;
            }
            if to.fs_path.exists() && !overwrite {
                return Err(MediaError::conflict("destination already exists"));
            }
        }
        fs::rename(&from.fs_path, &to.fs_path)
            .map_err(|e| MediaError::Io(format!("move failed: {e}")))?;
        sync_dir(&parent);
        Ok((from.virtual_path, to.virtual_path))
    }

    /// Move a file or directory into the same-volume Trash (`.musicos-trash/`).
    pub fn delete_to_trash(&self, raw_path: &str) -> Result<TrashEntry, MediaError> {
        let resolved = self.resolve(raw_path)?;
        if resolved.components.is_empty() {
            return Err(MediaError::InvalidPath("cannot delete storage root".to_string()));
        }
        let _id = self.ensure_writable_and_space(resolved.root, 0)?;
        let _lock = self.try_lock_target(&resolved.virtual_path)?;
        let meta = fs::symlink_metadata(&resolved.fs_path)
            .map_err(|_| MediaError::NotFound("path not found".to_string()))?;
        if meta.file_type().is_symlink() {
            return Err(MediaError::InvalidPath("symlink forbidden".to_string()));
        }

        let trash_dir = self.root_path(resolved.root).join(TRASH_DIR_NAME);
        fs::create_dir_all(&trash_dir)
            .map_err(|e| MediaError::Io(format!("create trash dir failed: {e}")))?;

        let id = random_hex_id()?;
        let data_dst = trash_dir.join(format!("{id}.data"));
        let meta_dst = trash_dir.join(format!("{id}.json"));

        let entry = TrashEntry {
            id: id.clone(),
            root: resolved.root,
            original_path: resolved.virtual_path.clone(),
            name: resolved.components.last().cloned().unwrap_or_default(),
            kind: if meta.is_dir() {
                "dir".to_string()
            } else {
                "file".to_string()
            },
            size: if meta.is_file() { meta.len() } else { 0 },
            deleted_at: unix_now(),
        };

        fs::rename(&resolved.fs_path, &data_dst)
            .map_err(|e| MediaError::Io(format!("move to trash failed: {e}")))?;
        let json_bytes = serde_json::to_vec(&entry).map_err(|e| MediaError::Io(e.to_string()))?;
        if let Err(e) = write_atomic_file(&meta_dst, &json_bytes) {
            let _ = fs::rename(&data_dst, &resolved.fs_path);
            return Err(MediaError::Io(format!("write trash metadata failed: {e}")));
        }
        if let Some(p) = resolved.fs_path.parent() {
            sync_dir(p);
        }
        Ok(entry)
    }

    pub fn list_trash(&self) -> Vec<TrashEntry> {
        let mut out = Vec::new();
        for kind in [RootKind::Sd, RootKind::Internal] {
            let trash_dir = self.root_path(kind).join(TRASH_DIR_NAME);
            let Ok(rd) = fs::read_dir(&trash_dir) else {
                continue;
            };
            for entry in rd.flatten() {
                let p = entry.path();
                if p.extension().and_then(|s| s.to_str()) != Some("json") {
                    continue;
                }
                if let Ok(raw) = fs::read(&p)
                    && let Ok(te) = serde_json::from_slice::<TrashEntry>(&raw)
                {
                    out.push(te);
                }
            }
        }
        out.sort_by(|a, b| b.deleted_at.cmp(&a.deleted_at));
        out
    }

    pub fn restore_trash(&self, id: &str, overwrite: bool) -> Result<TrashEntry, MediaError> {
        if !is_safe_hex_id(id) {
            return Err(MediaError::InvalidPath("invalid trash id".to_string()));
        }
        for kind in [RootKind::Sd, RootKind::Internal] {
            let trash_dir = self.root_path(kind).join(TRASH_DIR_NAME);
            let meta_path = trash_dir.join(format!("{id}.json"));
            let data_path = trash_dir.join(format!("{id}.data"));
            if !meta_path.exists() {
                continue;
            }
            let _id = self.ensure_writable_and_space(kind, 0)?;
            let raw = fs::read(&meta_path)
                .map_err(|e| MediaError::Io(format!("read trash metadata failed: {e}")))?;
            let entry: TrashEntry = serde_json::from_slice(&raw)
                .map_err(|e| MediaError::Io(format!("corrupt trash metadata: {e}")))?;
            let target = self.resolve(&entry.original_path)?;
            let _lock = self.try_lock_target(&target.virtual_path)?;
            if target.fs_path.exists() && !overwrite {
                return Err(MediaError::conflict(
                    "original path already exists (pass ?overwrite=1 to restore)",
                ));
            }
            let parent = self.ensure_parent_dirs(&target)?;
            fs::rename(&data_path, &target.fs_path)
                .map_err(|e| MediaError::Io(format!("restore failed: {e}")))?;
            let _ = fs::remove_file(&meta_path);
            sync_dir(&parent);
            return Ok(entry);
        }
        Err(MediaError::NotFound("trash item not found".to_string()))
    }

    pub fn empty_trash(&self) -> Result<usize, MediaError> {
        let mut removed = 0usize;
        for kind in [RootKind::Sd, RootKind::Internal] {
            let root = self.root_path(kind);
            if !is_dir_writable(root) {
                continue;
            }
            let trash_dir = root.join(TRASH_DIR_NAME);
            let Ok(rd) = fs::read_dir(&trash_dir) else {
                continue;
            };
            for entry in rd.flatten() {
                let p = entry.path();
                if p.extension().and_then(|s| s.to_str()) == Some("json") {
                    removed += 1;
                }
                if p.is_dir() {
                    let _ = fs::remove_dir_all(&p);
                } else {
                    let _ = fs::remove_file(&p);
                }
            }
        }
        Ok(removed)
    }

    /// Walk all regular files under `kind` returning `(relative_virtual_path, size, mtime, fs_path)`.
    pub fn walk_root_files(
        &self,
        kind: RootKind,
    ) -> Result<Vec<(String, u64, u64, PathBuf)>, MediaError> {
        let root_fs = self.root_path(kind);
        let _id = self.media_identity(kind)?;
        let mut out = Vec::new();
        walk_recursive(root_fs, "", &mut out)?;
        Ok(out)
    }
}

fn walk_recursive(
    dir: &Path,
    rel_prefix: &str,
    out: &mut Vec<(String, u64, u64, PathBuf)>,
) -> Result<(), MediaError> {
    let rd = match fs::read_dir(dir) {
        Ok(r) => r,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(()),
        Err(e) => return Err(MediaError::Io(format!("read_dir failed: {e}"))),
    };
    for entry in rd.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        if name == TMP_DIR_NAME || name == TRASH_DIR_NAME || name.starts_with('.') {
            continue;
        }
        let path = entry.path();
        let Ok(m) = fs::symlink_metadata(&path) else {
            continue;
        };
        if m.file_type().is_symlink() {
            continue;
        }
        let rel = if rel_prefix.is_empty() {
            name
        } else {
            format!("{rel_prefix}/{name}")
        };
        if m.is_dir() {
            walk_recursive(&path, &rel, out)?;
        } else if m.is_file() {
            out.push((rel, m.len(), m.mtime().max(0) as u64, path));
        }
    }
    Ok(())
}

/// Normalize a single path segment to Unicode NFC and enforce VFAT/exFAT/POSIX safety rules.
pub fn normalize_and_validate_segment(seg: &str) -> Result<String, MediaError> {
    if seg.is_empty() || seg == "." || seg == ".." {
        return Err(MediaError::InvalidPath(
            "path traversal component forbidden".to_string(),
        ));
    }
    let norm = nfc_normalize_basic(seg);
    if norm.len() > 255 {
        return Err(MediaError::InvalidPath("path component exceeds 255 bytes".to_string()));
    }
    if norm == TMP_DIR_NAME || norm == TRASH_DIR_NAME || norm == ".musicos_rc" {
        return Err(MediaError::InvalidPath(
            "reserved internal name is forbidden".to_string(),
        ));
    }
    if norm.ends_with(' ') || norm.ends_with('.') {
        return Err(MediaError::InvalidPath(
            "VFAT/exFAT forbids trailing space or dot".to_string(),
        ));
    }
    for ch in norm.chars() {
        if (ch as u32) < 0x20
            || matches!(ch, '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*')
        {
            return Err(MediaError::InvalidPath(format!(
                "character '{ch}' is forbidden on VFAT/exFAT"
            )));
        }
    }
    let stem = norm.split('.').next().unwrap_or(&norm).to_ascii_uppercase();
    if matches!(
        stem.as_str(),
        "CON"
            | "PRN"
            | "AUX"
            | "NUL"
            | "COM1"
            | "COM2"
            | "COM3"
            | "COM4"
            | "COM5"
            | "COM6"
            | "COM7"
            | "COM8"
            | "COM9"
            | "LPT1"
            | "LPT2"
            | "LPT3"
            | "LPT4"
            | "LPT5"
            | "LPT6"
            | "LPT7"
            | "LPT8"
            | "LPT9"
    ) {
        return Err(MediaError::InvalidPath(format!(
            "reserved DOS/exFAT name '{norm}' is forbidden"
        )));
    }
    Ok(norm)
}

/// Zero-dependency NFC normalizer covering macOS NFD filenames commonly seen in music libraries:
/// - Hiragana / Katakana + combining dakuten (U+3099) / handakuten (U+309A)
/// - Algorithmic Hangul Jamo L+V(+T) composition (Unicode Standard §3.12)
/// - Common Latin combining diacritics (grave, acute, circumflex, tilde, diaeresis, ring, cedilla)
pub fn nfc_normalize_basic(input: &str) -> String {
    let mut out: Vec<char> = Vec::with_capacity(input.len());
    for ch in input.chars() {
        if let Some(&prev) = out.last()
            && let Some(composed) = compose_pair(prev, ch)
        {
            *out.last_mut().unwrap() = composed;
            continue;
        }
        out.push(ch);
    }
    out.into_iter().collect()
}

fn compose_pair(a: char, b: char) -> Option<char> {
    let au = a as u32;
    let bu = b as u32;

    // 1. Hangul L + V -> LV, LV + T -> LVT (Unicode §3.12)
    const S_BASE: u32 = 0xAC00;
    const L_BASE: u32 = 0x1100;
    const V_BASE: u32 = 0x1161;
    const T_BASE: u32 = 0x11A7;
    const L_COUNT: u32 = 19;
    const V_COUNT: u32 = 21;
    const T_COUNT: u32 = 28;
    const N_COUNT: u32 = V_COUNT * T_COUNT;
    const S_COUNT: u32 = L_COUNT * N_COUNT;

    if (L_BASE..L_BASE + L_COUNT).contains(&au) && (V_BASE..V_BASE + V_COUNT).contains(&bu) {
        let l = au - L_BASE;
        let v = bu - V_BASE;
        return char::from_u32(S_BASE + (l * V_COUNT + v) * T_COUNT);
    }
    if (S_BASE..S_BASE + S_COUNT).contains(&au)
        && (au - S_BASE).is_multiple_of(T_COUNT)
        && (T_BASE + 1..T_BASE + T_COUNT).contains(&bu)
    {
        return char::from_u32(au + (bu - T_BASE));
    }

    // 2. Japanese Kana + combining dakuten (U+3099) / handakuten (U+309A)
    if bu == 0x3099 {
        let c = match a {
            'か' => 'が', 'き' => 'ぎ', 'く' => 'ぐ', 'け' => 'げ', 'こ' => 'ご',
            'さ' => 'ざ', 'し' => 'じ', 'す' => 'ず', 'せ' => 'ぜ', 'そ' => 'ぞ',
            'た' => 'だ', 'ち' => 'ぢ', 'つ' => 'づ', 'て' => 'で', 'と' => 'ど',
            'は' => 'ば', 'ひ' => 'び', 'ふ' => 'ぶ', 'へ' => 'べ', 'ほ' => 'ぼ',
            'う' => 'ゔ', 'ゝ' => 'ゞ',
            'カ' => 'ガ', 'キ' => 'ギ', 'ク' => 'グ', 'ケ' => 'ゲ', 'コ' => 'ゴ',
            'サ' => 'ザ', 'シ' => 'ジ', 'ス' => 'ズ', 'セ' => 'ゼ', 'ソ' => 'ゾ',
            'タ' => 'ダ', 'チ' => 'ヂ', 'ツ' => 'ヅ', 'テ' => 'デ', 'ト' => 'ド',
            'ハ' => 'バ', 'ヒ' => 'ビ', 'フ' => 'ブ', 'ヘ' => 'ベ', 'ホ' => 'ボ',
            'ウ' => 'ヴ', 'ワ' => 'ヷ', 'ヰ' => 'ヸ', 'ヱ' => 'ヹ', 'ヲ' => 'ヺ', 'ヽ' => 'ヾ',
            _ => return None,
        };
        return Some(c);
    }
    if bu == 0x309A {
        let c = match a {
            'は' => 'ぱ', 'ひ' => 'ぴ', 'ふ' => 'ぷ', 'へ' => 'ぺ', 'ほ' => 'ぽ',
            'ハ' => 'パ', 'ヒ' => 'ピ', 'フ' => 'プ', 'ヘ' => 'ペ', 'ホ' => 'ポ',
            _ => return None,
        };
        return Some(c);
    }

    // 3. Common Latin combining diacritics (U+0300..U+0327)
    let c = match (a, bu) {
        ('A', 0x0300) => 'À', ('A', 0x0301) => 'Á', ('A', 0x0302) => 'Â', ('A', 0x0303) => 'Ã', ('A', 0x0308) => 'Ä', ('A', 0x030A) => 'Å',
        ('a', 0x0300) => 'à', ('a', 0x0301) => 'á', ('a', 0x0302) => 'â', ('a', 0x0303) => 'ã', ('a', 0x0308) => 'ä', ('a', 0x030A) => 'å',
        ('C', 0x0327) => 'Ç', ('c', 0x0327) => 'ç',
        ('E', 0x0300) => 'È', ('E', 0x0301) => 'É', ('E', 0x0302) => 'Ê', ('E', 0x0308) => 'Ë',
        ('e', 0x0300) => 'è', ('e', 0x0301) => 'é', ('e', 0x0302) => 'ê', ('e', 0x0308) => 'ë',
        ('I', 0x0300) => 'Ì', ('I', 0x0301) => 'Í', ('I', 0x0302) => 'Î', ('I', 0x0308) => 'Ï',
        ('i', 0x0300) => 'ì', ('i', 0x0301) => 'í', ('i', 0x0302) => 'î', ('i', 0x0308) => 'ï',
        ('N', 0x0303) => 'Ñ', ('n', 0x0303) => 'ñ',
        ('O', 0x0300) => 'Ò', ('O', 0x0301) => 'Ó', ('O', 0x0302) => 'Ô', ('O', 0x0303) => 'Õ', ('O', 0x0308) => 'Ö',
        ('o', 0x0300) => 'ò', ('o', 0x0301) => 'ó', ('o', 0x0302) => 'ô', ('o', 0x0303) => 'õ', ('o', 0x0308) => 'ö',
        ('U', 0x0300) => 'Ù', ('U', 0x0301) => 'Ú', ('U', 0x0302) => 'Û', ('U', 0x0308) => 'Ü',
        ('u', 0x0300) => 'ù', ('u', 0x0301) => 'ú', ('u', 0x0302) => 'û', ('u', 0x0308) => 'ü',
        ('Y', 0x0301) => 'Ý', ('y', 0x0301) => 'ý', ('y', 0x0308) => 'ÿ',
        _ => return None,
    };
    Some(c)
}

fn check_case_conflict(parent: &Path, leaf: &str) -> Result<(), MediaError> {
    let want_lower = leaf.to_lowercase();
    let Ok(rd) = fs::read_dir(parent) else {
        return Ok(());
    };
    for entry in rd.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        if name != leaf && name.to_lowercase() == want_lower {
            return Err(MediaError::Conflict {
                code: "conflict",
                message: format!("case-insensitive conflict with existing '{name}'"),
                existing_path: Some(name),
            });
        }
    }
    Ok(())
}

pub fn sha256_file(path: &Path) -> io::Result<String> {
    let mut f = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW)
        .open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 64 * 1024];
    loop {
        let n = io::Read::read(&mut f, &mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(hex_encode(&hasher.finalize()))
}

pub fn hex_encode(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut s = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        s.push(HEX[(b >> 4) as usize] as char);
        s.push(HEX[(b & 0x0f) as usize] as char);
    }
    s
}

pub fn random_hex_id() -> Result<String, MediaError> {
    let mut buf = [0u8; 12];
    let mut f = File::open("/dev/urandom")
        .map_err(|e| MediaError::Io(format!("urandom open failed: {e}")))?;
    io::Read::read_exact(&mut f, &mut buf)
        .map_err(|e| MediaError::Io(format!("urandom read failed: {e}")))?;
    Ok(hex_encode(&buf))
}

fn is_safe_hex_id(s: &str) -> bool {
    !s.is_empty() && s.len() <= 64 && s.bytes().all(|b| b.is_ascii_hexdigit())
}

pub fn write_atomic_file(dst: &Path, bytes: &[u8]) -> io::Result<()> {
    let tmp = dst.with_extension("tmp");
    let mut f = OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(true)
        .open(&tmp)?;
    f.write_all(bytes)?;
    f.sync_all()?;
    drop(f);
    fs::rename(&tmp, dst)?;
    if let Some(p) = dst.parent() {
        sync_dir(p);
    }
    Ok(())
}

pub fn sync_dir(dir: &Path) {
    if let Ok(f) = File::open(dir) {
        let _ = f.sync_all();
    }
}

pub fn statvfs_space(path: &Path) -> io::Result<(u64, u64)> {
    let mut cpath = path.as_os_str().as_bytes().to_vec();
    cpath.push(0);
    let mut st: libc::statvfs = unsafe { std::mem::zeroed() };
    let rc = unsafe { libc::statvfs(cpath.as_ptr().cast(), &mut st) };
    if rc != 0 {
        return Err(io::Error::last_os_error());
    }
    let frsize = if st.f_frsize > 0 {
        st.f_frsize as u64
    } else {
        st.f_bsize as u64
    };
    let total = (st.f_blocks as u64).saturating_mul(frsize);
    let avail = (st.f_bavail as u64).saturating_mul(frsize);
    Ok((total, avail))
}

pub fn is_dir_writable(path: &Path) -> bool {
    let mut cpath = path.as_os_str().as_bytes().to_vec();
    cpath.push(0);
    unsafe { libc::access(cpath.as_ptr().cast(), libc::W_OK | libc::X_OK) == 0 }
}

pub fn unix_now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}
