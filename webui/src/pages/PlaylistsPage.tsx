import { useCallback, useEffect, useState } from "react";
import {
  ArrowDown,
  ArrowUp,
  Plus,
  Save,
  Trash2,
  X,
} from "lucide-react";
import {
  api,
  ApiError,
  type PlaylistDetail,
  type PlaylistSummary,
  type RootName,
} from "../api/client";
import { useAuth } from "../context/AuthContext";
import { useI18n } from "../i18n";

const DEMO_PLAYLISTS: PlaylistSummary[] = [
  { name: "Night Drive", path: "/sd/Playlists/Night Drive.m3u", root: "sd", track_count: 2 },
  { name: "Piano Works", path: "/sd/Playlists/Piano Works.m3u", root: "sd", track_count: 1 },
];

export function PlaylistsPage() {
  const { demoMode } = useAuth();
  const { t, localizeToken } = useI18n();
  const [list, setList] = useState<PlaylistSummary[]>([]);
  const [selectedName, setSelectedName] = useState<string | null>(null);
  const [detail, setDetail] = useState<PlaylistDetail | null>(null);
  const [tracks, setTracks] = useState<string[]>([]);
  const [dirty, setDirty] = useState(false);
  const [newTrack, setNewTrack] = useState("");
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const [createOpen, setCreateOpen] = useState(false);
  const [createName, setCreateName] = useState("");
  const [createRoot, setCreateRoot] = useState<RootName>("sd");

  const loadList = useCallback(async () => {
    if (demoMode) {
      setList(DEMO_PLAYLISTS);
      if (!selectedName && DEMO_PLAYLISTS.length > 0) {
        setSelectedName(DEMO_PLAYLISTS[0].name);
      }
      return;
    }
    setError(null);
    try {
      const res = await api.listPlaylists();
      setList(res.playlists);
      if (
        res.playlists.length > 0 &&
        (!selectedName || !res.playlists.some((p) => p.name === selectedName))
      ) {
        setSelectedName(res.playlists[0].name);
      } else if (res.playlists.length === 0) {
        setSelectedName(null);
        setDetail(null);
        setTracks([]);
      }
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.loadFailed")
      );
    }
  }, [demoMode, localizeToken, selectedName, t]);

  useEffect(() => {
    void loadList();
  }, [loadList]);

  useEffect(() => {
    if (!selectedName) {
      setDetail(null);
      setTracks([]);
      setDirty(false);
      return;
    }
    if (demoMode) {
      const demoTracks =
        selectedName === "Night Drive"
          ? [
              "/sd/Ryuichi Sakamoto/1996/10 - Merry Christmas Mr. Lawrence.flac",
              "/sd/Hikaru Utada/First Love/01 - First Love.flac",
            ]
          : ["/sd/Ryuichi Sakamoto/1996/01 - A Day a Gorilla Gives a Banana.flac"];
      setDetail({
        name: selectedName,
        path: `/sd/Playlists/${selectedName}.m3u`,
        root: "sd",
        tracks: demoTracks,
      });
      setTracks(demoTracks);
      setDirty(false);
      return;
    }

    let alive = true;
    setError(null);
    api
      .getPlaylist(selectedName)
      .then((res) => {
        if (!alive) return;
        setDetail(res);
        setTracks(res.tracks);
        setDirty(false);
      })
      .catch((err) => {
        if (!alive) return;
        setError(
          err instanceof ApiError
            ? localizeToken(err.message)
            : t("common.readFailed")
        );
      });
    return () => {
      alive = false;
    };
  }, [selectedName, demoMode, localizeToken, t]);

  const moveTrack = (index: number, delta: -1 | 1) => {
    const next = index + delta;
    if (next < 0 || next >= tracks.length) return;
    setTracks((prev) => {
      const copy = [...prev];
      const [item] = copy.splice(index, 1);
      copy.splice(next, 0, item);
      return copy;
    });
    setDirty(true);
  };

  const removeTrack = (index: number) => {
    setTracks((prev) => prev.filter((_, i) => i !== index));
    setDirty(true);
  };

  const appendTrack = () => {
    const clean = newTrack.trim();
    if (!clean) return;
    setTracks((prev) => [...prev, clean]);
    setNewTrack("");
    setDirty(true);
  };

  const handleSave = async () => {
    if (!detail || demoMode) return;
    setSaving(true);
    setError(null);
    try {
      const updated = await api.putPlaylist(detail.name, tracks, detail.root);
      setDetail(updated);
      setTracks(updated.tracks);
      setDirty(false);
      void loadList();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
    } finally {
      setSaving(false);
    }
  };

  const handleDelete = async () => {
    if (!detail || demoMode) return;
    setError(null);
    try {
      await api.deletePlaylist(detail.name);
      setSelectedName(null);
      void loadList();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.deleteFailed")
      );
    }
  };

  const handleCreate = async () => {
    const clean = createName.trim();
    if (!clean || demoMode) return;
    setError(null);
    try {
      const created = await api.putPlaylist(clean, [], createRoot);
      setCreateOpen(false);
      setCreateName("");
      setSelectedName(created.name);
      void loadList();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.createFailed")
      );
    }
  };

  return (
    <div className="page-stack">
      {error && <div className="banner banner-warn">{error}</div>}

      <div className="split-grid">
        <section className="card">
          <div className="card-header">
            <h3 className="card-title">
              {t("playlists.titleCount", { count: list.length })}
            </h3>
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setCreateOpen(true)}
            >
              <Plus size={13} />
              {t("playlists.new")}
            </button>
          </div>

          <div className="list-stack">
            {list.length === 0 ? (
              <div className="empty-state" style={{ padding: "24px 8px" }}>
                {t("playlists.emptyList")}
              </div>
            ) : (
              list.map((pl) => (
                <button
                  key={pl.path}
                  type="button"
                  className={`list-item-btn${
                    selectedName === pl.name ? " active" : ""
                  }`}
                  onClick={() => setSelectedName(pl.name)}
                >
                  <span className="cell-ellipsis">{pl.name}</span>
                  <span className="mono tabular" style={{ fontSize: 11.5, color: "var(--c-dim)" }}>
                    {pl.track_count}
                  </span>
                </button>
              ))
            )}
          </div>
        </section>

        <section className="card">
          {!detail ? (
            <div className="empty-state">{t("playlists.selectPrompt")}</div>
          ) : (
            <div className="page-stack">
              <div className="toolbar">
                <div>
                  <h3 className="card-title">{detail.name}</h3>
                  <span className="mono" style={{ fontSize: 11.5, color: "var(--c-dim)" }}>
                    {detail.path}
                  </span>
                </div>
                <div className="toolbar-group">
                  <button
                    type="button"
                    className="btn btn-primary btn-sm"
                    onClick={() => void handleSave()}
                    disabled={!dirty || saving || demoMode}
                  >
                    <Save size={13} />
                    {saving ? t("common.saving") : t("common.save")}
                  </button>
                  <button
                    type="button"
                    className="btn btn-sm btn-danger"
                    onClick={() => void handleDelete()}
                    disabled={demoMode}
                  >
                    <Trash2 size={13} />
                    {t("common.delete")}
                  </button>
                </div>
              </div>

              <div className="toolbar">
                <input
                  className="input mono"
                  style={{ flex: 1, minWidth: 200 }}
                  placeholder={t("playlists.addTrackPlaceholder")}
                  value={newTrack}
                  onChange={(e) => setNewTrack(e.target.value)}
                  onKeyDown={(e) => {
                    if (e.key === "Enter") appendTrack();
                  }}
                />
                <button
                  type="button"
                  className="btn"
                  onClick={appendTrack}
                  disabled={!newTrack.trim()}
                >
                  <Plus size={14} />
                  {t("playlists.add")}
                </button>
              </div>

              <div className="table-card">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th style={{ width: 42 }}>#</th>
                      <th>{t("playlists.colPath")}</th>
                      <th className="cell-right">{t("playlists.colOrder")}</th>
                    </tr>
                  </thead>
                  <tbody>
                    {tracks.length === 0 ? (
                      <tr>
                        <td colSpan={3} className="empty-state">
                          {t("playlists.emptyTracks")}
                        </td>
                      </tr>
                    ) : (
                      tracks.map((tr, idx) => (
                        <tr key={`${tr}-${idx}`}>
                          <td className="mono tabular" style={{ color: "var(--c-dim)" }}>
                            {idx + 1}
                          </td>
                          <td className="mono cell-ellipsis">{tr}</td>
                          <td className="cell-right">
                            <div className="row-actions">
                              <button
                                type="button"
                                className="btn btn-sm btn-ghost"
                                onClick={() => moveTrack(idx, -1)}
                                disabled={idx === 0}
                                aria-label={t("playlists.moveUp")}
                              >
                                <ArrowUp size={13} />
                              </button>
                              <button
                                type="button"
                                className="btn btn-sm btn-ghost"
                                onClick={() => moveTrack(idx, 1)}
                                disabled={idx === tracks.length - 1}
                                aria-label={t("playlists.moveDown")}
                              >
                                <ArrowDown size={13} />
                              </button>
                              <button
                                type="button"
                                className="btn btn-sm btn-ghost"
                                onClick={() => removeTrack(idx)}
                                aria-label={t("playlists.remove")}
                              >
                                <X size={13} />
                              </button>
                            </div>
                          </td>
                        </tr>
                      ))
                    )}
                  </tbody>
                </table>
              </div>
            </div>
          )}
        </section>
      </div>

      {createOpen && (
        <div className="modal-scrim" onClick={() => setCreateOpen(false)}>
          <div className="modal-card" onClick={(e) => e.stopPropagation()}>
            <h3 className="card-title">{t("playlists.createModalTitle")}</h3>
            <div className="field">
              <label className="field-label" htmlFor="pl-name">
                {t("playlists.fieldName")}
              </label>
              <input
                id="pl-name"
                className="input"
                placeholder={t("playlists.namePlaceholder")}
                value={createName}
                onChange={(e) => setCreateName(e.target.value)}
                autoFocus
              />
            </div>
            <div className="field">
              <label className="field-label" htmlFor="pl-root">
                {t("playlists.fieldVolume")}
              </label>
              <select
                id="pl-root"
                className="select"
                value={createRoot}
                onChange={(e) => setCreateRoot(e.target.value as RootName)}
              >
                <option value="sd">{t("volume.sdPlaylists")}</option>
                <option value="internal">{t("volume.internalPlaylists")}</option>
              </select>
            </div>
            <div className="modal-foot">
              <button type="button" className="btn" onClick={() => setCreateOpen(false)}>
                {t("common.cancel")}
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={() => void handleCreate()}
                disabled={!createName.trim()}
              >
                {t("common.create")}
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
