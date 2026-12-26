import { useCallback, useEffect, useState } from "react";
import { RefreshCw, RotateCcw, Trash2 } from "lucide-react";
import { api, ApiError, type TrashEntry } from "../api/client";
import { useAuth } from "../context/AuthContext";
import { formatBytes, formatEpoch } from "../utils/format";

const DEMO_TRASH: TrashEntry[] = [
  {
    id: "tr_demo_1",
    root: "sd",
    original_path: "/sd/坂本龍一/1996/02 - Rain.flac",
    name: "02 - Rain.flac",
    kind: "file",
    size: 31_200_000,
    deleted_at: 1766589000,
  },
];

export function TrashPage() {
  const { demoMode } = useAuth();
  const [items, setItems] = useState<TrashEntry[]>([]);
  const [loading, setLoading] = useState(false);
  const [confirmEmpty, setConfirmEmpty] = useState(false);
  const [conflictId, setConflictId] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const loadTrash = useCallback(async () => {
    if (demoMode) {
      setItems(DEMO_TRASH);
      return;
    }
    setLoading(true);
    setError(null);
    try {
      const res = await api.listTrash();
      setItems(res.items);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "加载失败");
    } finally {
      setLoading(false);
    }
  }, [demoMode]);

  useEffect(() => {
    void loadTrash();
  }, [loadTrash]);

  const handleRestore = async (id: string, overwrite = false) => {
    if (demoMode) return;
    setError(null);
    setConflictId(null);
    try {
      await api.restoreTrash(id, overwrite);
      void loadTrash();
    } catch (err) {
      if (err instanceof ApiError && err.status === 409) {
        setConflictId(id);
        setError("原路径已存在同名文件，可点击「覆盖恢复」");
      } else {
        setError(err instanceof ApiError ? err.message : "恢复失败");
      }
    }
  };

  const handleEmpty = async () => {
    if (demoMode) return;
    if (!confirmEmpty) {
      setConfirmEmpty(true);
      return;
    }
    setConfirmEmpty(false);
    setError(null);
    try {
      await api.emptyTrash();
      void loadTrash();
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "清空失败");
    }
  };

  return (
    <div className="page-stack">
      <div className="toolbar">
        <span className="tabular" style={{ fontSize: 13, color: "var(--c-dim)" }}>
          共 {items.length} 项
        </span>
        <div className="toolbar-group">
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => void loadTrash()}
          >
            <RefreshCw size={13} className={loading ? "spin" : undefined} />
            刷新
          </button>
          <button
            type="button"
            className="btn btn-sm btn-danger"
            disabled={items.length === 0 || demoMode}
            onClick={() => void handleEmpty()}
            onBlur={() => setConfirmEmpty(false)}
          >
            <Trash2 size={13} />
            {confirmEmpty ? "再次点击确认清空" : "清空回收站"}
          </button>
        </div>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      <section className="table-card">
        <div className="table-scroll">
          <table className="data-table">
            <thead>
              <tr>
                <th>原路径</th>
                <th>存储卷</th>
                <th className="cell-right">大小</th>
                <th className="cell-right">删除时间</th>
                <th className="cell-right">操作</th>
              </tr>
            </thead>
            <tbody>
              {items.length === 0 ? (
                <tr>
                  <td colSpan={5} className="empty-state">
                    {loading ? "加载中…" : "回收站为空"}
                  </td>
                </tr>
              ) : (
                items.map((item) => (
                  <tr key={item.id}>
                    <td className="mono cell-ellipsis">{item.original_path}</td>
                    <td>
                      <span className="pill mono">/{item.root}</span>
                    </td>
                    <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                      {formatBytes(item.size)}
                    </td>
                    <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                      {formatEpoch(item.deleted_at)}
                    </td>
                    <td className="cell-right">
                      {conflictId === item.id ? (
                        <button
                          type="button"
                          className="btn btn-sm btn-danger"
                          onClick={() => void handleRestore(item.id, true)}
                        >
                          覆盖恢复
                        </button>
                      ) : (
                        <button
                          type="button"
                          className="btn btn-sm"
                          onClick={() => void handleRestore(item.id, false)}
                          disabled={demoMode}
                        >
                          <RotateCcw size={13} />
                          恢复
                        </button>
                      )}
                    </td>
                  </tr>
                ))
              )}
            </tbody>
          </table>
        </div>
      </section>
    </div>
  );
}
