import { useCallback, useEffect, useState } from "react";
import { RefreshCw, Search, X } from "lucide-react";
import {
  api,
  ApiError,
  type LibraryAlbum,
  type LibraryArtist,
  type LibraryTrack,
} from "../api/client";
import { useAuth } from "../context/AuthContext";
import { formatDuration } from "../utils/format";

type LibraryTab = "tracks" | "albums" | "artists";
const PAGE_SIZE = 100;

const DEMO_TRACKS: LibraryTrack[] = [
  { id: 1, title: "Merry Christmas Mr. Lawrence", artist: "坂本龍一", album: "1996", duration: 287, path: "/contents_ext/MUSIC/坂本龍一/1996/10.flac" },
  { id: 2, title: "First Love", artist: "宇多田ヒカル", album: "First Love", duration: 257, path: "/contents_ext/MUSIC/宇多田ヒカル/First Love/01.flac" },
];

export function LibraryPage() {
  const { demoMode } = useAuth();
  const [tab, setTab] = useState<LibraryTab>("tracks");
  const [query, setQuery] = useState("");
  const [albumFilter, setAlbumFilter] = useState<string | null>(null);
  const [artistFilter, setArtistFilter] = useState<string | null>(null);
  const [offset, setOffset] = useState(0);

  const [tracks, setTracks] = useState<LibraryTrack[]>([]);
  const [albums, setAlbums] = useState<LibraryAlbum[]>([]);
  const [artists, setArtists] = useState<LibraryArtist[]>([]);
  const [total, setTotal] = useState(0);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const [scanStatus, setScanStatus] = useState<{
    running: boolean;
    done: number;
    total: number;
  }>({ running: false, done: 0, total: 0 });

  const loadData = useCallback(async () => {
    if (demoMode) {
      setTracks(DEMO_TRACKS);
      setAlbums([
        { album: "1996", album_artist: "坂本龍一", track_count: 16, total_duration_s: 4320 },
        { album: "First Love", album_artist: "宇多田ヒカル", track_count: 12, total_duration_s: 3290 },
      ]);
      setArtists([
        { artist: "坂本龍一", track_count: 42, album_count: 4 },
        { artist: "宇多田ヒカル", track_count: 38, album_count: 3 },
      ]);
      setTotal(2);
      setError(null);
      return;
    }

    setLoading(true);
    setError(null);
    try {
      if (tab === "tracks") {
        const res = await api.listTracks({
          query: query.trim() || undefined,
          album: albumFilter ?? undefined,
          artist: artistFilter ?? undefined,
          offset,
          limit: PAGE_SIZE,
        });
        setTracks(res.tracks);
        setTotal(res.total);
      } else if (tab === "albums") {
        const res = await api.listAlbums(query.trim() || undefined, offset, PAGE_SIZE);
        setAlbums(res.albums);
        setTotal(res.total);
      } else {
        const res = await api.listArtists(query.trim() || undefined, offset, PAGE_SIZE);
        setArtists(res.artists);
        setTotal(res.total);
      }
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "加载失败");
    } finally {
      setLoading(false);
    }
  }, [demoMode, tab, query, albumFilter, artistFilter, offset]);

  useEffect(() => {
    void loadData();
  }, [loadData]);

  useEffect(() => {
    if (!scanStatus.running || demoMode) return;
    let alive = true;
    const timer = window.setInterval(async () => {
      try {
        const job = await api.getJobStatus("library-scan");
        if (!alive) return;
        const running = job.status === "running";
        setScanStatus({ running, done: job.done, total: job.total });
        if (!running) {
          void loadData();
        }
      } catch {
        if (alive) setScanStatus((s) => ({ ...s, running: false }));
      }
    }, 1500);
    return () => {
      alive = false;
      window.clearInterval(timer);
    };
  }, [scanStatus.running, demoMode, loadData]);

  const handleTriggerScan = async () => {
    if (demoMode) return;
    setError(null);
    try {
      await api.triggerScan();
      setScanStatus({ running: true, done: 0, total: 0 });
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "扫描启动失败");
    }
  };

  return (
    <div className="page-stack">
      <div className="toolbar">
        <div className="toolbar-group">
          <div className="tab-bar" role="tablist">
            {(
              [
                ["tracks", "曲目"],
                ["albums", "专辑"],
                ["artists", "艺术家"],
              ] as const
            ).map(([id, label]) => (
              <button
                key={id}
                type="button"
                className={`tab-btn${tab === id ? " active" : ""}`}
                onClick={() => {
                  setTab(id);
                  setOffset(0);
                }}
              >
                {label}
              </button>
            ))}
          </div>

          <div className="search-wrap">
            <Search size={14} />
            <input
              className="input"
              placeholder="搜索标题 / 艺术家 / 专辑"
              value={query}
              onChange={(e) => {
                setQuery(e.target.value);
                setOffset(0);
              }}
            />
          </div>

          {albumFilter && (
            <span className="pill pill-accent">
              专辑：{albumFilter}
              <button
                type="button"
                style={{ border: 0, background: "transparent", padding: 0, display: "inline-flex" }}
                onClick={() => setAlbumFilter(null)}
                aria-label="清除专辑筛选"
              >
                <X size={12} />
              </button>
            </span>
          )}

          {artistFilter && (
            <span className="pill pill-accent">
              艺术家：{artistFilter}
              <button
                type="button"
                style={{ border: 0, background: "transparent", padding: 0, display: "inline-flex" }}
                onClick={() => setArtistFilter(null)}
                aria-label="清除艺术家筛选"
              >
                <X size={12} />
              </button>
            </span>
          )}
        </div>

        <button
          type="button"
          className="btn"
          onClick={() => void handleTriggerScan()}
          disabled={scanStatus.running || demoMode}
        >
          <RefreshCw size={14} className={scanStatus.running ? "spin" : undefined} />
          {scanStatus.running
            ? scanStatus.total > 0
              ? `扫描 ${scanStatus.done}/${scanStatus.total}`
              : "扫描中…"
            : "扫描曲库"}
        </button>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      <section className="table-card">
        <div className="table-scroll">
          {tab === "tracks" && (
            <table className="data-table">
              <thead>
                <tr>
                  <th>标题</th>
                  <th>艺术家</th>
                  <th>专辑</th>
                  <th className="cell-right">时长</th>
                </tr>
              </thead>
              <tbody>
                {tracks.length === 0 ? (
                  <tr>
                    <td colSpan={4} className="empty-state">
                      {loading ? "加载中…" : "暂无曲目"}
                    </td>
                  </tr>
                ) : (
                  tracks.map((t, idx) => (
                    <tr key={t.id ?? t.path ?? idx}>
                      <td>
                        <div className="cell-main">
                          <span className="cell-ellipsis">{t.title || t.path || "—"}</span>
                        </div>
                      </td>
                      <td className="cell-ellipsis">{t.artist || "—"}</td>
                      <td className="cell-ellipsis" style={{ color: "var(--c-dim)" }}>
                        {t.album || "—"}
                      </td>
                      <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                        {formatDuration(t.duration)}
                      </td>
                    </tr>
                  ))
                )}
              </tbody>
            </table>
          )}

          {tab === "albums" && (
            <table className="data-table">
              <thead>
                <tr>
                  <th>专辑</th>
                  <th>艺术家</th>
                  <th className="cell-right">曲目</th>
                  <th className="cell-right">总时长</th>
                </tr>
              </thead>
              <tbody>
                {albums.length === 0 ? (
                  <tr>
                    <td colSpan={4} className="empty-state">
                      {loading ? "加载中…" : "暂无专辑"}
                    </td>
                  </tr>
                ) : (
                  albums.map((a) => (
                    <tr
                      key={a.album}
                      className="clickable"
                      onClick={() => {
                        setAlbumFilter(a.album);
                        setArtistFilter(null);
                        setTab("tracks");
                        setOffset(0);
                      }}
                    >
                      <td style={{ color: "var(--c-strong)", fontWeight: 500 }}>{a.album}</td>
                      <td>{a.album_artist}</td>
                      <td className="cell-right mono tabular">{a.track_count}</td>
                      <td className="cell-right mono tabular" style={{ color: "var(--c-dim)" }}>
                        {formatDuration(a.total_duration_s)}
                      </td>
                    </tr>
                  ))
                )}
              </tbody>
            </table>
          )}

          {tab === "artists" && (
            <table className="data-table">
              <thead>
                <tr>
                  <th>艺术家</th>
                  <th className="cell-right">专辑</th>
                  <th className="cell-right">曲目</th>
                </tr>
              </thead>
              <tbody>
                {artists.length === 0 ? (
                  <tr>
                    <td colSpan={3} className="empty-state">
                      {loading ? "加载中…" : "暂无艺术家"}
                    </td>
                  </tr>
                ) : (
                  artists.map((a) => (
                    <tr
                      key={a.artist}
                      className="clickable"
                      onClick={() => {
                        setArtistFilter(a.artist);
                        setAlbumFilter(null);
                        setTab("tracks");
                        setOffset(0);
                      }}
                    >
                      <td style={{ color: "var(--c-strong)", fontWeight: 500 }}>{a.artist}</td>
                      <td className="cell-right mono tabular">{a.album_count}</td>
                      <td className="cell-right mono tabular">{a.track_count}</td>
                    </tr>
                  ))
                )}
              </tbody>
            </table>
          )}
        </div>

        <div className="pagination tabular">
          <span>共 {total} 条</span>
          <div className="toolbar-group">
            <button
              type="button"
              className="btn btn-sm"
              disabled={offset === 0}
              onClick={() => setOffset((o) => Math.max(0, o - PAGE_SIZE))}
            >
              上一页
            </button>
            <button
              type="button"
              className="btn btn-sm"
              disabled={offset + PAGE_SIZE >= total}
              onClick={() => setOffset((o) => o + PAGE_SIZE)}
            >
              下一页
            </button>
          </div>
        </div>
      </section>
    </div>
  );
}
