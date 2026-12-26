import { useCallback, useEffect, useRef, useState, type DragEvent } from "react";
import {
  ChevronRight,
  Download,
  FileAudio,
  Folder,
  FolderPlus,
  Pencil,
  RefreshCw,
  Trash2,
  Upload,
  X,
} from "lucide-react";
import {
  api,
  ApiError,
  encodeVirtualPath,
  type DirEntryItem,
  type RootName,
} from "../api/client";
import { useAuth } from "../context/AuthContext";
import { useTransfer } from "../context/TransferContext";
import { formatBytes, formatEpoch } from "../utils/format";

const DEMO_ENTRIES: Record<string, DirEntryItem[]> = {
  "/sd": [
    { name: "Playlists", path: "/sd/Playlists", kind: "dir", size: 0, mtime: 1766590000 },
    { name: "坂本龍一", path: "/sd/坂本龍一", kind: "dir", size: 0, mtime: 1766580000 },
    { name: "宇多田ヒカル", path: "/sd/宇多田ヒカル", kind: "dir", size: 0, mtime: 1766500000 },
    { name: "01 - Opening.flac", path: "/sd/01 - Opening.flac", kind: "file", size: 28_400_000, mtime: 1766585000 },
  ],
  "/internal": [
    { name: "Demo", path: "/internal/Demo", kind: "dir", size: 0, mtime: 1766400000 },
  ],
};

