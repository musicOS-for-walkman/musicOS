import { useCallback, useEffect, useState } from "react";
import { Check, RefreshCw } from "lucide-react";
import { DspSettingsCard } from "../components/DspSettingsCard";
import {
  api,
  ApiError,
  type CoreSettingDto,
  type DeviceSettingsResponse,
  type DisplayConfigDto,
  type FrontendPrefSettingDto,
  type PowerConfigDto,
  type RegionConfigDto,
} from "../api/client";
import {
  normalizeLang,
  useI18n,
  type Lang,
  type TranslationKey,
} from "../i18n";

const DISPLAY_FIELDS: Array<{
  key: keyof DisplayConfigDto;
  labelKey: TranslationKey;
}> = [
  { key: "hw_accel", labelKey: "settings.displayHwAccel" },
  { key: "home", labelKey: "settings.displayHome" },
  { key: "browser", labelKey: "settings.displayBrowser" },
  { key: "playlist", labelKey: "settings.displayPlaylist" },
  { key: "settings", labelKey: "settings.displaySettings" },
  { key: "visualizer", labelKey: "settings.displayVisualizer" },
];

const POWER_TOGGLES: Array<{
  key: keyof Pick<
    PowerConfigDto,
    | "auto_suspend"
    | "perf_mode"
    | "playback_counts_as_activity"
    | "vis_high_fps"
    | "vis_keep_awake"
  >;
  labelKey: TranslationKey;
}> = [
  { key: "auto_suspend", labelKey: "settings.autoSuspend" },
  { key: "perf_mode", labelKey: "settings.perfMode" },
  { key: "playback_counts_as_activity", labelKey: "settings.keepAwakeOnPlay" },
  { key: "vis_high_fps", labelKey: "settings.visHighFps" },
  { key: "vis_keep_awake", labelKey: "settings.visKeepAwake" },
];

