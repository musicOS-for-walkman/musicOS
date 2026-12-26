import { useCallback, useEffect, useState } from "react";
import { Check, RefreshCw } from "lucide-react";
import {
  api,
  ApiError,
  type CoreSettingDto,
  type DeviceSettingsResponse,
  type DisplayConfigDto,
  type PowerConfigDto,
} from "../api/client";
import { useAuth } from "../context/AuthContext";

const DEMO_SETTINGS: DeviceSettingsResponse = {
  settings: [
    { group: "播放", key: "playback.persist", title: "重启后恢复上次的曲目与队列", type: "bool", min: 0, max: 1, value: 1 },
    { group: "声音", key: "sound.volume_step", title: "音量步进", type: "int", min: 1, max: 10, value: 2 },
    { group: "声音", key: "sound.high_gain", title: "高增益", type: "bool", min: 0, max: 1, value: 0 },
    { group: "声音", key: "sound.loudness", title: "响度均衡", type: "bool", min: 0, max: 1, value: 1 },
    {
      group: "声音",
      key: "sound.loudness_target.player",
      title: "本机播放目标响度",
      type: "enum",
      min: -16,
      max: 0,
      values: [0, -16, -14, -12],
      labels: ["关闭", "-16 LUFS", "-14 LUFS", "-12 LUFS"],
      value: -14,
    },
    { group: "声音", key: "sound.balance", title: "左右声道平衡", type: "int", min: -10, max: 10, value: 0 },
    { group: "声音", key: "sound.mono", title: "单声道模式", type: "bool", min: 0, max: 1, value: 0 },
    { group: "存储", key: "storage.auto_mount", title: "插入 SD 卡后自动挂载", type: "bool", min: 0, max: 1, value: 1 },
  ],
  power: {
    dim_after_s: 30,
    screen_off_after_s: 60,
    screen_off_on_power_s: 0,
    auto_shutdown_s: 43200,
    playback_counts_as_activity: 0,
    auto_suspend: 1,
    long_press_ms: 1500,
    perf_mode: 0,
    backlight_pct: 80,
    vis_high_fps: 0,
    vis_keep_awake: 1,
    low_battery_warn_pct: 10,
    low_battery_off_pct: 3,
    low_battery_off_mv: 3400,
    low_battery_off_delay_s: 10,
  },
  display: {
    hw_accel: 1,
    home: 1,
    browser: 1,
    playlist: 1,
    settings: 1,
    visualizer: 1,
  },
};

const DIM_OPTIONS = [
  { value: 0, label: "关闭" },
  { value: 10, label: "10s" },
  { value: 30, label: "30s" },
  { value: 60, label: "1m" },
  { value: 300, label: "5m" },
];

const SCREEN_OFF_OPTIONS = [
  { value: 0, label: "常亮" },
  { value: 30, label: "30s" },
  { value: 60, label: "1m" },
  { value: 180, label: "3m" },
  { value: 600, label: "10m" },
];

const SHUTDOWN_OPTIONS = [
  { value: 0, label: "关闭" },
  { value: 1800, label: "30m" },
  { value: 3600, label: "1h" },
  { value: 14400, label: "4h" },
  { value: 43200, label: "12h" },
];

const DISPLAY_FIELDS: Array<{ key: keyof DisplayConfigDto; label: string }> = [
  { key: "hw_accel", label: "硬件加速总开关" },
  { key: "home", label: "首页" },
  { key: "browser", label: "曲库浏览" },
  { key: "playlist", label: "播放列表" },
  { key: "settings", label: "设置页" },
  { key: "visualizer", label: "频谱 / 磁带动画" },
];

