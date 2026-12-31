import { useCallback, useEffect, useState } from "react";
import { RotateCcw } from "lucide-react";
import {
  api,
  ApiError,
  type DspEffectDto,
  type DspParamDto,
  type DspPatchPayload,
  type DspProviderDto,
  type DspStateDto,
} from "../api/client";
import { useI18n, type TranslationKey } from "../i18n";

interface Props {
  refreshTick: number;
  onSaved: (label?: string) => void;
  onError: (msg: string) => void;
}

function formatRateKhz(hz: number): string {
  if (hz <= 0) return "--";
  return hz % 1000 === 0 ? String(hz / 1000) : (hz / 1000).toFixed(1);
}

function formatParamValue(pm: DspParamDto, val: number): string {
  const unit = pm.unit || "";
  const sp = unit && unit !== "%" ? " " : "";
  let num: string;
  if (pm.type === "int") num = String(Math.round(val));
  else if (pm.step >= 1) num = val.toFixed(0);
  else if (pm.step >= 0.1 || pm.step <= 0) num = val.toFixed(1);
  else num = val.toFixed(2);
  return `${num}${sp}${unit}`;
}

function bypassKey(reason: string): TranslationKey {
  switch (reason) {
    case "unsupported_format":
      return "settings.dspBypassFormat";
    case "route_unsupported":
      return "settings.dspBypassRoute";
    case "calibration_active":
      return "settings.dspBypassCal";
    case "mix_mode":
      return "settings.dspBypassMix";
    case "provider_unavailable":
      return "settings.dspBypassUnavail";
    default:
      return "settings.dspStateBypassed";
  }
}

function stateBadgeKey(state: string): TranslationKey {
  switch (state) {
    case "active":
      return "settings.dspStateActive";
    case "starting":
      return "settings.dspStateStarting";
    case "idle":
      return "settings.dspStateIdle";
    case "bypassed":
      return "settings.dspStateBypassed";
    case "error":
      return "settings.dspStateError";
    default:
      return "settings.dspStateOff";
  }
}

