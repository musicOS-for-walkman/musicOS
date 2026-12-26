import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import {
  Check,
  Copy,
  FileText,
  Headphones,
  Pencil,
  Plus,
  RefreshCw,
  RotateCcw,
  Save,
  Trash2,
  Upload,
} from "lucide-react";
import {
  api,
  ApiError,
  type EqProfileInfoDto,
  type EqStateDto,
} from "../api/client";
import { useAuth } from "../context/AuthContext";
import { useI18n } from "../i18n";
import {
  BUILTIN_PRESETS,
  EQ_BANDS,
  FILTER_TYPE_LABEL_KEYS,
  clamp,
  defaultBands,
  demoBands,
  eqComputeChain,
  formatAutoEqText,
  formatDb,
  formatHz,
  parseAutoEqText,
  type EqBand,
  type EqFilterType,
} from "../utils/eqMath";

const SVG_W = 860;
const SVG_H = 260;
const PAD_L = 44;
const PAD_R = 16;
const PAD_T = 16;
const PAD_B = 28;
const PLOT_W = SVG_W - PAD_L - PAD_R;
const PLOT_H = SVG_H - PAD_T - PAD_B;
const DB_MIN = -15;
const DB_MAX = 15;

const FREQ_TICKS = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];
const DB_TICKS = [12, 6, 0, -6, -12];

interface DemoProfileEntry {
  id: string;
  name: string;
  bands: EqBand[];
  preampAuto: boolean;
  preampManual: number;
}

const INITIAL_DEMO_PROFILES: DemoProfileEntry[] = [
  {
    id: "p0001",
    name: "HD 600",
    bands: demoBands(),
    preampAuto: true,
    preampManual: -3.0,
  },
  {
    id: "p0002",
    name: "WF-1000XM5",
    bands: [
      { index: 0, type: "low_shelf", fc: 90, q: 0.7, gain: -2.5, on: true },
      { index: 1, type: "peak", fc: 220, q: 1.1, gain: -1.5, on: true },
      { index: 2, type: "peak", fc: 2800, q: 1.4, gain: 2.2, on: true },
      { index: 3, type: "peak", fc: 6400, q: 2.0, gain: 1.5, on: true },
      { index: 4, type: "high_shelf", fc: 11000, q: 0.7, gain: 1.0, on: false },
    ],
    preampAuto: true,
    preampManual: -2.2,
  },
  {
    id: "p0003",
    name: "IE 900 (4.4)",
    bands: [
      { index: 0, type: "low_shelf", fc: 60, q: 0.7, gain: -1.5, on: true },
      { index: 1, type: "peak", fc: 2400, q: 1.3, gain: 3.0, on: true },
      { index: 2, type: "peak", fc: 7800, q: 3.2, gain: -3.5, on: true },
      { index: 3, type: "peak", fc: 4000, q: 1.0, gain: 0, on: false },
      { index: 4, type: "high_shelf", fc: 12000, q: 0.7, gain: 0, on: false },
    ],
    preampAuto: true,
    preampManual: -3.0,
  },
];

function freqToX(f: number): number {
  const t = Math.log10(clamp(f, 20, 20000) / 20) / 3;
  return PAD_L + t * PLOT_W;
}

function xToFreq(x: number): number {
  const t = clamp((x - PAD_L) / PLOT_W, 0, 1);
  return 20 * Math.pow(1000, t);
}

function dbToY(db: number): number {
  const t = (clamp(db, DB_MIN, DB_MAX) - DB_MIN) / (DB_MAX - DB_MIN);
  return PAD_T + (1 - t) * PLOT_H;
}

function yToDb(y: number): number {
  const t = 1 - clamp((y - PAD_T) / PLOT_H, 0, 1);
  return DB_MIN + t * (DB_MAX - DB_MIN);
}

function dtoToBands(dto: EqStateDto): EqBand[] {
  const base = defaultBands();
  for (const b of dto.bands) {
    if (b.index >= 0 && b.index < EQ_BANDS) {
      base[b.index] = {
        index: b.index,
        type: b.type,
        fc: b.fc,
        q: b.q,
        gain: b.gain,
        on: Boolean(b.on),
      };
    }
  }
  return base;
}

