import { useCallback, useEffect, useState } from "react";
import { RefreshCw, RotateCcw, Trash2 } from "lucide-react";
import { api, ApiError, type TrashEntry } from "../api/client";
import { useAuth } from "../context/AuthContext";
import { useI18n } from "../i18n";
import { formatBytes, formatEpoch } from "../utils/format";

const DEMO_TRASH: TrashEntry[] = [
  {
    id: "tr_demo_1",
    root: "sd",
    original_path: "/sd/Ryuichi Sakamoto/1996/02 - Rain.flac",
    name: "02 - Rain.flac",
    kind: "file",
    size: 31_200_000,
    deleted_at: 1766589000,
  },
];

export function TrashPage() {
  const { demoMode } = useAuth();
  const { lang, t, localizeToken } = useI18n();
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
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.loadFailed")
      );
    } finally {
      setLoading(false);
    }
  }, [demoMode, localizeToken, t]);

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
        setError(t("trash.conflictError"));
      } else {
        setError(
          err instanceof ApiError
            ? localizeToken(err.message)
            : t("trash.restoreFailed")
        );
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
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("trash.emptyFailed")
      );
    }
  };

  return (
    <div className="page-stack">
      <div className="toolbar">
        <span className="tabular" style={{ fontSize: 13, color: "var(--c-dim)" }}>
          {t("trash.totalItems", { count: items.length })}
        </span>
        <div className="toolbar-group">
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => void loadTrash()}
          >
            <RefreshCw size={13} className={loading ? "spin" : undefined} />
            {t("common.refresh")}
          </button>
          <button
            type="button"
            className="btn btn-sm btn-danger"
            disabled={items.length === 0 || demoMode}
            onClick={() => void handleEmpty()}
            onBlur={() => setConfirmEmpty(false)}
          >
            <Trash2 size={13} />
            {confirmEmpty ? t("trash.confirmEmpty") : t("trash.emptyTrash")}
          </button>
        </div>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      <section className="table-card">
        <div className="table-scroll">
          <table className="data-table">
            <thead>
              <tr>
                <th>{t("trash.colOriginalPath")}</th>
                <th>{t("trash.colVolume")}</th>
                <th className="cell-right">{t("trash.colSize")}</th>
                <th className="cell-right">{t("trash.colDeletedAt")}</th>
                <th className="cell-right">{t("trash.colActions")}</th>
              </tr>
            </thead>
            <tbody>
              {items.length === 0 ? (
                <tr>
                  <td colSpan={5} className="empty-state">
                    {loading ? t("common.loading") : t("trash.emptyState")}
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
                      {formatEpoch(item.deleted_at, lang)}
                    </td>
                    <td className="cell-right">
                      {conflictId === item.id ? (
                        <button
                          type="button"
                          className="btn btn-sm btn-danger"
                          onClick={() => void handleRestore(item.id, true)}
                        >
                          {t("trash.overwriteRestore")}
                        </button>
                      ) : (
                        <button
                          type="button"
                          className="btn btn-sm"
                          onClick={() => void handleRestore(item.id, false)}
                          disabled={demoMode}
                        >
                          <RotateCcw size={13} />
                          {t("trash.restore")}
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