export function DspSettingsCard({ refreshTick, onSaved, onError }: Props) {
  const { t, localizeToken } = useI18n();
  const [dsp, setDsp] = useState<DspStateDto | null>(null);
  const [drafts, setDrafts] = useState<Record<string, number>>({});

  const loadDsp = useCallback(async () => {
    try {
      const next = await api.getDsp();
      setDsp(next);
      setDrafts({});
    } catch {
      // Older daemon without dsp.* support: keep card hidden cleanly.
    }
  }, []);

  useEffect(() => {
    void loadDsp();
  }, [loadDsp, refreshTick]);

  const applyPatch = async (patch: DspPatchPayload, toast?: string) => {
    try {
      const next = await api.patchDsp(patch);
      setDsp(next);
      onSaved(toast);
    } catch (err) {
      onError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadDsp();
    }
  };

  if (!dsp) return null;

  const selected: DspProviderDto | undefined =
    dsp.providers.find((p) => p.id === dsp.selected_provider) ??
    dsp.providers[0];

  const pillClass =
    dsp.state === "active"
      ? "pill pill-ok"
      : dsp.state === "error" || dsp.state === "bypassed"
      ? "pill pill-warn"
      : "pill";

  const renderEffectStatus = (ef: DspEffectDto): string => {
    if (ef.effective_state === "active") return t("settings.dspEffActive");
    if (ef.effective_state === "bypassed") return t(bypassKey(ef.bypass_reason));
    return t("settings.dspEffOff");
  };

  const rateSummary =
    dsp.state === "active" && dsp.in_rate > 0 && dsp.out_rate > 0
      ? dsp.in_rate !== dsp.out_rate
        ? `${formatRateKhz(dsp.in_rate)} -> ${formatRateKhz(dsp.out_rate)} kHz · ${dsp.latency_ms.toFixed(1)} ms`
        : `${formatRateKhz(dsp.out_rate)} kHz · ${dsp.latency_ms.toFixed(1)} ms`
      : null;

  return (
    <section className="card">
      <div className="card-header">
        <div className="toolbar-group">
          <h3 className="card-title">{t("settings.dspTitle")}</h3>
          {dsp.available && (
            <span className={pillClass}>{t(stateBadgeKey(dsp.state))}</span>
          )}
        </div>
        {dsp.available && selected && (
          <button
            type="button"
            className="btn btn-sm"
            onClick={() =>
              void applyPatch(
                { reset: true, provider_id: selected.id },
                t("settings.dspResetDone")
              )
            }
          >
            <RotateCcw size={12} />
            {t("settings.dspReset")}
          </button>
        )}
      </div>

      {!dsp.available || dsp.providers.length === 0 ? (
        <div className="muted" style={{ fontSize: 13 }}>
          {t("settings.dspNoProviders")}
        </div>
      ) : (
        <div className="setting-list">
          <div className="setting-row">
            <div>
              <div className="setting-label">{t("settings.dspEnable")}</div>
              {(rateSummary || (dsp.state === "bypassed" && dsp.bypass_reason)) && (
                <div className="muted mono" style={{ fontSize: 12, marginTop: 2 }}>
                  {rateSummary ?? t(bypassKey(dsp.bypass_reason))}
                </div>
              )}
            </div>
            <button
              type="button"
              role="switch"
              aria-checked={dsp.enabled}
              className={`switch${dsp.enabled ? " on" : ""}`}
              onClick={() => void applyPatch({ enabled: !dsp.enabled })}
            >
              <span className="switch-thumb" />
            </button>
          </div>

          {dsp.state === "error" && dsp.error && (
            <div className="banner banner-warn" style={{ margin: "6px 0" }}>
              {dsp.error}
            </div>
          )}

          <div className="setting-row">
            <div>
              <div className="setting-label">{t("settings.dspProvider")}</div>
              {selected && (selected.vendor || selected.version) && (
                <div className="muted" style={{ fontSize: 12, marginTop: 2 }}>
                  {[selected.vendor, selected.version].filter(Boolean).join(" · ")}
                </div>
              )}
            </div>
            {dsp.providers.length > 1 ? (
              <select
                className="select input-sm"
                value={selected?.id ?? ""}
                onChange={(e) =>
                  void applyPatch({ provider_id: e.target.value })
                }
              >
                {dsp.providers.map((p) => (
                  <option key={p.id} value={p.id}>
                    {p.name || p.id}
                  </option>
                ))}
              </select>
            ) : (
              <span className="muted" style={{ fontSize: 13 }}>
                {selected?.name || selected?.id}
              </span>
            )}
          </div>

          {selected?.effects.map((ef) => {
            const showParams = ef.enabled || selected.effects.length === 1;
            return (
              <div
                key={ef.id}
                style={{
                  borderTop: "1px solid var(--line, rgba(255,255,255,0.08))",
                  paddingTop: 8,
                  marginTop: 6,
                }}
              >
                <div className="setting-row">
                  <div>
                    <div className="setting-label">{ef.title || ef.id}</div>
                    <div className="muted" style={{ fontSize: 12, marginTop: 2 }}>
                      {renderEffectStatus(ef)}
                    </div>
                  </div>
                  <button
                    type="button"
                    role="switch"
                    aria-checked={ef.enabled}
                    className={`switch${ef.enabled ? " on" : ""}`}
                    onClick={() =>
                      void applyPatch({
                        provider_id: selected.id,
                        effect_id: ef.id,
                        enabled: !ef.enabled,
                      })
                    }
                  >
                    <span className="switch-thumb" />
                  </button>
                </div>

                {showParams &&
                  ef.params.map((pm) => {
                    const draftKey = `${ef.id}:${pm.key}`;
                    if (pm.type === "bool") {
                      const on = Boolean(pm.value);
                      return (
                        <div
                          className="setting-row"
                          key={pm.key}
                          style={{ paddingLeft: 14 }}
                        >
                          <span className="setting-label" style={{ fontSize: 13 }}>
                            {pm.title || pm.key}
                          </span>
                          <button
                            type="button"
                            role="switch"
                            aria-checked={on}
                            className={`switch${on ? " on" : ""}`}
                            onClick={() =>
                              void applyPatch({
                                provider_id: selected.id,
                                effect_id: ef.id,
                                params: { [pm.key]: !on },
                              })
                            }
                          >
                            <span className="switch-thumb" />
                          </button>
                        </div>
                      );
                    }

                    if (pm.type === "enum") {
                      const values = pm.values ?? [];
                      const labels = pm.labels ?? [];
                      return (
                        <div
                          className="setting-row"
                          key={pm.key}
                          style={{ paddingLeft: 14 }}
                        >
                          <span className="setting-label" style={{ fontSize: 13 }}>
                            {pm.title || pm.key}
                          </span>
                          <select
                            className="select input-sm"
                            value={String(pm.value ?? "")}
                            onChange={(e) =>
                              void applyPatch({
                                provider_id: selected.id,
                                effect_id: ef.id,
                                params: { [pm.key]: e.target.value },
                              })
                            }
                          >
                            {values.map((v, idx) => (
                              <option key={v} value={v}>
                                {labels[idx] || v}
                              </option>
                            ))}
                          </select>
                        </div>
                      );
                    }

                    const curVal =
                      draftKey in drafts
                        ? drafts[draftKey]
                        : Number(pm.value ?? pm.default ?? pm.min);
                    const step =
                      pm.step > 0
                        ? pm.step
                        : pm.type === "int"
                        ? 1
                        : Math.max((pm.max - pm.min) / 100, 0.01);

                    const commitSlider = (v: number) => {
                      const finalVal = pm.type === "int" ? Math.round(v) : v;
                      setDrafts((prev) => {
                        const copy = { ...prev };
                        delete copy[draftKey];
                        return copy;
                      });
                      void applyPatch({
                        provider_id: selected.id,
                        effect_id: ef.id,
                        params: { [pm.key]: finalVal },
                      });
                    };

                    return (
                      <div
                        className="setting-row"
                        key={pm.key}
                        style={{ paddingLeft: 14 }}
                      >
                        <span className="setting-label" style={{ fontSize: 13 }}>
                          {pm.title || pm.key}
                        </span>
                        <div
                          className="toolbar-group"
                          style={{ flexWrap: "nowrap" }}
                        >
                          <input
                            type="range"
                            min={pm.min}
                            max={pm.max}
                            step={step}
                            value={curVal}
                            onChange={(e) => {
                              const n = Number(e.target.value);
                              setDrafts((prev) => ({ ...prev, [draftKey]: n }));
                            }}
                            onPointerUp={(e) =>
                              commitSlider(
                                Number((e.target as HTMLInputElement).value)
                              )
                            }
                            onKeyUp={(e) =>
                              commitSlider(
                                Number((e.target as HTMLInputElement).value)
                              )
                            }
                            style={{ width: 120 }}
                          />
                          <span
                            className="mono tabular"
                            style={{
                              minWidth: 52,
                              textAlign: "right",
                              fontSize: 12.5,
                            }}
                          >
                            {formatParamValue(pm, curVal)}
                          </span>
                        </div>
                      </div>
                    );
                  })}
              </div>
            );
          })}

          {dsp.routes && (
            <div
              style={{
                borderTop: "1px solid var(--line, rgba(255,255,255,0.08))",
                paddingTop: 8,
                marginTop: 6,
              }}
            >
              <div
                className="muted"
                style={{
                  fontSize: 11.5,
                  textTransform: "uppercase",
                  letterSpacing: "0.04em",
                  marginBottom: 4,
                }}
              >
                {t("settings.dspRoutesTitle")}
              </div>
              {(
                [
                  ["mix", "settings.dspRouteMix", "settings.dspRouteMixSub"],
                  ["usbdac", "settings.dspRouteUsbdac", "settings.dspRouteUsbdacSub"],
                  ["btsink", "settings.dspRouteBtsink", "settings.dspRouteBtsinkSub"],
                ] as const
              ).map(([rk, labelKey, subKey]) => {
                const on = Boolean(dsp.routes?.[rk]);
                return (
                  <div className="setting-row" key={rk}>
                    <div>
                      <div className="setting-label">{t(labelKey)}</div>
                      <div className="muted" style={{ fontSize: 12, marginTop: 2 }}>
                        {t(subKey)}
                      </div>
                    </div>
                    <button
                      type="button"
                      role="switch"
                      aria-checked={on}
                      className={`switch${on ? " on" : ""}`}
                      onClick={() => void applyPatch({ routes: { [rk]: !on } })}
                    >
                      <span className="switch-thumb" />
                    </button>
                  </div>
                );
              })}
            </div>
          )}
        </div>
      )}
    </section>
  );
}
