import { useCallback, useEffect, useMemo, useState } from "react";
import { useNavigate } from "react-router";
import {
  AlertTriangle,
  BatteryCharging,
  ChevronRight,
  FolderUp,
  Lock,
  Radio,
  RefreshCw,
  Trash2,
  Wifi,
} from "lucide-react";
import { api, ApiError } from "../api/client";
import { useAuth } from "../context/AuthContext";
import { useTransfer } from "../context/TransferContext";
import {
  buildScenarios,
  type OverviewSnapshot,
  type PrototypeScenarioId,
} from "../data/mockDevice";
import { useI18n } from "../i18n";
import { formatBytes, formatCountdown, formatEpoch } from "../utils/format";

interface HomePageProps {
  scenario: PrototypeScenarioId;
  onChangeScenario: (id: PrototypeScenarioId) => void;
  demoSnapshot: OverviewSnapshot;
}

export function HomePage({
  scenario,
  onChangeScenario,
  demoSnapshot,
}: HomePageProps) {
  const { status, me, demoMode, refreshAuth } = useAuth();
  const { syncRunning, syncProgress } = useTransfer();
  const { lang, t, localizeToken } = useI18n();
  const navigate = useNavigate();

  const [liveSnapshot, setLiveSnapshot] = useState<OverviewSnapshot | null>(
    null
  );
  const [scanning, setScanning] = useState(false);
  const [scanLabel, setScanLabel] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const scenarios = useMemo(() => buildScenarios(t), [t]);

  const loadLiveOverview = useCallback(async () => {
    if (demoMode || !status || !me) return;
    setError(null);
    const [storageRes, statsRes, plRes, syncRes, trashRes, sessRes] =
      await Promise.allSettled([
        api.getStorage(),
        api.getLibraryStats(),
        api.listPlaylists(),
        api.getSyncStatus(),
        api.listTrash(),
        api.listSessions(),
      ]);

    const storage =
      storageRes.status === "fulfilled" ? storageRes.value : null;
    const stats = statsRes.status === "fulfilled" ? statsRes.value : null;
    const playlists = plRes.status === "fulfilled" ? plRes.value.playlists : [];
    const sync = syncRes.status === "fulfilled" ? syncRes.value : null;
    const trash = trashRes.status === "fulfilled" ? trashRes.value.items : [];
    const sessions =
      sessRes.status === "fulfilled" ? sessRes.value.sessions : [];

    const sdTrash = trash.filter((item) => item.root === "sd").length;
    const intTrash = trash.filter((item) => item.root === "internal").length;

    const host = me.hostname ? `${me.hostname}.local` : window.location.hostname;
    const port = Number(window.location.port) || 8080;

    const volumes = storage
      ? [
          {
            id: "sd" as const,
            label: t("volume.sd"),
            mountPath: storage.roots.sd.fs_path,
            fsType: "SD",
            mounted: storage.roots.sd.mounted,
            writable: storage.roots.sd.writable,
            totalBytes: storage.roots.sd.total_bytes,
            usedBytes: storage.roots.sd.used_bytes,
            freeBytes: storage.roots.sd.available_bytes,
            trashItems: sdTrash,
          },
          {
            id: "internal" as const,
            label: t("volume.internal"),
            mountPath: storage.roots.internal.fs_path,
            fsType: "VFAT",
            mounted: storage.roots.internal.mounted,
            writable: storage.roots.internal.writable,
            totalBytes: storage.roots.internal.total_bytes,
            usedBytes: storage.roots.internal.used_bytes,
            freeBytes: storage.roots.internal.available_bytes,
            trashItems: intTrash,
          },
        ]
      : [];

    const activeSync = sync?.active_session;
    setScanning(Boolean(stats?.summary.scanning));

    setLiveSnapshot({
      source: "live",
      model: status.model,
      serial: status.serial,
      hostname: host,
      ipAddress: me.lan_ip || window.location.hostname,
      port,
      apiVersion: status.api,
      mode: status.mode === "tunnel" ? "tunnel" : "lan",
      highSecurity: status.auth.high_security,
      storageState: storage?.quiescing || sync?.quiescing ? "quiesced" : "ready",
      avahiPublished: status.mode === "lan",
      library: {
        tracks: stats?.summary.total ?? 0,
        albums: 0,
        artists: 0,
        playlists: playlists.length,
        totalDurationHours: Number(
          ((stats?.total_duration_s ?? 0) / 3600).toFixed(1)
        ),
        lastScanLabel: stats?.summary.scanning
          ? t("home.scanProgress", {
              done: stats.summary.scan_done,
              total: stats.summary.scan_total,
            })
          : t("home.indexed"),
      },
      volumes,
      sync: activeSync
        ? {
            active: true,
            syncId: activeSync.sync_id,
            clientName: activeSync.label,
            completedFiles: activeSync.mutated_files,
            totalFiles: activeSync.mutated_files + (sync?.active_uploads ?? 0),
            uploadedBytes: 0,
            totalBytes: 0,
            currentFile: `/${activeSync.root}`,
          }
        : {
            active: false,
            completedFiles: 0,
            totalFiles: 0,
            uploadedBytes: 0,
            totalBytes: 0,
          },
      lastSyncSummary:
        sync && sync.active_uploads > 0
          ? t("home.activeUploads", { count: sync.active_uploads })
          : t("common.idle"),
      clients: sessions.map((s) => ({
        id: s.id,
        name: s.label,
        kind: s.kind,
        scopes: s.scopes,
        lastSeen: formatEpoch(s.last_used_at, lang),
        current: s.id === me.session_id,
      })),
    });
  }, [demoMode, status, me, lang, t]);

  useEffect(() => {
    void loadLiveOverview();
  }, [loadLiveOverview]);

  useEffect(() => {
    if (!scanning || demoMode) return;
    let alive = true;
    const timer = window.setInterval(async () => {
      try {
        const job = await api.getJobStatus("library-scan");
        if (!alive) return;
        if (job.status === "running") {
          setScanLabel(
            job.total > 0
              ? t("home.scanProgress", { done: job.done, total: job.total })
              : t("home.scanning")
          );
        } else {
          setScanning(false);
          setScanLabel(t("common.justNow"));
          void loadLiveOverview();
        }
      } catch {
        if (alive) setScanning(false);
      }
    }, 1500);
    return () => {
      alive = false;
      window.clearInterval(timer);
    };
  }, [scanning, demoMode, loadLiveOverview, t]);

  const baseSnapshot = demoMode ? demoSnapshot : (liveSnapshot ?? demoSnapshot);
  const snapshot: OverviewSnapshot =
    !demoMode && syncRunning && syncProgress
      ? {
          ...baseSnapshot,
          sync: {
            active: true,
            syncId: syncProgress.syncId ?? baseSnapshot.sync.syncId,
            clientName: "webui-folder-sync",
            completedFiles: syncProgress.done,
            totalFiles: syncProgress.total,
            uploadedBytes: syncProgress.uploadedBytes,
            totalBytes: syncProgress.totalBytes,
            currentFile: syncProgress.current,
            rateMBps:
              syncProgress.speedBps > 0
                ? syncProgress.speedBps / (1024 * 1024)
                : undefined,
          },
        }
      : baseSnapshot;
  const isQuiesced = snapshot.storageState === "quiesced";
  const totalTrash = snapshot.volumes.reduce((sum, v) => sum + v.trashItems, 0);

  const handleScan = async () => {
    if (isQuiesced || scanning || snapshot.sync.active) return;
    if (demoMode) {
      setScanning(true);
      window.setTimeout(() => {
        setScanning(false);
        setScanLabel(t("common.justNow"));
      }, 900);
      return;
    }
    setError(null);
    try {
      await api.triggerScan();
      setScanning(true);
      setScanLabel(t("home.scanning"));
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("home.scanStartFailed")
      );
    }
  };

  const syncPercent =
    snapshot.sync.active && snapshot.sync.totalBytes > 0
      ? Math.min(
          100,
          Math.round((snapshot.sync.uploadedBytes / snapshot.sync.totalBytes) * 100)
        )
      : 0;

  return (
    <div className="home-stack">
      {error && <div className="banner banner-warn">{error}</div>}

      {/* 1. Device Hero */}
      <section className="hero-card" aria-label={t("home.ariaDevice")}>
        <div className="hero-top">
          <div className="hero-identity">
            <div className="walkman-glyph" aria-hidden="true">
              <div className="walkman-screen">
                <div className="walkman-bar" />
                <div className="walkman-bar-dim" />
              </div>
              <div className="walkman-chin">
                <div className="walkman-chin-dot" />
              </div>
            </div>

            <div className="hero-meta">
              <div className="hero-title-row">
                <h2 className="hero-model">{snapshot.model}</h2>
                <span className="mono hero-serial">#{snapshot.serial}</span>
                <span
                  className={`pill ${
                    isQuiesced
                      ? "pill-warn"
                      : snapshot.sync.active
                      ? "pill-accent"
                      : "pill-ok"
                  }`}
                >
                  <span
                    className={`status-dot${
                      snapshot.sync.active ? " pulse-dot" : ""
                    }`}
                  />
                  {isQuiesced
                    ? t("home.statusUms")
                    : snapshot.sync.active
                    ? t("home.statusSyncing")
                    : t("home.statusReady")}
                </span>
                {snapshot.sync.active && snapshot.sync.leaseRemainingSec != null && (
                  <span className="pill tabular">
                    <BatteryCharging size={12} />
                    {formatCountdown(snapshot.sync.leaseRemainingSec)}
                  </span>
                )}
              </div>

              <div className="hero-endpoints mono">
                <span className="endpoint-item">
                  <Radio size={12} />
                  {snapshot.avahiPublished
                    ? `${snapshot.hostname}:${snapshot.port}`
                    : `127.0.0.1:${snapshot.port}`}
                </span>
                {snapshot.mode === "lan" && (
                  <span className="endpoint-item">
                    <Wifi size={12} />
                    {snapshot.ipAddress}:{snapshot.port}
                  </span>
                )}
              </div>
            </div>
          </div>

          <div className="hero-actions">
            <button
              type="button"
              className="btn btn-primary"
              onClick={() => navigate("/files")}
              disabled={isQuiesced}
            >
              <FolderUp size={14} />
              {t("home.uploadMusic")}
            </button>
            <button
              type="button"
              className="btn"
              onClick={() => void handleScan()}
              disabled={isQuiesced || scanning || snapshot.sync.active}
            >
              <RefreshCw size={14} className={scanning ? "spin" : undefined} />
              {scanning ? t("home.scanning") : t("home.scanLibrary")}
            </button>
          </div>
        </div>

        {isQuiesced && (
          <div className="hero-notice hero-notice-warn">
            <span className="hero-notice-text">
              <AlertTriangle size={14} />
              {t("home.umsNotice")}
            </span>
          </div>
        )}

        {!isQuiesced && snapshot.mode === "tunnel" && (
          <div className="hero-notice">
            <span className="hero-notice-text">
              <Lock size={13} />
              {t("home.tunnelNotice")}
            </span>
            <code className="hero-cmd mono">
              ssh -L 8080:127.0.0.1:8080 walkman
            </code>
          </div>
        )}
      </section>

      {/* 2. Compact Stats Strip */}
      <section className="stat-strip" aria-label={t("home.ariaStats")}>
        <button
          type="button"
          className="card stat-card"
          onClick={() => navigate("/library")}
        >
          <span className="stat-label">{t("home.statLibrary")}</span>
          <span className="stat-value tabular">
            {snapshot.library.tracks.toLocaleString("en-US")}
            <span className="stat-unit">{t("home.statTracksUnit")}</span>
          </span>
          <span className="stat-meta tabular">
            {snapshot.library.albums > 0
              ? t("home.statAlbumsArtists", {
                  albums: snapshot.library.albums,
                  artists: snapshot.library.artists,
                })
              : ""}
            {snapshot.library.totalDurationHours} h
          </span>
        </button>

        <button
          type="button"
          className="card stat-card"
          onClick={() => navigate("/playlists")}
        >
          <span className="stat-label">{t("home.statPlaylists")}</span>
          <span className="stat-value tabular">
            {snapshot.library.playlists}
            <span className="stat-unit">{t("home.statPlaylistsUnit")}</span>
          </span>
          <span className="stat-meta tabular">
            {scanLabel ?? snapshot.library.lastScanLabel}
          </span>
        </button>

        <button
          type="button"
          className="card stat-card"
          onClick={() => navigate("/security")}
        >
          <span className="stat-label">{t("home.statCredentials")}</span>
          <span className="stat-value tabular">
            {snapshot.clients.length}
            <span className="stat-unit">{t("home.statActiveUnit")}</span>
          </span>
          <span className="stat-meta">
            {t("home.statClientBreakdown", {
              browsers: snapshot.clients.filter((c) => c.kind === "browser").length,
              agents: snapshot.clients.filter((c) => c.kind === "agent").length,
            })}
          </span>
        </button>
      </section>

      {/* 3. Main Two-Column Grid */}
      <div className="home-grid">
        <div className="col-stack">
          <section className="card" aria-label={t("home.ariaStorage")}>
            <div className="card-header">
              <h3 className="card-title">{t("home.storageTitle")}</h3>
              <button
                type="button"
                className="btn btn-sm btn-ghost"
                onClick={() => navigate("/trash")}
                disabled={isQuiesced}
              >
                <Trash2 size={13} />
                {t("home.trashCount", { count: totalTrash })}
              </button>
            </div>

            <div className="vol-list">
              {snapshot.volumes.map((vol) => {
                const pct =
                  vol.totalBytes > 0
                    ? Math.round((vol.usedBytes / vol.totalBytes) * 100)
                    : 0;
                const fillClass = !vol.mounted
                  ? "meter-fill meter-fill-warn"
                  : vol.id === "internal"
                  ? "meter-fill meter-fill-scope"
                  : "meter-fill";

                return (
                  <div className="vol-item" key={vol.id}>
                    <div className="vol-top">
                      <div className="vol-name-wrap">
                        <span className="vol-name">{vol.label}</span>
                        <span className="vol-path mono">/{vol.id}</span>
                        <span className="vol-fs mono">
                          {vol.mounted
                            ? vol.writable
                              ? vol.fsType
                              : t("home.readOnly")
                            : t("home.unmounted")}
                        </span>
                      </div>
                      <button
                        type="button"
                        className="vol-link"
                        onClick={() => navigate("/files")}
                        disabled={!vol.mounted}
                      >
                        {vol.mounted ? t("home.browse") : t("home.ejected")}
                        {vol.mounted && <ChevronRight size={13} />}
                      </button>
                    </div>

                    <div
                      className="meter-track"
                      role="progressbar"
                      aria-valuenow={pct}
                      aria-valuemin={0}
                      aria-valuemax={100}
                      aria-label={vol.label}
                    >
                      <div className={fillClass} style={{ width: `${pct}%` }} />
                    </div>

                    <div className="vol-foot tabular">
                      <span>
                        {formatBytes(vol.usedBytes)} / {formatBytes(vol.totalBytes)}
                      </span>
                      <span className="vol-free">
                        {t("home.freeSpace", { size: formatBytes(vol.freeBytes) })}
                      </span>
                    </div>
                  </div>
                );
              })}
            </div>
          </section>

          <section className="card" aria-label={t("home.ariaSync")}>
            <div className="card-header">
              <h3 className="card-title">{t("home.syncTitle")}</h3>
              <button
                type="button"
                className="btn btn-sm btn-ghost"
                onClick={() => navigate("/sync")}
                disabled={isQuiesced}
              >
                {t("home.details")}
                <ChevronRight size={13} />
              </button>
            </div>

            {snapshot.sync.active ? (
              <div className="sync-active-box">
                <div className="sync-active-head">
                  <span className="sync-title-inline">
                    <RefreshCw
                      size={14}
                      className="spin"
                      style={{ color: "var(--c-accent)" }}
                    />
                    <span className="mono">{snapshot.sync.syncId}</span>
                    {snapshot.sync.clientName && (
                      <span className="sync-client-name">
                        · {snapshot.sync.clientName}
                      </span>
                    )}
                  </span>
                  <span
                    className="mono tabular"
                    style={{ fontSize: 12.5, color: "var(--c-accent)" }}
                  >
                    {snapshot.sync.totalFiles > 0
                      ? `${snapshot.sync.completedFiles}/${snapshot.sync.totalFiles}`
                      : t("home.syncFilesCount", {
                          count: snapshot.sync.completedFiles,
                        })}
                    {syncPercent > 0 ? ` · ${syncPercent}%` : ""}
                  </span>
                </div>

                {syncPercent > 0 && (
                  <div className="meter-track">
                    <div
                      className="meter-fill"
                      style={{ width: `${syncPercent}%` }}
                    />
                  </div>
                )}

                {snapshot.sync.currentFile && (
                  <div className="sync-file mono">{snapshot.sync.currentFile}</div>
                )}

                {snapshot.sync.totalBytes > 0 && (
                  <div className="sync-meta-row tabular">
                    <span>
                      {formatBytes(snapshot.sync.uploadedBytes)} /{" "}
                      {formatBytes(snapshot.sync.totalBytes)}
                    </span>
                    {snapshot.sync.rateMBps != null && (
                      <span>{snapshot.sync.rateMBps.toFixed(2)} MB/s</span>
                    )}
                    <span>SHA-256</span>
                  </div>
                )}
              </div>
            ) : (
              <div className="kv-list">
                <div className="kv-row">
                  <span className="kv-label">{t("home.syncState")}</span>
                  <span className="kv-val tabular">{snapshot.lastSyncSummary}</span>
                </div>
                <div className="kv-row">
                  <span className="kv-label">{t("home.syncLease")}</span>
                  <span className="kv-val">{t("common.idle")}</span>
                </div>
              </div>
            )}
          </section>
        </div>

        <div className="col-stack">
          <section className="card" aria-label={t("home.ariaAccess")}>
            <div className="card-header">
              <h3 className="card-title">{t("home.accessTitle")}</h3>
            </div>

            <div className="kv-list">
              <div className="kv-row">
                <span className="kv-label">mDNS</span>
                <span className="kv-val mono">
                  {snapshot.avahiPublished
                    ? snapshot.hostname
                    : t("home.mdnsNotPublished")}
                </span>
              </div>
              <div className="kv-row">
                <span className="kv-label">REST</span>
                <span className="kv-val mono">/api/v1</span>
              </div>
              <div className="kv-row">
                <span className="kv-label">MCP</span>
                <span className="kv-val mono">POST /mcp</span>
              </div>
              <div className="kv-row">
                <span className="kv-label">{t("home.deviceConfirm")}</span>
                <span className="kv-val">
                  {snapshot.highSecurity
                    ? t("home.highSecurity")
                    : t("home.standardSecurity")}
                </span>
              </div>
            </div>
          </section>

          <section className="card" aria-label={t("home.ariaClients")}>
            <div className="card-header">
              <h3 className="card-title">{t("home.activeClientsTitle")}</h3>
              <button
                type="button"
                className="btn btn-sm btn-ghost"
                onClick={() => navigate("/security")}
              >
                {t("home.manage")}
                <ChevronRight size={13} />
              </button>
            </div>

            <div>
              {snapshot.clients.length === 0 ? (
                <div className="empty-state" style={{ padding: "16px 0" }}>
                  {t("home.noRecords")}
                </div>
              ) : (
                snapshot.clients.slice(0, 5).map((client) => (
                  <div className="client-row" key={client.id}>
                    <div style={{ minWidth: 0 }}>
                      <div className="client-name">{client.name}</div>
                      <div className="client-meta mono">
                        {client.scopes.join(", ")} · {client.lastSeen}
                      </div>
                    </div>
                    <span
                      className={`pill ${client.current ? "pill-accent" : ""}`}
                    >
                      {client.current
                        ? t("common.current")
                        : client.kind === "browser"
                        ? "Web"
                        : "Token"}
                    </span>
                  </div>
                ))
              )}
            </div>
          </section>
        </div>
      </div>

      {/* Show offline demo switcher only when no live musicos-webd is connected */}
      {demoMode && (
        <footer className="proto-bar" aria-label={t("home.ariaPreview")}>
          <span className="proto-label">{t("home.previewBar")}</span>
          <div className="proto-controls">
            {(Object.keys(scenarios) as PrototypeScenarioId[]).map((id) => (
              <button
                key={id}
                type="button"
                className={`seg-btn${scenario === id ? " active" : ""}`}
                onClick={() => onChangeScenario(id)}
              >
                {scenarios[id].label}
              </button>
            ))}
            <button
              type="button"
              className="seg-btn"
              onClick={() => void refreshAuth()}
            >
              {t("home.retryConnect")}
            </button>
          </div>
        </footer>
      )}
    </div>
  );
}