export function SettingsPage() {
  const { demoMode } = useAuth();
  const [data, setData] = useState<DeviceSettingsResponse | null>(null);
  const [loading, setLoading] = useState(false);
  const [savedToast, setSavedToast] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);

  const flashSaved = (label = "已保存") => {
    setSavedToast(label);
    window.setTimeout(() => setSavedToast(null), 1600);
  };

  const loadSettings = useCallback(async () => {
    if (demoMode) {
      setData(DEMO_SETTINGS);
      return;
    }
    setLoading(true);
    setError(null);
    try {
      const res = await api.getSettings();
      setData(res);
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "加载设置失败");
    } finally {
      setLoading(false);
    }
  }, [demoMode]);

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
    if (demoMode) {
      flashSaved();
      return;
    }
    setError(null);
    try {
      await api.patchSetting(item.key, nextVal);
      flashSaved();
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "保存失败");
      void loadSettings();
    }
  };

  const updatePower = async (patch: Partial<PowerConfigDto>) => {
    setData((prev) =>
      prev && prev.power ? { ...prev, power: { ...prev.power, ...patch } } : prev
    );
    if (demoMode) {
      flashSaved();
      return;
    }
    setError(null);
    try {
      const next = await api.patchPowerSettings(patch);
      setData((prev) => (prev ? { ...prev, power: next } : prev));
      flashSaved();
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "保存失败");
      void loadSettings();
    }
  };

  const updateDisplay = async (patch: Partial<DisplayConfigDto>) => {
    setData((prev) =>
      prev && prev.display
        ? { ...prev, display: { ...prev.display, ...patch } }
        : prev
    );
    if (demoMode) {
      flashSaved();
      return;
    }
    setError(null);
    try {
      const next = await api.patchDisplaySettings(patch);
      setData((prev) => (prev ? { ...prev, display: next } : prev));
      flashSaved();
    } catch (err) {
      setError(err instanceof ApiError ? err.message : "保存失败");
      void loadSettings();
    }
  };

  // Group CoreSettings by `group` preserving server order.
  const groups: Array<{ name: string; items: CoreSettingDto[] }> = [];
  if (data) {
    for (const s of data.settings) {
      let g = groups.find((x) => x.name === s.group);
      if (!g) {
        g = { name: s.group, items: [] };
        groups.push(g);
      }
      g.items.push(s);
    }
  }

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
          onClick={() => void loadSettings()}
        >
          <RefreshCw size={13} className={loading ? "spin" : undefined} />
          刷新
        </button>
      </div>

      {error && <div className="banner banner-warn">{error}</div>}

      {/* Core Settings Groups */}
      <div className="home-grid">
        <div className="col-stack">
          {groups.map((grp) => (
            <section className="card" key={grp.name}>
              <div className="card-header">
                <h3 className="card-title">{grp.name}</h3>
              </div>

              <div className="setting-list">
                {grp.items.map((item) => {
                  const val = item.value ?? 0;
                  return (
                    <div className="setting-row" key={item.key}>
                      <div className="setting-label">
                        <span>{item.title || item.key}</span>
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
                                {item.labels?.[idx] ?? String(v)}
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
        </div>

        {/* Power & Display */}
        <div className="col-stack">
          {data?.power && (
            <section className="card">
              <div className="card-header">
                <h3 className="card-title">电源与屏幕</h3>
              </div>

              <div className="setting-list">
                <div className="setting-row">
                  <span className="setting-label">屏幕亮度</span>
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
                  <span className="setting-label">自动变暗</span>
                  <select
                    className="select input-sm"
                    value={data.power.dim_after_s}
                    onChange={(e) =>
                      void updatePower({ dim_after_s: Number(e.target.value) })
                    }
                  >
                    {DIM_OPTIONS.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">自动息屏</span>
                  <select
                    className="select input-sm"
                    value={data.power.screen_off_after_s}
                    onChange={(e) =>
                      void updatePower({
                        screen_off_after_s: Number(e.target.value),
                      })
                    }
                  >
                    {SCREEN_OFF_OPTIONS.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">充电时息屏</span>
                  <select
                    className="select input-sm"
                    value={data.power.screen_off_on_power_s}
                    onChange={(e) =>
                      void updatePower({
                        screen_off_on_power_s: Number(e.target.value),
                      })
                    }
                  >
                    {SCREEN_OFF_OPTIONS.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                <div className="setting-row">
                  <span className="setting-label">空闲自动关机</span>
                  <select
                    className="select input-sm"
                    value={data.power.auto_shutdown_s}
                    onChange={(e) =>
                      void updatePower({
                        auto_shutdown_s: Number(e.target.value),
                      })
                    }
                  >
                    {SHUTDOWN_OPTIONS.map((o) => (
                      <option key={o.value} value={o.value}>
                        {o.label}
                      </option>
                    ))}
                  </select>
                </div>

                {(
                  [
                    ["auto_suspend", "息屏后自动休眠"],
                    ["perf_mode", "性能模式"],
                    ["playback_counts_as_activity", "播放时保持常亮"],
                    ["vis_high_fps", "频谱高帧率"],
                    ["vis_keep_awake", "频谱界面不息屏"],
                  ] as const
                ).map(([k, label]) => {
                  const on = Boolean(data.power![k]);
                  return (
                    <div className="setting-row" key={k}>
                      <span className="setting-label">{label}</span>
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
                <h3 className="card-title">显示加速</h3>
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
                        {f.label}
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
        </div>
      </div>
    </div>
  );
}