export function SettingsPage() {
  const { lang, setLang, t, localizeToken } = useI18n();
  const [data, setData] = useState<DeviceSettingsResponse | null>(null);
  const [loading, setLoading] = useState(false);
  const [refreshTick, setRefreshTick] = useState(0);
  const [savedToast, setSavedToast] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const dimOptions = [
    { value: 0, label: t("common.off") },
    { value: 10, label: "10s" },
    { value: 30, label: "30s" },
    { value: 60, label: "1m" },
    { value: 300, label: "5m" },
  ];

  const screenOffOptions = [
    { value: 0, label: t("common.alwaysOn") },
    { value: 30, label: "30s" },
    { value: 60, label: "1m" },
    { value: 180, label: "3m" },
    { value: 600, label: "10m" },
  ];

  const shutdownOptions = [
    { value: 0, label: t("common.off") },
    { value: 1800, label: "30m" },
    { value: 3600, label: "1h" },
    { value: 14400, label: "4h" },
    { value: 43200, label: "12h" },
  ];

  const flashSaved = useCallback(
    (label?: string) => {
      setSavedToast(label ?? t("common.saved"));
      window.setTimeout(() => setSavedToast(null), 1600);
    },
    [t]
  );

  const loadSettings = useCallback(async () => {
    setLoading(true);
    setError(null);
    try {
      const res = await api.getSettings();
      setData(res);
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("settings.loadFailed")
      );
    } finally {
      setLoading(false);
    }
  }, [localizeToken, t]);

  useEffect(() => {
    void loadSettings();
  }, [loadSettings]);

  const updateScalar = async (item: CoreSettingDto, nextVal: number) => {
    setData((prev) =>
      prev
        ? {
            ...prev,
            settings: prev.settings.map((s) =>
              s.key === item.key ? { ...s, value: nextVal } : s
            ),
          }
        : prev
    );
    setError(null);
    try {
      await api.patchSetting(item.key, nextVal);
      flashSaved();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadSettings();
    }
  };

  const updatePower = async (patch: Partial<PowerConfigDto>) => {
    setData((prev) =>
      prev && prev.power ? { ...prev, power: { ...prev.power, ...patch } } : prev
    );
    setError(null);
    try {
      const next = await api.patchPowerSettings(patch);
      setData((prev) => (prev ? { ...prev, power: next } : prev));
      flashSaved();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadSettings();
    }
  };

  const updateDisplay = async (patch: Partial<DisplayConfigDto>) => {
    setData((prev) =>
      prev && prev.display
        ? { ...prev, display: { ...prev.display, ...patch } }
        : prev
    );
    setError(null);
    try {
      const next = await api.patchDisplaySettings(patch);
      setData((prev) => (prev ? { ...prev, display: next } : prev));
      flashSaved();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadSettings();
    }
  };

  const updateRegion = async (
    patch: Partial<Pick<RegionConfigDto, "locale" | "timezone" | "clock_24h" | "ntp_auto">>
  ) => {
    setData((prev) =>
      prev && prev.region
        ? { ...prev, region: { ...prev.region, ...patch } }
        : prev
    );
    setError(null);
    try {
      const next = await api.patchRegionSettings(patch);
      setData((prev) => (prev ? { ...prev, region: next } : prev));
      flashSaved();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadSettings();
    }
  };

  const updateFrontendPref = async (
    namespace: string,
    item: FrontendPrefSettingDto,
    nextVal: boolean | number | string
  ) => {
    setData((prev) =>
      prev && prev.frontends
        ? {
            ...prev,
            frontends: prev.frontends.map((fe) =>
              fe.namespace !== namespace
                ? fe
                : {
                    ...fe,
                    values: { ...fe.values, [item.key]: nextVal },
                    settings: fe.settings.map((s) =>
                      s.key === item.key ? { ...s, value: nextVal } : s
                    ),
                  }
            ),
          }
        : prev
    );
    setError(null);
    try {
      await api.patchFrontendPrefs(namespace, { [item.key]: nextVal });
      flashSaved();
    } catch (err) {
      setError(
        err instanceof ApiError
          ? localizeToken(err.message)
          : t("common.saveFailed")
      );
      void loadSettings();
    }
  };

  // Group CoreSettings by `group` preserving server order.
  const groups: Array<{ rawName: string; items: CoreSettingDto[] }> = [];
  if (data) {
    for (const s of data.settings) {
      let g = groups.find((x) => x.rawName === s.group);
      if (!g) {
        g = { rawName: s.group, items: [] };
        groups.push(g);
      }
      g.items.push(s);
    }
  }

  const deviceLocale: Lang = normalizeLang(data?.region?.locale) ?? "en-US";

  return (
    <div className="page-stack">
      <div className="toolbar">
        <div className="toolbar-group">
          {savedToast && (
            <span className="pill pill-ok">
              <Check size={12} />
              {savedToast}
            </span>
          )}
        </div>
        <button
          type="button"
          className="btn btn-sm"
          onClick={() => {
            setRefreshTick((n) => n + 1);
            void loadSettings();
          }}
        >
          <RefreshCw size={13} className={loading ? "spin" : undefined} />
          {t("common.refresh")}
        </button>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      {/* Core Settings Groups & Language/Region */}
      <div className="home-grid">
        <div className="col-stack">
          <section className="card">
            <div className="card-header">
              <h3 className="card-title">{t("settings.languageRegion")}</h3>
            </div>

            <div className="setting-list">
              <div className="setting-row">
                <span className="setting-label">{t("settings.webLang")}</span>
                <select
                  className="select input-sm"
                  value={lang}
                  onChange={(e) => {
                    const next = e.target.value as Lang;
                    setLang(next);
                  }}
                >
                  <option value="en-US">{t("lang.enName")}</option>
                  <option value="zh-CN">{t("lang.zhName")}</option>
                </select>
              </div>

              {data?.region && (
                <>
                  <div className="setting-row">
                    <span className="setting-label">
                      {t("settings.deviceLang")}
                    </span>
                    <select
                      className="select input-sm"
                      value={deviceLocale}
                      onChange={(e) => {
                        const next = e.target.value as Lang;
                        void updateRegion({ locale: next });
                      }}
                    >
                      <option value="en-US">{t("lang.enName")}</option>
                      <option value="zh-CN">{t("lang.zhName")}</option>
                    </select>
                  </div>

                  <div className="setting-row">
                    <span className="setting-label">{t("settings.clock24h")}</span>
                    <button
                      type="button"
                      role="switch"
                      aria-checked={Boolean(data.region.clock_24h)}
                      className={`switch${data.region.clock_24h ? " on" : ""}`}
                      onClick={() =>
                        void updateRegion({
                          clock_24h: data.region!.clock_24h ? 0 : 1,
                        })
                      }
                    >
                      <span className="switch-thumb" />
                    </button>
                  </div>

                  <div className="setting-row">
                    <span className="setting-label">{t("settings.ntpAuto")}</span>
                    <button
                      type="button"
                      role="switch"
                      aria-checked={Boolean(data.region.ntp_auto)}
                      className={`switch${data.region.ntp_auto ? " on" : ""}`}
                      onClick={() =>
                        void updateRegion({
                          ntp_auto: data.region!.ntp_auto ? 0 : 1,
                        })
                      }
                    >
                      <span className="switch-thumb" />
                    </button>
                  </div>
                </>
              )}
            </div>
          </section>

          {groups.map((grp) => (
            <section className="card" key={grp.rawName}>
              <div className="card-header">
                <h3 className="card-title">{localizeToken(grp.rawName)}</h3>
              </div>

              <div className="setting-list">
                {grp.items.map((item) => {
                  const val = item.value ?? 0;
                  return (
                    <div className="setting-row" key={item.key}>
                      <div className="setting-label">
                        <span>{localizeToken(item.title) || item.key}</span>
                      </div>

                      <div className="setting-ctrl">
                        {item.type === "bool" && (
                          <button
                            type="button"
                            role="switch"
                            aria-checked={val !== 0}
                            className={`switch${val !== 0 ? " on" : ""}`}
                            onClick={() => void updateScalar(item, val ? 0 : 1)}
                          >
                            <span className="switch-thumb" />
                          </button>
                        )}

                        {item.type === "enum" && item.values && (
                          <select
                            className="select input-sm"
                            value={val}
                            onChange={(e) =>
                              void updateScalar(item, Number(e.target.value))
                            }
                          >
                            {item.values.map((v, idx) => (
                              <option key={v} value={v}>
                                {item.labels?.[idx] != null
                                  ? localizeToken(item.labels[idx])
                                  : String(v)}
                              </option>
                            ))}
                          </select>
                        )}

                        {item.type === "int" && (
                          <div className="toolbar-group" style={{ flexWrap: "nowrap" }}>
                            <input
                              type="range"
                              min={item.min}
                              max={item.max}
                              step={1}
                              value={val}
                              onChange={(e) =>
                                void updateScalar(item, Number(e.target.value))
                              }
                              style={{ width: 120 }}
                            />
                            <span
                              className="mono tabular"
                              style={{ minWidth: 34, textAlign: "right", fontSize: 12.5 }}
                            >
                              {item.key === "sound.balance" && val > 0
                                ? `+${val}`
                                : val}
                            </span>
                          </div>
                        )}
                      </div>
                    </div>
                  );
                })}
              </div>
            </section>
          ))}

          {data?.frontends?.map((fe) => (
            <section className="card" key={`fe-${fe.namespace}`}>
              <div className="card-header">
                <h3 className="card-title">
                  {t("settings.frontendPrefsTitle", {
                    name: localizeToken(fe.title) || fe.namespace,
                  })}
                </h3>
              </div>

              <div className="setting-list">
                {fe.settings.map((item) => {
                  const val = item.value ?? item.default;
                  return (
                    <div className="setting-row" key={`${fe.namespace}.${item.key}`}>
                      <div className="setting-label">
                        <span>{localizeToken(item.title) || item.key}</span>
                      </div>

                      <div className="setting-ctrl">
                        {item.type === "bool" && (
                          <button
                            type="button"
                            role="switch"
                            aria-checked={Boolean(val)}
                            className={`switch${val ? " on" : ""}`}
                            onClick={() =>
                              void updateFrontendPref(fe.namespace, item, !val)
                            }
                          >
                            <span className="switch-thumb" />
                          </button>
                        )}

                        {item.type === "enum" && item.values && (
                          <select
                            className="select input-sm"
                            value={String(val ?? "")}
                            onChange={(e) =>
                              void updateFrontendPref(
                                fe.namespace,
                                item,
                                e.target.value
                              )
                            }
                          >
                            {item.values.map((v, idx) => (
                              <option key={v} value={v}>
                                {item.labels?.[idx] != null
                                  ? localizeToken(item.labels[idx])
                                  : v}
                              </option>
                            ))}
                          </select>
                        )}

                        {item.type === "int" && (
                          <div className="toolbar-group" style={{ flexWrap: "nowrap" }}>
                            <input
                              type="range"
                              min={item.min ?? 0}
                              max={item.max ?? 100}
                              step={1}
                              value={Number(val ?? 0)}
                              onChange={(e) =>
                                void updateFrontendPref(
                                  fe.namespace,
                                  item,
                                  Number(e.target.value)
                                )
                              }
                              style={{ width: 120 }}
                            />
                            <span
                              className="mono tabular"
                              style={{ minWidth: 34, textAlign: "right", fontSize: 12.5 }}
                            >
                              {Number(val ?? 0)}
                            </span>
                          </div>
                        )}

                        {item.type === "string" && (
                          <input
                            type="text"
                            className="input input-sm"
                            value={String(val ?? "")}
                            onChange={(e) =>
                              void updateFrontendPref(
                                fe.namespace,
                                item,
                                e.target.value
                              )
                            }
                            style={{ width: 150 }}
                          />
                        )}
                      </div>
                    </div>
                  );
                })}
              </div>
            </section>
          ))}
        </div>

        {/* Power & Display */}
        <div className="col-stack">
          <DspSettingsCard
            refreshTick={refreshTick}
            onSaved={flashSaved}
            onError={setError}
          />
          {data?.power && (
            <section className="card">
              <div className="card-header">
                <h3 className="card-title">{t("settings.powerAndScreen")}</h3>
              </div>

              <div className="setting-list">
                <div className="setting-row">
                  <span className="setting-label">{t("settings.backlight")}</span>
                  <div className="toolbar-group" style={{ flexWrap: "nowrap" }}>
                    <input
                      type="range"
                      min={5}
                      max={100}
                      step={5}
                      value={data.power.backlight_pct}
                      onChange={(e) =>
                        void updatePower({ backlight_pct: Number(e.target.value) })
                      }
                      style={{ width: 120 }}
                    />
                    <span className="mono tabular" style={{ minWidth: 38, textAlign: "right", fontSize: 12.5 }}>
                      {data.power.backlight_pct}%
                    </span>
                  </div>
                </div>

                <div className="setting-row">
                  <span className="setting-label">{t("settings.autoDim")}</span>
                  <select
                    className="select input-sm"
                    value={data.power.dim_after_s}
                    onChange={(e) =>
                      void updatePower({ dim_after_s: Number(e.target.value) })
                    }
                  >
                    {dimOptions.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">{t("settings.autoScreenOff")}</span>
                  <select
                    className="select input-sm"
                    value={data.power.screen_off_after_s}
                    onChange={(e) =>
                      void updatePower({
                        screen_off_after_s: Number(e.target.value),
                      })
                    }
                  >
                    {screenOffOptions.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">
                    {t("settings.screenOffOnPower")}
                  </span>
                  <select
                    className="select input-sm"
                    value={data.power.screen_off_on_power_s}
                    onChange={(e) =>
                      void updatePower({
                        screen_off_on_power_s: Number(e.target.value),
                      })
                    }
                  >
                    {screenOffOptions.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">{t("settings.autoShutdown")}</span>
                  <select
                    className="select input-sm"
                    value={data.power.auto_shutdown_s}
                    onChange={(e) =>
                      void updatePower({
                        auto_shutdown_s: Number(e.target.value),
                      })
                    }
                  >
                    {shutdownOptions.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                {POWER_TOGGLES.map(({ key: k, labelKey }) => {
                  const on = Boolean(data.power![k]);
                  return (
                    <div className="setting-row" key={k}>
                      <span className="setting-label">{t(labelKey)}</span>
                      <button
                        type="button"
                        role="switch"
                        aria-checked={on}
                        className={`switch${on ? " on" : ""}`}
                        onClick={() => void updatePower({ [k]: on ? 0 : 1 })}
                      >
                        <span className="switch-thumb" />
                      </button>
                    </div>
                  );
                })}
              </div>
            </section>
          )}

          {data?.display && (
            <section className="card">
              <div className="card-header">
                <h3 className="card-title">{t("settings.displayAccel")}</h3>
              </div>

              <div className="setting-list">
                {DISPLAY_FIELDS.map((f) => {
                  const on = Boolean(data.display![f.key]);
                  const disabled =
                    f.key !== "hw_accel" && !data.display!.hw_accel;
                  return (
                    <div className="setting-row" key={f.key}>
                      <span
                        className="setting-label"
                        style={disabled ? { opacity: 0.45 } : undefined}
                      >
                        {t(f.labelKey)}
                      </span>
                      <button
                        type="button"
                        role="switch"
                        aria-checked={on}
                        disabled={disabled}
                        className={`switch${on ? " on" : ""}`}
                        onClick={() =>
                          void updateDisplay({ [f.key]: on ? 0 : 1 })
                        }
                      >
                        <span className="switch-thumb" />
                      </button>
                    </div>
                  );
                })}
              </div>
            </section>
          )}

          <section className="card">
            <div className="card-header">
              <h3 className="card-title">{t("settings.licensesTitle")}</h3>
            </div>
            <div
              className="setting-list"
              style={{ gap: 10, fontSize: 13, lineHeight: 1.55 }}
            >
              <p style={{ margin: 0 }}>{t("settings.licensesSummary")}</p>
              <p style={{ margin: 0, color: "var(--muted)" }}>
                {t("settings.licensesThirdParty")}
              </p>
              <p style={{ margin: 0 }}>
                <a
                  href="https://github.com/musicOS-for-walkman/musicOS/blob/main/THIRD_PARTY_NOTICES.md"
                  target="_blank"
                  rel="noreferrer"
                >
                  {t("settings.licensesRepo")}
                </a>
              </p>
              <p style={{ margin: 0, fontSize: 12, color: "var(--muted)" }}>
                {t("settings.licensesTrademarks")}
              </p>
            </div>
          </section>
        </div>
      </div>
    </div>
  );
}
