//! M3U playlist management under whitelisted media roots (ADR-0103 D4).
//!
//! `musicosd` (`daemon/library/scan.c`) indexes `.m3u` files under the internal and SD
//! music roots. Playlists created via REST/MCP are written atomically as UTF-8 `#EXTM3U`
//! files under `<root>/Playlists/<name>.m3u` (preferring writable SD, falling back to
//! writable internal) and trigger `library.playlist_refresh` on `musicosd`.

use std::fs;
use std::path::{Path, PathBuf};

use serde::Serialize;

use crate::media::{
    MediaError, MediaService, RootKind, normalize_and_validate_segment, write_atomic_file,
};

pub const PLAYLISTS_DIR: &str = "Playlists";

#[derive(Debug, Clone, Serialize)]
pub struct PlaylistSummary {
    pub name: String,
    pub path: String,
    pub root: &'static str,
    pub track_count: usize,
}

#[derive(Debug, Clone, Serialize)]
pub struct PlaylistDetail {
    pub name: String,
    pub path: String,
    pub root: &'static str,
    pub tracks: Vec<String>,
}

fn validate_playlist_name(raw: &str) -> Result<String, MediaError> {
    let trimmed = raw.trim();
    let stripped = trimmed
        .strip_suffix(".m3u")
        .or_else(|| trimmed.strip_suffix(".M3U"))
        .or_else(|| trimmed.strip_suffix(".m3u8"))
        .or_else(|| trimmed.strip_suffix(".M3U8"))
        .unwrap_or(trimmed);
    let clean = normalize_and_validate_segment(stripped)?;
    if clean.starts_with('.') {
        return Err(MediaError::InvalidPath(
            "playlist name cannot start with '.'".to_string(),
        ));
    }
    Ok(clean)
}

fn pick_writable_root(media: &MediaService, preferred: Option<RootKind>) -> Result<RootKind, MediaError> {
    if let Some(k) = preferred {
        let st = media.root_status(k);
        if st.mounted && st.writable {
            return Ok(k);
        }
        return Err(MediaError::ReadOnly(format!(
            "storage root '{}' is not writable",
            k.name()
        )));
    }
    for k in [RootKind::Sd, RootKind::Internal] {
        let st = media.root_status(k);
        if st.mounted && st.writable {
            return Ok(k);
        }
    }
    Err(MediaError::ReadOnly(
        "no writable storage root available for playlists".to_string(),
    ))
}

fn find_playlist_file(media: &MediaService, name: &str) -> Option<(RootKind, PathBuf, String)> {
    let want_lower = format!("{}.m3u", name.to_lowercase());
    for kind in [RootKind::Sd, RootKind::Internal] {
        let root_fs = media.root_path(kind);
        for subdir in [Some(PLAYLISTS_DIR), None] {
            let dir = match subdir {
                Some(sub) => root_fs.join(sub),
                None => root_fs.to_path_buf(),
            };
            let Ok(rd) = fs::read_dir(&dir) else {
                continue;
            };
            for entry in rd.flatten() {
                let fname = entry.file_name().to_string_lossy().into_owned();
                if fname.to_lowercase() == want_lower {
                    let vpath = match subdir {
                        Some(sub) => format!("{}/{sub}/{fname}", kind.prefix()),
                        None => format!("{}/{fname}", kind.prefix()),
                    };
                    return Some((kind, entry.path(), vpath));
                }
            }
        }
    }
    None
}

fn parse_m3u_lines(content: &str, root: RootKind, playlist_dir: &Path, media: &MediaService) -> Vec<String> {
    let mut tracks = Vec::new();
    for raw_line in content.lines() {
        let line = raw_line.trim().trim_start_matches('\u{feff}');
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        // Convert either absolute fs path or relative path into canonical virtual path when possible.
        if let Some(vp) = media.fs_to_virtual(line) {
            tracks.push(vp);
        } else if line.starts_with("/sd/") || line.starts_with("/internal/") {
            tracks.push(line.to_string());
        } else {
            let joined = playlist_dir.join(line);
            if let Ok(canon) = normalize_lexical(&joined)
                && let Some(vp) = media.fs_to_virtual(&canon.to_string_lossy())
            {
                tracks.push(vp);
                continue;
            }
            let rel = line.trim_start_matches("./").trim_start_matches('/');
            tracks.push(format!("{}/{rel}", root.prefix()));
        }
    }
    tracks
}

fn normalize_lexical(path: &Path) -> Result<PathBuf, ()> {
    let mut out = PathBuf::new();
    for comp in path.components() {
        match comp {
            std::path::Component::ParentDir => {
                if !out.pop() {
                    return Err(());
                }
            }
            std::path::Component::CurDir => {}
            other => out.push(other.as_os_str()),
        }
    }
    Ok(out)
}

fn format_m3u_entry(media: &MediaService, raw_track: &str) -> Result<String, MediaError> {
    let trimmed = raw_track.trim();
    if trimmed.is_empty() || trimmed.contains('\n') || trimmed.contains('\r') {
        return Err(MediaError::InvalidPath("invalid track entry in playlist".to_string()));
    }
    // Accept virtual paths (`/sd/...`, `/internal/...`) and write the daemon's real fs path
    // so `musicosd` `library_playlist_refresh` matches tracks in SQLite directly.
    if trimmed.starts_with('/') {
        if let Ok(resolved) = media.resolve(trimmed) {
            return Ok(resolved.fs_path.to_string_lossy().into_owned());
        }
        // Already a daemon fs path inside a whitelisted root?
        if let Some(vp) = media.fs_to_virtual(trimmed) {
            let resolved = media.resolve(&vp)?;
            return Ok(resolved.fs_path.to_string_lossy().into_owned());
        }
    }
    Err(MediaError::InvalidPath(format!(
        "playlist track '{trimmed}' must be a valid /sd/... or /internal/... path"
    )))
}

