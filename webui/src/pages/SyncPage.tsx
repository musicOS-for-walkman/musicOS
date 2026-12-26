import { useEffect, useRef } from "react";
import {
  Check,
  FolderSync,
  Play,
  RefreshCw,
  Square,
  Upload,
} from "lucide-react";
import { useAuth } from "../context/AuthContext";
import { useTransfer } from "../context/TransferContext";
import { formatBytes, formatEpoch } from "../utils/format";

export function SyncPage() {
  const { demoMode } = useAuth();
  const {
    syncStatus: status,
    syncRoot: root,
    setSyncRoot: setRoot,
    syncPlan: plan,
    syncPlanning: planning,
    syncRunning: running,
    syncProgress: progress,
    syncError: error,
    syncNotice: notice,
    refreshSyncStatus: refreshStatus,
    selectSyncFolder: handleFolderSelected,
    runBatchSync: handleRunBatchSync,
    abortBatchSync,
    commitExistingSync: handleCommitExisting,
    cancelExistingSync: handleCancelExisting,
  } = useTransfer();

  const folderInputRef = useRef<HTMLInputElement | null>(null);

  useEffect(() => {
    void refreshStatus();
  }, [refreshStatus]);

  const toTransferCount = plan ? plan.missing.length + plan.changed.length : 0;

  return (
    <div className="page-stack">
      {error && <div className="banner banner-warn">{error}</div>}
      {notice && (
        <div className="banner banner-ok">
          <span style={{ display: "inline-flex", alignItems: "center", gap: 6 }}>
            <Check size={14} />
            {notice}
          </span>
        </div>
      )}

      {/* Active sync session status */}
      <section className="card">
        <div className="card-header">
          <h3 className="card-title">当前会话</h3>
          <button
            type="button"
            className="btn btn-sm btn-ghost"
            onClick={() => void refreshStatus()}
          >
            <RefreshCw size={13} />
            刷新
          </button>
        </div>

        {status?.active_session ? (
          <div className="page-stack">
            <div className="kv-list">
              <div className="kv-row">
                <span className="kv-label">Session</span>
                <span className="kv-val mono">{status.active_session.sync_id}</span>
              </div>
              <div className="kv-row">
                <span className="kv-label">目标卷</span>
                <span className="kv-val mono">/{status.active_session.root}</span>
              </div>
              <div className="kv-row">
                <span className="kv-label">已写入</span>
                <span className="kv-val tabular">
                  {status.active_session.mutated_files} 个文件 · 在途上传 {status.active_uploads}
                </span>
              </div>
              <div className="kv-row">
                <span className="kv-label">开始时间</span>
                <span className="kv-val mono">{formatEpoch(status.active_session.started_at)}</span>
              </div>
            </div>

            <div className="toolbar-group">
              <button
                type="button"
                className="btn btn-primary btn-sm"
                onClick={() => void handleCommitExisting()}
                disabled={running}
              >
                提交并扫描
              </button>
              <button
                type="button"
                className="btn btn-sm btn-danger"
                onClick={() => void handleCancelExisting()}
                disabled={running}
              >
                中止会话
              </button>
            </div>
          </div>
        ) : (
          <div className="kv-list">
            <div className="kv-row">
              <span className="kv-label">状态</span>
              <span className="kv-val">
                {status?.quiescing ? "UMS 锁定中" : "空闲"}
              </span>
            </div>
            <div className="kv-row">
              <span className="kv-label">在途上传</span>
              <span className="kv-val tabular">{status?.active_uploads ?? 0}</span>
            </div>
          </div>
        )}
      </section>

      {/* Folder diff & batch sync */}
      <section className="card">
        <div className="card-header">
          <h3 className="card-title">目录比对</h3>
          <div className="toolbar-group">
            <div className="tab-bar">
              <button
                type="button"
                className={`tab-btn${root === "sd" ? " active" : ""}`}
                onClick={() => setRoot("sd")}
                disabled={planning || running}
              >
                /sd
              </button>
              <button
                type="button"
                className={`tab-btn${root === "internal" ? " active" : ""}`}
                onClick={() => setRoot("internal")}
                disabled={planning || running}
              >
                /internal
              </button>
            </div>

            <input
              ref={folderInputRef}
              type="file"
              className="sr-only"
              multiple
              webkitdirectory=""
              onChange={(e) => {
                void handleFolderSelected(e.target.files);
                e.target.value = "";
              }}
            />
            <button
              type="button"
              className="btn"
              onClick={() => folderInputRef.current?.click()}
              disabled={planning || running}
            >
              <FolderSync size={14} />
              {planning ? "比对中…" : "选择本地目录"}
            </button>
          </div>
        </div>

        {progress && (
          <div className="sync-active-box" style={{ marginBottom: 14 }}>
            <div className="sync-active-head">
              <span className="sync-title-inline">
                <Upload size={14} style={{ color: "var(--c-accent)" }} />
                <span className="tabular">
                  {progress.done + 1} / {progress.total}
                  {progress.speedBps > 0
                    ? ` · ${formatBytes(progress.speedBps)}/s · ${progress.pct}%`
                    : ` · ${progress.pct}%`}
                </span>
              </span>
              <button
                type="button"
                className="btn btn-sm btn-danger"
                onClick={abortBatchSync}
              >
                <Square size={12} />
                停止
              </button>
            </div>
            <div className="meter-track">
              <div className="meter-fill" style={{ width: `${progress.pct}%` }} />
            </div>
            <div className="sync-file mono">{progress.current}</div>
          </div>
        )}

        {plan ? (
          <div className="page-stack">
            <div className="stat-strip">
              <div className="card stat-card" style={{ cursor: "default" }}>
                <span className="stat-label">待上传</span>
                <span className="stat-value tabular">
                  {toTransferCount}
                  <span className="stat-unit">
                    ({plan.missing.length} 新增 · {plan.changed.length} 变更)
                  </span>
                </span>
                <span className="stat-meta tabular">
                  需 {formatBytes(plan.space.required_bytes)}
                </span>
              </div>
              <div className="card stat-card" style={{ cursor: "default" }}>
                <span className="stat-label">已同步</span>
                <span className="stat-value tabular">{plan.unchanged_count}</span>
                <span className="stat-meta tabular">设备多余 {plan.extra.length}</span>
              </div>
              <div className="card stat-card" style={{ cursor: "default" }}>
                <span className="stat-label">目标空间</span>
                <span
                  className="stat-value tabular"
                  style={{ color: plan.space.fits ? "var(--c-ok)" : "var(--c-warn)" }}
                >
                  {plan.space.fits ? "充足" : "不足"}
                </span>
                <span className="stat-meta tabular">
                  可用 {formatBytes(plan.space.available_bytes)}
                </span>
              </div>
            </div>

            {toTransferCount > 0 && (
              <div className="toolbar">
                <span style={{ fontSize: 12.5, color: "var(--c-dim)" }}>
                  目标卷 <code className="mono">/{plan.root}</code>
                </span>
                <button
                  type="button"
                  className="btn btn-primary"
                  onClick={() => void handleRunBatchSync()}
                  disabled={!plan.space.fits || running || demoMode}
                >
                  <Play size={14} />
                  开始同步 ({toTransferCount})
                </button>
              </div>
            )}

            {toTransferCount > 0 && (
              <div className="table-card">
                <div className="table-scroll">
                  <table className="data-table">
                    <thead>
                      <tr>
                        <th>路径</th>
                        <th>变更</th>
                        <th className="cell-right">大小</th>
                      </tr>
                    </thead>
                    <tbody>
                      {[...plan.missing, ...plan.changed].slice(0, 100).map((it) => (
                        <tr key={it.path}>
                          <td className="mono cell-ellipsis">{it.path}</td>
                          <td>
                            <span
                              className={`pill ${
                                it.reason === "missing" ? "pill-accent" : "pill-scope"
                              }`}
                            >
                              {it.reason}
                            </span>
                          </td>
                          <td className="cell-right mono tabular">
                            {formatBytes(it.size)}
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </div>
            )}
          </div>
        ) : (
          <div className="empty-state" style={{ padding: "24px 12px" }}>
            选择本地音乐目录后自动与设备比对差异
          </div>
        )}
      </section>
    </div>
  );
}