export function FilesPage() {
  const { demoMode } = useAuth();
  const {
    uploads,
    uploadCompletionSeq,
    lastUploadedDir,
    enqueueFileUploads,
    cancelFileUpload,
    clearFinishedUploads,
  } = useTransfer();
  const [root, setRoot] = useState<RootName>("sd");
  const [dirPath, setDirPath] = useState("/sd");
  const [entries, setEntries] = useState<DirEntryItem[]>([]);
  const [total, setTotal] = useState(0);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [overwrite, setOverwrite] = useState(false);
  const [dragOver, setDragOver] = useState(false);

  const [mkdirOpen, setMkdirOpen] = useState(false);
  const [mkdirName, setMkdirName] = useState("");
  const [moveTarget, setMoveTarget] = useState<DirEntryItem | null>(null);
  const [moveDest, setMoveDest] = useState("");

  const fileInputRef = useRef<HTMLInputElement | null>(null);
  const lastSeenUploadSeqRef = useRef(uploadCompletionSeq);

  const loadDir = useCallback(
    async (target: string) => {
      if (demoMode) {
        const list = DEMO_ENTRIES[target] ?? [];
        setEntries(list);
        setTotal(list.length);
        setError(null);
        return;
      }
      setLoading(true);
      setError(null);
      try {
        const res = await api.listFiles(target, 0, 500);
        setEntries(res.entries);
        setTotal(res.total);
      } catch (err) {
        setEntries([]);
        setTotal(0);
        setError(err instanceof ApiError ? err.message : "加载失败");
      } finally {
        setLoading(false);
      }
    },
    [demoMode]
  );

  useEffect(() => {
    void loadDir(dirPath);
  }, [dirPath, loadDir]);

  useEffect(() => {
    if (uploadCompletionSeq === lastSeenUploadSeqRef.current) return;
    lastSeenUploadSeqRef.current = uploadCompletionSeq;
    const cleanCurrent = dirPath.replace(/\/+$/, "") || "/";
    if (!lastUploadedDir || lastUploadedDir === cleanCurrent) {
      void loadDir(dirPath);
    }
  }, [uploadCompletionSeq, lastUploadedDir, dirPath, loadDir]);

  const switchRoot = (next: RootName) => {
    setRoot(next);
    setDirPath(`/${next}`);
  };

  const segments = dirPath.split("/").filter(Boolean);

  const enqueueFiles = (fileList: FileList | File[]) => {
    const err = enqueueFileUploads(fileList, dirPath, overwrite);
    if (err) {
      setError(err);
    } else {
      setError(null);
    }
  };

  const handleDrop = (e: DragEvent) => {
    e.preventDefault();
    setDragOver(false);
    if (e.dataTransfer.files?.length) {
      enqueueFiles(e.dataTransfer.files);
    }
  };

  const handleMkdir = async () => {
    const clean = mkdirName.trim();
    if (!clean || demoMode) return;
    setError(null);
    try {
      await api.mkdir(`${dirPath}/${clean}`);
      setMkdirOpen(false);
      setMkdirName("");
      void loadDir(dirPath);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "创建失败");
    }
  };

  const handleMove = async () => {
    if (!moveTarget || !moveDest.trim() || demoMode) return;
    setError(null);
    try {
      await api.movePath(moveTarget.path, moveDest.trim(), overwrite);
      setMoveTarget(null);
      setMoveDest("");
      void loadDir(dirPath);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "移动失败");
    }
  };

  const handleDelete = async (entry: DirEntryItem) => {
    if (demoMode) return;
    setError(null);
    try {
      await api.deleteFile(entry.path);
      void loadDir(dirPath);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "删除失败");
    }
  };

  return (
    <div
      className="page-stack"
      onDragOver={(e) => {
        e.preventDefault();
        setDragOver(true);
      }}
      onDragLeave={() => setDragOver(false)}
      onDrop={handleDrop}
    >
      <div className="toolbar">
        <div className="toolbar-group">
          <div className="tab-bar" role="tablist" aria-label="存储卷">
            <button
              type="button"
              className={`tab-btn${root === "sd" ? " active" : ""}`}
              onClick={() => switchRoot("sd")}
            >
              SD 卡 (/sd)
            </button>
            <button
              type="button"
              className={`tab-btn${root === "internal" ? " active" : ""}`}
              onClick={() => switchRoot("internal")}
            >
              内置 (/internal)
            </button>
          </div>

          <nav className="breadcrumbs" aria-label="目录路径">
            {segments.map((seg, idx) => {
              const target = "/" + segments.slice(0, idx + 1).join("/");
              const isLast = idx === segments.length - 1;
              return (
                <span key={target} style={{ display: "inline-flex", alignItems: "center", gap: 4 }}>
                  {idx > 0 && <ChevronRight size={13} className="crumb-sep" />}
                  <button
                    type="button"
                    className={`crumb-btn mono${isLast ? " current" : ""}`}
                    onClick={() => setDirPath(target)}
                  >
                    {idx === 0 ? `/${seg}` : seg}
                  </button>
                </span>
              );
            })}
          </nav>
        </div>

        <div className="toolbar-group">
          <label className="check-row" style={{ fontSize: 12, color: "var(--c-dim)" }}>
            <input
              type="checkbox"
              checked={overwrite}
              onChange={(e) => setOverwrite(e.target.checked)}
            />
            允许覆盖
          </label>

          <input
            ref={fileInputRef}
            type="file"
            multiple
            className="sr-only"
            onChange={(e) => {
              if (e.target.files) {
                enqueueFiles(e.target.files);
                e.target.value = "";
              }
            }}
          />

          <button
            type="button"
            className="btn btn-primary"
            onClick={() => fileInputRef.current?.click()}
          >
            <Upload size={14} />
            上传
          </button>
          <button
            type="button"
            className="btn"
            onClick={() => {
              setMkdirName("");
              setMkdirOpen(true);
            }}
          >
            <FolderPlus size={14} />
            新建目录
          </button>
          <button
            type="button"
            className="icon-btn"
            onClick={() => void loadDir(dirPath)}
            title="刷新"
            aria-label="刷新目录"
          >
            <RefreshCw size={14} className={loading ? "spin" : undefined} />
          </button>
        </div>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      {uploads.length > 0 && (
        <section className="card">
          <div className="card-header">
            <h3 className="card-title">上传队列 ({uploads.length})</h3>
            <button
              type="button"
              className="btn btn-sm btn-ghost"
              onClick={clearFinishedUploads}
            >
              清除已完成
            </button>
          </div>
          <div className="upload-queue">
            {uploads.map((u) => {
              const pct =
                u.totalBytes > 0
                  ? Math.min(100, Math.round((u.uploadedBytes / u.totalBytes) * 100))
                  : u.status === "done"
                  ? 100
                  : 0;
              return (
                <div className="upload-row" key={u.id}>
                  <div className="upload-row-top">
                    <span className="mono cell-ellipsis" title={u.targetPath}>
                      {u.targetDir === (dirPath.replace(/\/+$/, "") || "/")
                        ? u.name
                        : u.targetPath}
                    </span>
                    <div className="toolbar-group">
                      <span className="mono tabular" style={{ fontSize: 11.5, color: "var(--c-dim)" }}>
                        {u.status === "uploading" && u.speedBps > 0
                          ? `${formatBytes(u.speedBps)}/s · ${pct}%`
                          : u.status === "uploading"
                          ? `${pct}%`
                          : u.status === "done"
                          ? "完成"
                          : u.status === "error" || u.status === "canceled"
                          ? u.error ?? "失败"
                          : "排队中"}
                      </span>
                      {(u.status === "uploading" || u.status === "queued") && (
                        <button
                          type="button"
                          className="btn btn-sm btn-ghost"
                          onClick={() => cancelFileUpload(u.id)}
                          aria-label="取消上传"
                        >
                          <X size={13} />
                        </button>
                      )}
                    </div>
                  </div>
                  <div className="meter-track">
                    <div
                      className={`meter-fill${
                        u.status === "error" ? " meter-fill-warn" : ""
                      }`}
                      style={{ width: `${pct}%` }}
                    />
                  </div>
                </div>
              );
            })}
          </div>
        </section>
      )}

      <section className={`table-card${dragOver ? " drop-active" : ""}`}>
        <div className="table-scroll">
          <table className="data-table">
            <thead>
              <tr>
                <th>名称</th>
                <th className="cell-right">大小</th>
                <th className="cell-right">修改时间</th>
                <th className="cell-right">操作</th>
              </tr>
            </thead>
            <tbody>
              {entries.length === 0 ? (
                <tr>
                  <td colSpan={4} className="empty-state">
                    {loading ? "加载中…" : "目录为空，可拖入音频文件上传"}
                  </td>
                </tr>
              ) : (
                entries.map((entry) => (
                  <tr
                    key={entry.path}
                    className={entry.kind === "dir" ? "clickable" : undefined}
                    onClick={() => {
                      if (entry.kind === "dir") setDirPath(entry.path);
                    }}
                  >
                    <td>
                      <div className="cell-main">
                        {entry.kind === "dir" ? (
                          <Folder size={15} style={{ color: "var(--c-accent)", flexShrink: 0 }} />
                        ) : (
                          <FileAudio size={15} style={{ color: "var(--c-dim)", flexShrink: 0 }} />
                        )}
                        <span className="cell-ellipsis">{entry.name}</span>
                      </div>
                    </td>
                    <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                      {entry.kind === "dir" ? "—" : formatBytes(entry.size)}
                    </td>
                    <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                      {formatEpoch(entry.mtime)}
                    </td>
                    <td
                      className="cell-right"
                      onClick={(e) => e.stopPropagation()}
                    >
                      <div className="row-actions">
                        {entry.kind === "file" && !demoMode && (
                          <a
                            className="btn btn-sm btn-ghost"
                            href={`/api/v1/files/${encodeVirtualPath(entry.path)}`}
                            download={entry.name}
                            title="下载"
                          >
                            <Download size={13} />
                          </a>
                        )}
                        <button
                          type="button"
                          className="btn btn-sm btn-ghost"
                          title="重命名 / 移动"
                          onClick={() => {
                            setMoveTarget(entry);
                            setMoveDest(entry.path);
                          }}
                        >
                          <Pencil size={13} />
                        </button>
                        <button
                          type="button"
                          className="btn btn-sm btn-ghost"
                          title="移入回收站"
                          onClick={() => void handleDelete(entry)}
                        >
                          <Trash2 size={13} />
                        </button>
                      </div>
                    </td>
                  </tr>
                ))
              )}
            </tbody>
          </table>
        </div>
        <div className="pagination tabular">
          <span>共 {total} 项</span>
          <span className="mono">{dirPath}</span>
        </div>
      </section>

      {mkdirOpen && (
        <div className="modal-scrim" onClick={() => setMkdirOpen(false)}>
          <div className="modal-card" onClick={(e) => e.stopPropagation()}>
            <h3 className="card-title">新建目录</h3>
            <input
              className="input"
              placeholder="目录名"
              value={mkdirName}
              onChange={(e) => setMkdirName(e.target.value)}
              autoFocus
              onKeyDown={(e) => {
                if (e.key === "Enter") void handleMkdir();
              }}
            />
            <div className="modal-foot">
              <button type="button" className="btn" onClick={() => setMkdirOpen(false)}>
                取消
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={() => void handleMkdir()}
                disabled={!mkdirName.trim()}
              >
                创建
              </button>
            </div>
          </div>
        </div>
      )}

      {moveTarget && (
        <div className="modal-scrim" onClick={() => setMoveTarget(null)}>
          <div className="modal-card" onClick={(e) => e.stopPropagation()}>
            <h3 className="card-title">移动 / 重命名</h3>
            <input
              className="input mono"
              value={moveDest}
              onChange={(e) => setMoveDest(e.target.value)}
              autoFocus
              onKeyDown={(e) => {
                if (e.key === "Enter") void handleMove();
              }}
            />
            <div className="modal-foot">
              <button type="button" className="btn" onClick={() => setMoveTarget(null)}>
                取消
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={() => void handleMove()}
                disabled={!moveDest.trim()}
              >
                确定
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