pub fn list_playlists(media: &MediaService) -> Vec<PlaylistSummary> {
    let mut items = Vec::new();
    for kind in [RootKind::Sd, RootKind::Internal] {
        let root_fs = media.root_path(kind);
        for subdir in [Some(PLAYLISTS_DIR), None] {
            let dir = match subdir {
                Some(sub) => root_fs.join(sub),
                None => root_fs.to_path_buf(),
            };
            let Ok(rd) = fs::read_dir(&dir) else {
                continue;
            };
            for entry in rd.flatten() {
                let path = entry.path();
                let Ok(meta) = fs::symlink_metadata(&path) else {
                    continue;
                };
                if meta.file_type().is_symlink() || !meta.is_file() {
                    continue;
                }
                let fname = entry.file_name().to_string_lossy().into_owned();
                if fname.starts_with('.') {
                    continue;
                }
                let lower = fname.to_lowercase();
                if !lower.ends_with(".m3u") {
                    continue;
                }
                let name = fname[..fname.len() - 4].to_string();
                let content = fs::read_to_string(&path).unwrap_or_default();
                let track_count = parse_m3u_lines(&content, kind, &dir, media).len();
                let vpath = match subdir {
                    Some(sub) => format!("{}/{sub}/{fname}", kind.prefix()),
                    None => format!("{}/{fname}", kind.prefix()),
                };
                items.push(PlaylistSummary {
                    name,
                    path: vpath,
                    root: kind.name(),
                    track_count,
                });
            }
        }
    }
    items.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    items
}

pub fn get_playlist(media: &MediaService, raw_name: &str) -> Result<PlaylistDetail, MediaError> {
    let name = validate_playlist_name(raw_name)?;
    let (kind, fs_path, vpath) = find_playlist_file(media, &name)
        .ok_or_else(|| MediaError::NotFound(format!("playlist '{name}' not found")))?;
    let content = fs::read_to_string(&fs_path)
        .map_err(|e| MediaError::Io(format!("read playlist failed: {e}")))?;
    let dir = fs_path.parent().unwrap_or_else(|| media.root_path(kind));
    let tracks = parse_m3u_lines(&content, kind, dir, media);
    Ok(PlaylistDetail {
        name,
        path: vpath,
        root: kind.name(),
        tracks,
    })
}

/// Create or atomically replace `<root>/Playlists/<name>.m3u`.
/// Returns `(PlaylistDetail, fs_path_for_daemon_refresh)`.
pub fn put_playlist(
    media: &MediaService,
    raw_name: &str,
    tracks: &[String],
    preferred_root: Option<RootKind>,
) -> Result<(PlaylistDetail, String), MediaError> {
    let name = validate_playlist_name(raw_name)?;
    let (kind, fs_path, vpath) = if let Some(existing) = find_playlist_file(media, &name) {
        existing
    } else {
        let kind = pick_writable_root(media, preferred_root)?;
        let dir = media.root_path(kind).join(PLAYLISTS_DIR);
        fs::create_dir_all(&dir)
            .map_err(|e| MediaError::Io(format!("create Playlists dir failed: {e}")))?;
        let fname = format!("{name}.m3u");
        let fs_path = dir.join(&fname);
        let vpath = format!("{}/{PLAYLISTS_DIR}/{fname}", kind.prefix());
        (kind, fs_path, vpath)
    };

    let _id = media.ensure_writable_and_space(kind, 4096)?;
    let _lock = media.try_lock_target(&vpath)?;

    let mut body = String::from("#EXTM3U\n");
    let mut normalized_virtual = Vec::with_capacity(tracks.len());
    for t in tracks {
        let fs_line = format_m3u_entry(media, t)?;
        body.push_str(&fs_line);
        body.push('\n');
        if let Some(vp) = media.fs_to_virtual(&fs_line) {
            normalized_virtual.push(vp);
        } else {
            normalized_virtual.push(t.clone());
        }
    }

    write_atomic_file(&fs_path, body.as_bytes())
        .map_err(|e| MediaError::Io(format!("write playlist failed: {e}")))?;

    let detail = PlaylistDetail {
        name,
        path: vpath,
        root: kind.name(),
        tracks: normalized_virtual,
    };
    Ok((detail, fs_path.to_string_lossy().into_owned()))
}

/// Append or insert tracks into an existing (or newly created) playlist atomically.
pub fn add_playlist_tracks(
    media: &MediaService,
    raw_name: &str,
    new_tracks: &[String],
    position: Option<usize>,
) -> Result<(PlaylistDetail, String), MediaError> {
    let mut current = match get_playlist(media, raw_name) {
        Ok(d) => d.tracks,
        Err(MediaError::NotFound(_)) => Vec::new(),
        Err(e) => return Err(e),
    };
    let pos = position.unwrap_or(current.len()).min(current.len());
    for (idx, t) in new_tracks.iter().enumerate() {
        current.insert(pos + idx, t.clone());
    }
    put_playlist(media, raw_name, &current, None)
}

/// Delete a playlist by moving it into Trash (recoverable).
pub fn delete_playlist(media: &MediaService, raw_name: &str) -> Result<String, MediaError> {
    let name = validate_playlist_name(raw_name)?;
    let (_, _, vpath) = find_playlist_file(media, &name)
        .ok_or_else(|| MediaError::NotFound(format!("playlist '{name}' not found")))?;
    let entry = media.delete_to_trash(&vpath)?;
    Ok(entry.id)
}