export function EqPage() {
  const { demoMode } = useAuth();
  const { t, localizeToken } = useI18n();
  const [bands, setBands] = useState<EqBand[]>(() =>
    demoMode ? demoBands() : defaultBands()
  );
  const [preampAuto, setPreampAuto] = useState(true);
  const [preampManual, setPreampManual] = useState(-3.0);
  const [family, setFamily] = useState(0);
  const [available, setAvailable] = useState(true);
  const [appliedComp, setAppliedComp] = useState(0);
  const [dirty, setDirty] = useState(false);

  // Multi-profile state
  const [demoStore, setDemoStore] = useState<DemoProfileEntry[]>(
    INITIAL_DEMO_PROFILES
  );
  const [profiles, setProfiles] = useState<EqProfileInfoDto[]>(() =>
    INITIAL_DEMO_PROFILES.map((p) => ({
      id: p.id,
      name: p.name,
      enabled: p.bands.filter((b) => b.on).length,
    }))
  );
  const [activeId, setActiveId] = useState<string>(demoMode ? "p0001" : "");
  const [profileModal, setProfileModal] = useState<"save_as" | "rename" | null>(
    null
  );
  const [profileNameInput, setProfileNameInput] = useState("");
  const [confirmDelete, setConfirmDelete] = useState(false);

  const [selected, setSelected] = useState(0);
  const [dragging, setDragging] = useState<number | null>(null);
  const [applying, setApplying] = useState(false);
  const [statusMsg, setStatusMsg] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const [ioModalOpen, setIoModalOpen] = useState(false);
  const [ioText, setIoText] = useState("");
  const [copied, setCopied] = useState(false);

  const svgRef = useRef<SVGSVGElement | null>(null);

  const loadEqAndProfiles = useCallback(async () => {
    if (demoMode) {
      setFamily(0);
      setAvailable(true);
      setAppliedComp(4.0);
      return;
    }
    setError(null);
    try {
      const [dto, profRes] = await Promise.all([
        api.getEq(),
        api.listEqProfiles().catch(() => null),
      ]);
      setBands(dtoToBands(dto));
      setPreampAuto(Boolean(dto.preamp_auto));
      setPreampManual(dto.preamp_db);
      setFamily(dto.family);
      setAvailable(dto.available);
      setAppliedComp(dto.applied_comp_db);
      setDirty(Boolean(dto.dirty));
      if (profRes) {
        setProfiles(profRes.profiles);
        setActiveId(profRes.active_id || dto.active_profile_id || "");
      } else if (dto.active_profile_id != null) {
        setActiveId(dto.active_profile_id);
      }
      if (!dto.available && dto.message) {
        setStatusMsg(localizeToken(dto.message));
      }
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("eq.readFailed")
      );
    }
  }, [demoMode, localizeToken, t]);

  useEffect(() => {
    void loadEqAndProfiles();
  }, [loadEqAndProfiles]);

  const chain = useMemo(
    () => eqComputeChain(bands, preampAuto, preampManual, family),
    [bands, preampAuto, preampManual, family]
  );

  const activeProfile = profiles.find((p) => p.id === activeId) ?? null;

  const updateBand = (index: number, patch: Partial<EqBand>) => {
    setBands((prev) =>
      prev.map((b, i) => (i === index ? { ...b, ...patch } : b))
    );
    setDirty(true);
  };

  const pollApplySeq = async (seq: number) => {
    for (let i = 0; i < 40; i++) {
      await new Promise((r) => window.setTimeout(r, 250));
      try {
        const res = await api.getEqApplyResult(seq);
        if (res.done) {
          if (res.ok) {
            setStatusMsg(
              res.message ? localizeToken(res.message) : t("eq.appliedHw")
            );
            setDirty(false);
            void loadEqAndProfiles();
          } else {
            setError(
              res.message ? localizeToken(res.message) : t("eq.hwWriteFailed")
            );
          }
          return;
        }
      } catch {
        break;
      }
    }
    void loadEqAndProfiles();
  };

  const pushCurveToDaemon = async (apply: boolean) => {
    return api.putEq({
      bands: bands.map((b) => ({
        index: b.index,
        type: b.type,
        fc: b.fc,
        q: b.q,
        gain: b.gain,
        on: b.on,
      })),
      preamp_auto: preampAuto,
      preamp_db: preampManual,
      apply,
    });
  };

  const handleApply = async () => {
    if (!chain.allValid || applying) return;
    if (demoMode) {
      if (activeId) {
        setDemoStore((prev) =>
          prev.map((p) =>
            p.id === activeId
              ? { ...p, bands: bands.map((b) => ({ ...b })), preampAuto, preampManual }
              : p
          )
        );
      }
      setStatusMsg(
        activeProfile
          ? t("eq.appliedSynced", { name: activeProfile.name })
          : t("eq.curveValid")
      );
      setDirty(false);
      return;
    }
    setApplying(true);
    setError(null);
    setStatusMsg(null);
    try {
      const res = await pushCurveToDaemon(true);
      if (res.apply?.seq) {
        await pollApplySeq(res.apply.seq);
      } else {
        setStatusMsg(t("common.saved"));
        setDirty(false);
      }
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("eq.writeFailed")
      );
    } finally {
      setApplying(false);
    }
  };

  const handleSelectProfile = async (id: string) => {
    if (!id || id === activeId || applying) return;
    setConfirmDelete(false);
    if (demoMode) {
      const found = demoStore.find((p) => p.id === id);
      if (!found) return;
      setActiveId(found.id);
      setBands(found.bands.map((b) => ({ ...b })));
      setPreampAuto(found.preampAuto);
      setPreampManual(found.preampManual);
      setDirty(false);
      setStatusMsg(t("eq.loadedProfile", { name: found.name }));
      return;
    }
    setApplying(true);
    setError(null);
    setStatusMsg(null);
    try {
      const res = await api.loadEqProfile(id, true);
      setActiveId(res.load.id);
      if (res.eq) {
        setBands(dtoToBands(res.eq));
        setPreampAuto(Boolean(res.eq.preamp_auto));
        setPreampManual(res.eq.preamp_db);
      }
      setDirty(false);
      if (res.load.queued && res.load.seq) {
        await pollApplySeq(res.load.seq);
      } else {
        setStatusMsg(t("eq.loadedProfile", { name: res.load.name }));
      }
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("eq.loadProfileFailed")
      );
    } finally {
      setApplying(false);
    }
  };

  const handleSaveCurrentProfile = async () => {
    if (!activeId || !chain.allValid || applying) return;
    if (demoMode) {
      setDemoStore((prev) =>
        prev.map((p) =>
          p.id === activeId
            ? { ...p, bands: bands.map((b) => ({ ...b })), preampAuto, preampManual }
            : p
        )
      );
      setProfiles((prev) =>
        prev.map((p) =>
          p.id === activeId
            ? { ...p, enabled: bands.filter((b) => b.on).length }
            : p
        )
      );
      setDirty(false);
      setStatusMsg(t("eq.savedProfile", { name: activeProfile?.name ?? activeId }));
      return;
    }
    setError(null);
    try {
      await pushCurveToDaemon(false);
      await api.updateEqProfile(activeId);
      setDirty(false);
      setStatusMsg(t("eq.savedProfile", { name: activeProfile?.name ?? activeId }));
      void loadEqAndProfiles();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("eq.saveProfileFailed")
      );
    }
  };

  const handleSubmitProfileModal = async () => {
    const clean = profileNameInput.trim();
    if (!clean) return;
    if (clean.length > 24) {
      setError(t("eq.nameTooLong"));
      return;
    }
    setError(null);

    if (profileModal === "save_as") {
      if (demoMode) {
        if (demoStore.some((p) => p.name.toLowerCase() === clean.toLowerCase())) {
          setError(t("eq.nameDuplicate"));
          return;
        }
        const nextNum = demoStore.length + 1;
        const newId = `p${String(nextNum).padStart(4, "0")}`;
        const entry: DemoProfileEntry = {
          id: newId,
          name: clean,
          bands: bands.map((b) => ({ ...b })),
          preampAuto,
          preampManual,
        };
        const nextStore = [...demoStore, entry].sort((a, b) =>
          a.name.localeCompare(b.name, undefined, { sensitivity: "base" })
        );
        setDemoStore(nextStore);
        setProfiles(
          nextStore.map((p) => ({
            id: p.id,
            name: p.name,
            enabled: p.bands.filter((b) => b.on).length,
          }))
        );
        setActiveId(newId);
        setDirty(false);
        setProfileModal(null);
        setStatusMsg(t("eq.savedAsProfile", { name: clean }));
        return;
      }
      try {
        await pushCurveToDaemon(false);
        const created = await api.createEqProfile(clean);
        setActiveId(created.id);
        setDirty(false);
        setProfileModal(null);
        setStatusMsg(t("eq.savedAsProfile", { name: created.name }));
        void loadEqAndProfiles();
      } catch (err) {
        setError(
          err instanceof ApiError
            ? localizeToken(err.message)
            : t("eq.saveProfileFailed")
        );
      }
    } else if (profileModal === "rename" && activeId) {
      if (demoMode) {
        const nextStore = demoStore
          .map((p) => (p.id === activeId ? { ...p, name: clean } : p))
          .sort((a, b) =>
            a.name.localeCompare(b.name, undefined, { sensitivity: "base" })
          );
        setDemoStore(nextStore);
        setProfiles(
          nextStore.map((p) => ({
            id: p.id,
            name: p.name,
            enabled: p.bands.filter((b) => b.on).length,
          }))
        );
        setProfileModal(null);
        setStatusMsg(t("eq.renamedProfile", { name: clean }));
        return;
      }
      try {
        await api.renameEqProfile(activeId, clean);
        setProfileModal(null);
        setStatusMsg(t("eq.renamedProfile", { name: clean }));
        void loadEqAndProfiles();
      } catch (err) {
        setError(
          err instanceof ApiError
            ? localizeToken(err.message)
            : t("eq.renameFailed")
        );
      }
    }
  };

  const handleDeleteProfile = async () => {
    if (!activeId) return;
    if (!confirmDelete) {
      setConfirmDelete(true);
      return;
    }
    setConfirmDelete(false);
    if (demoMode) {
      const nextStore = demoStore.filter((p) => p.id !== activeId);
      setDemoStore(nextStore);
      setProfiles(
        nextStore.map((p) => ({
          id: p.id,
          name: p.name,
          enabled: p.bands.filter((b) => b.on).length,
        }))
      );
      setActiveId("");
      setStatusMsg(t("eq.deletedProfile"));
      return;
    }
    setError(null);
    try {
      await api.deleteEqProfile(activeId);
      setActiveId("");
      setStatusMsg(t("eq.deletedProfile"));
      void loadEqAndProfiles();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.deleteFailed")
      );
    }
  };

  const handleRestore = async () => {
    if (applying) return;
    if (demoMode) {
      setBands(defaultBands());
      setPreampAuto(true);
      setDirty(false);
      setStatusMsg(t("eq.restoredFlat"));
      return;
    }
    setApplying(true);
    setError(null);
    setStatusMsg(null);
    try {
      const res = await api.restoreEq();
      if (res.seq) {
        await pollApplySeq(res.seq);
      } else {
        void loadEqAndProfiles();
      }
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("eq.restoreFailed")
      );
    } finally {
      setApplying(false);
    }
  };

  const handlePointerMove = (e: React.PointerEvent<SVGSVGElement>) => {
    if (dragging == null || !svgRef.current) return;
    const rect = svgRef.current.getBoundingClientRect();
    const x = ((e.clientX - rect.left) / rect.width) * SVG_W;
    const y = ((e.clientY - rect.top) / rect.height) * SVG_H;
    const fc = Math.round(clamp(xToFreq(x), 20, 20000));
    const gain = Math.round(clamp(yToDb(y), -12, 12) * 10) / 10;
    updateBand(dragging, { fc, gain, on: true });
  };

  const openIoModal = () => {
    setIoText(formatAutoEqText(bands, chain.preamp));
    setIoModalOpen(true);
  };

  const handleImportText = () => {
    const parsed = parseAutoEqText(ioText);
    if (parsed.parsedCount === 0) {
      setError(t("eq.noFilterLines"));
      return;
    }
    setBands(parsed.bands);
    if (parsed.preampDb != null) {
      setPreampAuto(false);
      setPreampManual(parsed.preampDb);
    }
    setDirty(true);
    setIoModalOpen(false);
    setError(null);
    setStatusMsg(
      parsed.truncated
        ? t("eq.importedTruncated", { count: parsed.parsedCount })
        : t("eq.importedCount", { count: parsed.parsedCount })
    );
  };

  const handleCopyText = async () => {
    try {
      await navigator.clipboard.writeText(ioText);
      setCopied(true);
      window.setTimeout(() => setCopied(false), 1400);
    } catch {
      // Ignore clipboard failures on plain HTTP origins.
    }
  };

  const combinedPath = useMemo(() => {
    return chain.grid
      .map(
        (f, i) =>
          `${i === 0 ? "M" : "L"}${freqToX(f).toFixed(1)},${dbToY(
            chain.combined[i]
          ).toFixed(1)}`
      )
      .join(" ");
  }, [chain]);

  const combinedFillPath = useMemo(() => {
    const zeroY = dbToY(0).toFixed(1);
    const x0 = freqToX(chain.grid[0]).toFixed(1);
    const x1 = freqToX(chain.grid[chain.grid.length - 1]).toFixed(1);
    return `${combinedPath} L${x1},${zeroY} L${x0},${zeroY} Z`;
  }, [chain, combinedPath]);

  const selectedBandPath = useMemo(() => {
    const resp = chain.sectionDb[selected];
    if (!resp || !bands[selected]?.on) return null;
    return chain.grid
      .map(
        (f, i) =>
          `${i === 0 ? "M" : "L"}${freqToX(f).toFixed(1)},${dbToY(
            resp[i]
          ).toFixed(1)}`
      )
      .join(" ");
  }, [chain, selected, bands]);

  return (
    <div className="page-stack">
      {/* Multi-Profile Bar */}
      <section className="card" style={{ padding: "12px 16px" }}>
        <div className="toolbar">
          <div className="toolbar-group">
            <Headphones size={15} style={{ color: "var(--c-accent)" }} />
            <div className="tab-bar" role="tablist" aria-label={t("eq.ariaProfiles")}>
              {profiles.length === 0 ? (
                <span style={{ padding: "0 10px", fontSize: 12, color: "var(--c-dim)" }}>
                  {t("eq.noProfiles")}
                </span>
              ) : (
                profiles.map((p) => {
                  const isActive = p.id === activeId;
                  return (
                    <button
                      key={p.id}
                      type="button"
                      className={`tab-btn${isActive ? " active" : ""}`}
                      onClick={() => void handleSelectProfile(p.id)}
                      disabled={applying}
                    >
                      {p.name}
                      {isActive && dirty ? " *" : ""}
                    </button>
                  );
                })
              )}
            </div>
          </div>

          <div className="toolbar-group">
            {activeProfile && (
              <>
                <button
                  type="button"
                  className="btn btn-sm"
                  onClick={() => void handleSaveCurrentProfile()}
                  disabled={!dirty || !chain.allValid || applying}
                  title={t("eq.saveCurrentTitle")}
                >
                  <Save size={13} />
                  {t("common.save")}
                </button>
                <button
                  type="button"
                  className="btn btn-sm btn-ghost"
                  onClick={() => {
                    setProfileNameInput(activeProfile.name);
                    setProfileModal("rename");
                  }}
                  title={t("eq.renameTitle")}
                  aria-label={t("eq.renameCurrentAria")}
                >
                  <Pencil size={13} />
                </button>
                <button
                  type="button"
                  className={`btn btn-sm ${confirmDelete ? "btn-danger" : "btn-ghost"}`}
                  onClick={() => void handleDeleteProfile()}
                  onBlur={() => setConfirmDelete(false)}
                  title={t("eq.deleteCurrentTitle")}
                >
                  <Trash2 size={13} />
                  {confirmDelete && t("eq.confirmShort")}
                </button>
              </>
            )}
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => {
                setProfileNameInput("");
                setProfileModal("save_as");
              }}
              disabled={!chain.allValid}
            >
              <Plus size={13} />
              {t("eq.saveAs")}
            </button>
          </div>
        </div>
      </section>

      {/* Preset, telemetry & hardware apply toolbar */}
      <div className="toolbar">
        <div className="toolbar-group">
          <div className="tab-bar" role="group" aria-label={t("eq.ariaQuickPresets")}>
            {BUILTIN_PRESETS.map((p) => (
              <button
                key={p.id}
                type="button"
                className="tab-btn"
                onClick={() => {
                  setBands(p.bands());
                  setDirty(true);
                }}
              >
                {t(p.labelKey)}
              </button>
            ))}
          </div>

          <span className="pill mono">
            {family === 1 ? "192 kHz" : "176.4 kHz"}
          </span>
          <span className="pill mono tabular">
            Preamp {formatDb(chain.preamp)}
          </span>
          <span
            className={`pill mono tabular ${
              chain.peak > 0.05 ? "pill-warn" : ""
            }`}
          >
            Peak {formatDb(chain.peak)}
          </span>
          {appliedComp > 0.05 && (
            <span className="pill pill-scope mono tabular">
              {t("eq.compBadge", { db: appliedComp.toFixed(1) })}
            </span>
          )}
        </div>

        <div className="toolbar-group">
          <button type="button" className="btn btn-sm" onClick={openIoModal}>
            <FileText size={13} />
            AutoEQ
          </button>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => void handleRestore()}
            disabled={applying}
          >
            <RotateCcw size={13} />
            {t("eq.restoreStock")}
          </button>
          <button
            type="button"
            className="btn btn-primary btn-sm"
            onClick={() => void handleApply()}
            disabled={applying || !chain.allValid || (!available && !demoMode)}
          >
            {applying ? (
              <RefreshCw size={13} className="spin" />
            ) : (
              <Upload size={13} />
            )}
            {applying
              ? t("eq.applying")
              : dirty
              ? t("eq.applyDirty")
              : t("eq.apply")}
          </button>
        </div>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}
      {statusMsg && !error && (
        <div className="banner banner-ok">
          <span style={{ display: "inline-flex", alignItems: "center", gap: 6 }}>
            <Check size={14} />
            {statusMsg}
          </span>
        </div>
      )}
      {!chain.allValid && (
        <div className="banner banner-warn">{t("eq.invalidBanner")}</div>
      )}

      {/* Interactive Frequency Response Curve */}
      <section className="card" style={{ padding: "14px 16px" }}>
        <svg
          ref={svgRef}
          viewBox={`0 0 ${SVG_W} ${SVG_H}`}
          className="eq-svg"
          onPointerMove={handlePointerMove}
          onPointerUp={() => setDragging(null)}
          onPointerLeave={() => setDragging(null)}
        >
          {FREQ_TICKS.map((f) => {
            const x = freqToX(f);
            return (
              <g key={f}>
                <line
                  x1={x}
                  y1={PAD_T}
                  x2={x}
                  y2={SVG_H - PAD_B}
                  className="eq-grid-line"
                />
                <text
                  x={x}
                  y={SVG_H - 9}
                  textAnchor="middle"
                  className="eq-axis-label mono"
                >
                  {f >= 1000 ? `${f / 1000}k` : f}
                </text>
              </g>
            );
          })}

          {DB_TICKS.map((db) => {
            const y = dbToY(db);
            return (
              <g key={db}>
                <line
                  x1={PAD_L}
                  y1={y}
                  x2={SVG_W - PAD_R}
                  y2={y}
                  className={db === 0 ? "eq-zero-line" : "eq-grid-line"}
                />
                <text
                  x={PAD_L - 8}
                  y={y + 3.5}
                  textAnchor="end"
                  className="eq-axis-label mono"
                >
                  {db > 0 ? `+${db}` : db}
                </text>
              </g>
            );
          })}

          {selectedBandPath && (
            <path d={selectedBandPath} className="eq-band-curve" />
          )}

          <path d={combinedFillPath} className="eq-combined-fill" />
          <path d={combinedPath} className="eq-combined-line" />

          {bands.map((b, i) => {
            const cx = freqToX(b.fc);
            const cy = dbToY(b.gain);
            const isSel = selected === i;
            const valid = chain.bandValid[i];
            return (
              <g
                key={b.index}
                className="eq-handle"
                onPointerDown={(e) => {
                  e.currentTarget.setPointerCapture(e.pointerId);
                  setSelected(i);
                  setDragging(i);
                }}
                onWheel={(e) => {
                  e.preventDefault();
                  const delta = e.deltaY < 0 ? 0.1 : -0.1;
                  const nextQ =
                    Math.round(clamp(b.q + delta, 0.1, 10.0) * 100) / 100;
                  updateBand(i, { q: nextQ });
                }}
              >
                <circle
                  cx={cx}
                  cy={cy}
                  r={isSel ? 11 : 8.5}
                  className={`eq-node${isSel ? " selected" : ""}${
                    !b.on ? " off" : ""
                  }${!valid ? " invalid" : ""}`}
                />
                <text
                  x={cx}
                  y={cy + 3.5}
                  textAnchor="middle"
                  className="eq-node-text mono"
                >
                  {i + 1}
                </text>
              </g>
            );
          })}
        </svg>
      </section>

      {/* Preamp bar */}
      <section className="card" style={{ padding: "12px 16px" }}>
        <div className="toolbar">
          <div className="toolbar-group">
            <span style={{ fontSize: 13, fontWeight: 600, color: "var(--c-strong)" }}>
              {t("eq.preamp")}
            </span>
            <label className="check-row" style={{ fontSize: 12.5 }}>
              <input
                type="checkbox"
                checked={preampAuto}
                onChange={(e) => {
                  setPreampAuto(e.target.checked);
                  setDirty(true);
                }}
              />
              {t("eq.preampAuto")}
            </label>
          </div>

          <div className="toolbar-group">
            <input
              type="range"
              min={-24}
              max={0}
              step={0.1}
              value={preampAuto ? chain.preamp : preampManual}
              disabled={preampAuto}
              onChange={(e) => {
                setPreampManual(Number(e.target.value));
                setDirty(true);
              }}
              style={{ width: 180 }}
            />
            <span className="mono tabular" style={{ minWidth: 68, textAlign: "right", fontSize: 12.5 }}>
              {formatDb(preampAuto ? chain.preamp : preampManual)}
            </span>
          </div>
        </div>
      </section>

      {/* 5-Band Parametric Table */}
      <section className="table-card">
        <div className="table-scroll">
          <table className="data-table">
            <thead>
              <tr>
                <th style={{ width: 52 }}>{t("eq.colBand")}</th>
                <th style={{ width: 52 }}>{t("eq.colEnabled")}</th>
                <th style={{ width: 128 }}>{t("eq.colType")}</th>
                <th>{t("eq.colFreq")}</th>
                <th style={{ width: 110 }}>Q</th>
                <th>{t("eq.colGain")}</th>
                <th className="cell-right">{t("eq.colStatus")}</th>
              </tr>
            </thead>
            <tbody>
              {bands.map((b, i) => {
                const valid = chain.bandValid[i];
                const isSel = selected === i;
                return (
                  <tr
                    key={b.index}
                    onClick={() => setSelected(i)}
                    style={
                      isSel
                        ? { background: "var(--c-accent-soft)" }
                        : undefined
                    }
                  >
                    <td className="mono" style={{ fontWeight: 600, color: "var(--c-accent)" }}>
                      B{i + 1}
                    </td>
                    <td>
                      <input
                        type="checkbox"
                        checked={b.on}
                        onChange={(e) => updateBand(i, { on: e.target.checked })}
                        aria-label={t("eq.enableBandAria", { n: i + 1 })}
                      />
                    </td>
                    <td>
                      <select
                        className="select input-sm"
                        value={b.type}
                        onChange={(e) =>
                          updateBand(i, {
                            type: e.target.value as EqFilterType,
                          })
                        }
                      >
                        {(
                          Object.keys(FILTER_TYPE_LABEL_KEYS) as EqFilterType[]
                        ).map((ft) => (
                          <option key={ft} value={ft}>
                            {t(FILTER_TYPE_LABEL_KEYS[ft])}
                          </option>
                        ))}
                      </select>
                    </td>
                    <td>
                      <div className="toolbar-group" style={{ flexWrap: "nowrap" }}>
                        <input
                          type="number"
                          className="input input-sm mono tabular"
                          style={{ width: 88 }}
                          min={20}
                          max={20000}
                          step={1}
                          value={b.fc}
                          onChange={(e) => {
                            const v = Number(e.target.value);
                            if (Number.isFinite(v)) updateBand(i, { fc: v });
                          }}
                        />
                        <span className="mono" style={{ fontSize: 11.5, color: "var(--c-dim)" }}>
                          {formatHz(b.fc)}
                        </span>
                      </div>
                    </td>
                    <td>
                      <input
                        type="number"
                        className="input input-sm mono tabular"
                        style={{ width: 82 }}
                        min={0.1}
                        max={10}
                        step={0.05}
                        value={b.q}
                        onChange={(e) => {
                          const v = Number(e.target.value);
                          if (Number.isFinite(v)) updateBand(i, { q: v });
                        }}
                      />
                    </td>
                    <td>
                      <div className="toolbar-group" style={{ flexWrap: "nowrap" }}>
                        <input
                          type="range"
                          min={-12}
                          max={12}
                          step={0.1}
                          value={b.gain}
                          disabled={b.type === "notch" || b.type === "all_pass"}
                          onChange={(e) =>
                            updateBand(i, { gain: Number(e.target.value) })
                          }
                          style={{ width: 110 }}
                        />
                        <input
                          type="number"
                          className="input input-sm mono tabular"
                          style={{ width: 72 }}
                          min={-12}
                          max={12}
                          step={0.1}
                          disabled={b.type === "notch" || b.type === "all_pass"}
                          value={b.gain}
                          onChange={(e) => {
                            const v = Number(e.target.value);
                            if (Number.isFinite(v)) updateBand(i, { gain: v });
                          }}
                        />
                      </div>
                    </td>
                    <td className="cell-right">
                      {!b.on ? (
                        <span className="pill">{t("eq.bandOff")}</span>
                      ) : valid ? (
                        <span className="pill pill-ok">Q37 OK</span>
                      ) : (
                        <span className="pill pill-warn">{t("eq.bandOverLimit")}</span>
                      )}
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      </section>

      {/* Save-As / Rename Profile Modal */}
      {profileModal && (
        <div className="modal-scrim" onClick={() => setProfileModal(null)}>
          <div className="modal-card" onClick={(e) => e.stopPropagation()}>
            <h3 className="card-title">
              {profileModal === "save_as"
                ? t("eq.modalSaveAs")
                : t("eq.modalRename")}
            </h3>
            <input
              className="input"
              maxLength={24}
              placeholder={t("eq.profileNamePlaceholder")}
              value={profileNameInput}
              onChange={(e) => setProfileNameInput(e.target.value)}
              autoFocus
              onKeyDown={(e) => {
                if (e.key === "Enter") void handleSubmitProfileModal();
              }}
            />
            <div className="modal-foot">
              <button
                type="button"
                className="btn"
                onClick={() => setProfileModal(null)}
              >
                {t("common.cancel")}
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={() => void handleSubmitProfileModal()}
                disabled={!profileNameInput.trim()}
              >
                {t("common.confirm")}
              </button>
            </div>
          </div>
        </div>
      )}

      {/* AutoEQ / EqualizerAPO Import/Export Modal */}
      {ioModalOpen && (
        <div className="modal-scrim" onClick={() => setIoModalOpen(false)}>
          <div
            className="modal-card"
            style={{ maxWidth: 520 }}
            onClick={(e) => e.stopPropagation()}
          >
            <div className="toolbar">
              <h3 className="card-title">AutoEQ / EqualizerAPO</h3>
              <button
                type="button"
                className="btn btn-sm btn-ghost"
                onClick={() => void handleCopyText()}
              >
                {copied ? <Check size={13} /> : <Copy size={13} />}
                {copied ? t("common.copied") : t("common.copy")}
              </button>
            </div>
            <textarea
              className="textarea mono"
              rows={8}
              value={ioText}
              onChange={(e) => setIoText(e.target.value)}
              placeholder={"Preamp: -4.0 dB\nFilter 1: ON LSC Fc 80 Hz Gain 4.0 dB Q 0.70"}
            />
            <div className="modal-foot">
              <button
                type="button"
                className="btn"
                onClick={() => setIoModalOpen(false)}
              >
                {t("common.cancel")}
              </button>
              <button
                type="button"
                className="btn btn-primary"
                onClick={handleImportText}
              >
                {t("eq.parseAndLoad")}
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
