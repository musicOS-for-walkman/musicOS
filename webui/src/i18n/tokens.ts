export type Lang = "zh-CN" | "en-US";

interface TokenPair {
  zh: string;
  en: string;
}

/**
 * Mirrors `player/shared/i18n/str_daemon.h` so `@i18n:KEY|arg0|arg1` tokens
 * emitted by `musicosd` / `musicos-airplayd` render in the active WebUI language.
 */
export const DAEMON_TOKENS: Record<string, TokenPair> = {
  // Library fallback tokens
  UNKNOWN_ALBUM: { zh: "未知专辑", en: "Unknown Album" },
  UNKNOWN_ARTIST: { zh: "未知艺术家", en: "Unknown Artist" },

  // Region / NTP
  NTP_NO_TOOL: { zh: "未找到 ntpd 工具", en: "ntpd tool not found" },
  NTP_TIMEOUT: { zh: "NTP 对时超时，请检查网络", en: "NTP sync timed out; check network" },
  NTP_FAILED: { zh: "NTP 对时失败，请检查网络连接", en: "NTP sync failed; check network" },
  NTP_THREAD_ERR: { zh: "无法启动对时线程", en: "Failed to start NTP sync thread" },

  // Playback & route
  PLAY_EXT_BUSY: {
    zh: "外部音频模式占用输出（USB 声卡或蓝牙接收）",
    en: "Output busy (USB DAC or BT receiver)",
  },
  PLAY_START_ERR: { zh: "音频启动失败", en: "Failed to start audio" },
  PLAY_BUFFERING: { zh: "正在缓冲曲目...", en: "Buffering track..." },
  PLAY_LOAD_ERR: { zh: "曲目加载失败", en: "Failed to load track" },
  PLAY_OUT_INTERRUPTED: { zh: "音频输出中断，已暂停", en: "Audio interrupted, paused" },
  MODE_PAUSE: { zh: "播完暂停", en: "Stop After Track" },
  MODE_SEQ: { zh: "顺序播放", en: "Sequential" },
  MODE_SHUFFLE: { zh: "随机播放", en: "Shuffle" },
  MODE_ONE: { zh: "单曲循环", en: "Repeat One" },
  ROUTE_JACK_UNPLUG: { zh: "耳机已断开，已暂停", en: "Headphones unplugged, paused" },
  ROUTE_SWITCH_ERR: { zh: "音频输出切换失败", en: "Failed to switch audio output" },
  ROUTE_BT_FALLBACK: {
    zh: "蓝牙输出失败，已切回本机",
    en: "Bluetooth failed; fell back to local",
  },
  ROUTE_LOCAL_RESTORE_ERR: { zh: "本机输出恢复失败", en: "Failed to restore local output" },
  ROUTE_BT_LOST: { zh: "蓝牙连接中断，已暂停", en: "Bluetooth link lost, paused" },
  ROUTE_BT_DISC: { zh: "蓝牙已断开，已暂停", en: "Bluetooth disconnected, paused" },
  ROUTE_AP_SWITCH_ERR: { zh: "AirPlay 输出切换失败", en: "Failed to switch to AirPlay" },
  ROUTE_AP_FALLBACK: {
    zh: "AirPlay 输出失败，已切回本机",
    en: "AirPlay failed; fell back to local",
  },
  ROUTE_AP_LOST: { zh: "AirPlay 连接中断，已暂停", en: "AirPlay link lost, paused" },
  ROUTE_AP_DISC: { zh: "AirPlay 已断开，已暂停", en: "AirPlay disconnected, paused" },

  // Volume calibration routes
  CAL_35_NORMAL: { zh: "3.5mm 正常", en: "3.5mm Normal" },
  CAL_35_HIGH: { zh: "3.5mm 高增益", en: "3.5mm High Gain" },
  CAL_44_NORMAL: { zh: "4.4mm 正常", en: "4.4mm Normal" },
  CAL_44_HIGH: { zh: "4.4mm 高增益", en: "4.4mm High Gain" },
  CAL_UNKNOWN: { zh: "未知输出", en: "Unknown Output" },

  // Settings schema
  SET_GRP_PLAYBACK: { zh: "播放", en: "Playback" },
  SET_GRP_SOUND: { zh: "声音", en: "Sound" },
  SET_GRP_STORAGE: { zh: "存储", en: "Storage" },
  SET_LBL_OFF: { zh: "关闭", en: "Off" },
  SET_PERSIST: {
    zh: "重启后恢复上次的曲目与队列",
    en: "Resume track & queue after restart",
  },
  SET_VOL_STEP: { zh: "音量步进", en: "Volume step" },
  SET_HIGH_GAIN: { zh: "高增益", en: "High gain" },
  SET_LOUDNESS: { zh: "响度均衡", en: "Loudness normalization" },
  SET_LOUD_PLAYER: { zh: "本机播放目标响度", en: "Local playback target loudness" },
  SET_LOUD_USBDAC: { zh: "USB DAC 目标响度", en: "USB DAC target loudness" },
  SET_LOUD_SINK: { zh: "蓝牙接收目标响度", en: "Bluetooth receiver target loudness" },
  SET_BALANCE: { zh: "左右声道平衡", en: "L/R channel balance" },
  SET_MONO: { zh: "单声道模式", en: "Mono audio" },
  SET_AUTO_MOUNT: { zh: "插入 SD 卡后自动挂载", en: "Auto-mount SD card" },

  // Storage & UMS
  STOR_HOST_NA: { zh: "桌面构建不可用", en: "Unavailable on desktop" },
  STOR_RO_INTERNAL: {
    zh: "内部存储仍在使用，U 盘模式以只读导出",
    en: "Internal storage busy; exported read-only",
  },
  STOR_NO_KERNEL_UMS: {
    zh: "当前内核不支持大容量存储",
    en: "Kernel does not support USB mass storage",
  },
  STOR_NEED_USB: { zh: "请先连接 USB 到电脑", en: "Connect USB to computer first" },
  STOR_UNMOUNT_SD: { zh: "请先卸载 SD 卡", en: "Unmount SD card first" },
  STOR_NO_SD: { zh: "未检测到 SD 卡", en: "No SD card detected" },
  STOR_RUN_DIR_ERR: { zh: "无法创建运行目录", en: "Failed to create runtime directory" },
  STOR_RECOVER_REBOOT: {
    zh: "U 盘模式恢复未完成，请重启后重试",
    en: "USB storage recovery incomplete; reboot and retry",
  },
  STOR_STATE_ERR: { zh: "无法写入运行状态", en: "Failed to write runtime state" },
  STOR_USB_BUSY: { zh: "USB 模式正被占用（USB DAC？）", en: "USB mode busy (USB DAC?)" },
  STOR_SD_ONLY: {
    zh: "内部存储未能共享，已降级为仅 SD 卡",
    en: "Internal storage unavailable; SD card only",
  },
  STOR_UMS_CFG_ERR: { zh: "无法安全配置 U 盘模式", en: "Failed to configure USB storage" },
  STOR_UMS_EN_ERR: { zh: "无法启用 U 盘模式", en: "Failed to enable USB storage" },
  STOR_UMS_SWITCH_ERR: { zh: "切换到 U 盘模式失败", en: "Failed to switch to USB storage" },
  STOR_UMS_LOCKED: {
    zh: "U 盘模式正被其他进程占用",
    en: "USB storage locked by another process",
  },
  STOR_ADB_RESTORE_ERR: {
    zh: "恢复 USB 调试模式失败",
    en: "Failed to restore USB debug mode",
  },

  // Bluetooth & BT sink
  BT_PAIR_REJECTED: {
    zh: "配对失败：对方未响应或拒绝配对",
    en: "Pairing failed: no response or rejected",
  },
  BT_POWER_TIMEOUT: {
    zh: "BlueZ 未能在 3 秒内打开蓝牙适配器",
    en: "BlueZ failed to power on adapter in 3 s",
  },
  BTSINK_STREAM_DISC: {
    zh: "接收流中断：蓝牙音频设备已断开",
    en: "Stream interrupted: Bluetooth device disconnected",
  },
  BTSINK_STREAM_ERR: { zh: "接收流中断：{0}", en: "Stream interrupted: {0}" },
  BTSINK_WRITE_ERR: { zh: "本机播放设备写入失败", en: "Local audio output write failed" },
  BTSINK_BLUEALSA_ERR: {
    zh: "无法打开 bluealsa 接收 PCM（bluealsa 是否以 -p a2dp-sink 启动？）",
    en: "Failed to open bluealsa sink PCM",
  },
  BTSINK_LOCAL_OPEN_ERR: {
    zh: "无法打开本机播放设备 hw:0,0",
    en: "Failed to open local output hw:0,0",
  },
  BTSINK_MIX_ERR: { zh: "混音源配置失败", en: "Mixer source setup failed" },
  BTSINK_RX_THREAD_ERR: { zh: "无法创建接收线程", en: "Failed to create receiver thread" },
  BTSINK_TX_THREAD_ERR: { zh: "无法创建输出线程", en: "Failed to create output thread" },
  BTSINK_MON_THREAD_ERR: {
    zh: "无法创建接收监视线程",
    en: "Failed to create monitor thread",
  },
  BTSINK_DEFAULT_DEV: { zh: "蓝牙设备", en: "Bluetooth Device" },

  // Wi-Fi & SSH
  WIFI_POWER_ERR: { zh: "无法开启 Wi-Fi 模块", en: "Failed to enable Wi-Fi" },
  WIFI_WPA_ERR: { zh: "无法连接 wpa_supplicant", en: "Failed to connect to wpa_supplicant" },
  WIFI_WRONG_KEY: { zh: "密码错误", en: "Incorrect password" },
  WIFI_AUTH_FAIL: { zh: "认证失败", en: "Authentication failed" },
  WIFI_UNSUP_SEC: { zh: "不支持该加密方式", en: "Unsupported security type" },
  SSH_NO_KEYS: { zh: "未配置 SSH 公钥（{0}）", en: "SSH public key missing ({0})" },
  SSH_START_ERR: { zh: "SSH 启动失败 (rc={0})", en: "SSH failed to start (rc={0})" },

  // AirPlay & airplayd
  AP_SPAWN_ERR: { zh: "无法启动 musicos-airplayd", en: "Failed to start musicos-airplayd" },
  AP_SCAN_TIMEOUT: { zh: "扫描 AirPlay 设备超时", en: "AirPlay scan timed out" },
  AP_NOT_FOUND_RESCAN: {
    zh: "未找到目标设备，请重新扫描",
    en: "Device not found; please rescan",
  },
  AP_NOT_FOUND: { zh: "未找到目标设备", en: "Target device not found" },
  AP_UNAVAILABLE: { zh: "AirPlay 服务不可用", en: "AirPlay service unavailable" },
  AP_CONN_ERR: { zh: "AirPlay 连接失败", en: "AirPlay connection failed" },
  AP_BIN_MISSING: { zh: "未找到 musicos-airplayd", en: "musicos-airplayd not found" },
  AP_SRP_INIT: { zh: "SRP 初始化失败", en: "SRP init failed" },
  AP_POLICY_DENY: {
    zh: "接收端访问策略拒绝（请检查家庭共享设置或密码）",
    en: "Receiver denied access (check Home access or password)",
  },
  AP_M1M2_DENY: { zh: "配对 M1/M2 被拒绝", en: "Pairing M1/M2 rejected" },
  AP_M2_ERR: { zh: "配对 M2 返回错误 {0}", en: "Pairing M2 error {0}" },
  AP_SRP_NEG: { zh: "SRP 密钥协商失败", en: "SRP key negotiation failed" },
  AP_M3M4_AUTH: {
    zh: "配对 M3/M4 认证失败（密码错误或访问受限）",
    en: "Pairing M3/M4 auth failed (wrong password or restricted)",
  },
  AP_AUTH_FAIL: {
    zh: "配对认证失败（密码错误或需同网权限）",
    en: "Pairing auth failed (wrong password or network policy)",
  },
  AP_M4_ERR: { zh: "配对 M4 错误 {0}", en: "Pairing M4 error {0}" },
  AP_PROOF_ERR: { zh: "接收端身份证明校验失败", en: "Receiver proof verification failed" },
  AP_KEY_DERIVE: { zh: "控制信道密钥派生失败", en: "Control key derivation failed" },
  AP_RAND_ERR: { zh: "随机数生成失败", en: "Random generation failed" },
  AP_TCP_ERR: { zh: "无法连接到 AirPlay 设备", en: "Cannot connect to AirPlay device" },
  AP_INFO_ERR: { zh: "GET /info 失败", en: "GET /info failed" },
  AP_UDP_BIND: { zh: "无法绑定本地音频 UDP 端口", en: "Failed to bind local audio UDP port" },
  AP_SETUP1_ENC: { zh: "SETUP 阶段 1 编码失败", en: "SETUP stage 1 encode failed" },
  AP_SETUP1_ERR: {
    zh: "SETUP 阶段 1 失败 (RTSP {0})",
    en: "SETUP stage 1 failed (RTSP {0})",
  },
  AP_SETUP2_ENC: { zh: "SETUP 阶段 2 编码失败", en: "SETUP stage 2 encode failed" },
  AP_SETUP2_ERR: {
    zh: "SETUP 阶段 2 失败 (RTSP {0})",
    en: "SETUP stage 2 failed (RTSP {0})",
  },
  AP_SETUP2_PORT: {
    zh: "SETUP 阶段 2 未返回有效音频端口",
    en: "SETUP stage 2 returned no valid audio port",
  },
  AP_HEARTBEAT: {
    zh: "AirPlay 心跳超时，连接已断开",
    en: "AirPlay heartbeat timed out, disconnected",
  },

  // USB DAC
  UAC_HOST: { zh: "USB 主机", en: "USB Host" },
  UAC_WAIT_CONN: { zh: "等待计算机连接", en: "Waiting for computer" },
  UAC_ALT_IDLE: { zh: "UAC2 · 空闲", en: "UAC2 · Idle" },
  UAC_NODE_GONE: { zh: "UAC 声卡节点消失", en: "UAC audio device lost" },
  UAC_WAIT_RECONN: { zh: "等待计算机重新连接", en: "Waiting for reconnection" },
  UAC_HOST_DISC: { zh: "计算机已断开 USB 音频连接", en: "Computer disconnected USB audio" },
  UAC_HB_ERR: { zh: "心跳线程启动失败", en: "Heartbeat thread failed" },
  UAC_GADGET_ERR: { zh: "无法切换 USB 音频功能", en: "Failed to switch USB audio gadget" },
  UAC_NO_CARD: { zh: "UAC 声卡未出现（card {0}）", en: "UAC audio card missing (card {0})" },
  UAC_NL_ERR: { zh: "无法监听 NETLINK_UAC2", en: "Failed to monitor NETLINK_UAC2" },
  UAC_RECONN_ERR: { zh: "重新连接 USB 声卡失败", en: "Failed to reconnect USB DAC" },
  UAC_POLL_ERR: { zh: "USB 声卡事件轮询失败", en: "USB DAC event poll failed" },
  UAC_START_ERR: { zh: "USB 声卡启动失败", en: "Failed to start USB DAC" },
  UAC_USB_BUSY: { zh: "USB 模式正被占用（U 盘？）", en: "USB mode busy (USB storage?)" },
  UAC_THREAD_ERR: { zh: "无法创建 USB 音频线程", en: "Failed to create USB audio thread" },
  UAC_STUB: {
    zh: "桌面构建没有 UAC gadget 与本地音频桥接。",
    en: "Desktop build has no UAC gadget.",
  },
  UAC_NON_PCM_FMT: {
    zh: "主机切换到 {0}；当前仅支持 PCM",
    en: "Host switched to {0}; only PCM is supported",
  },
  UAC_NON_PCM: { zh: "非 PCM", en: "Non-PCM" },
  UAC_NO_RATE: {
    zh: "主机没有提供有效的采样率",
    en: "Host provided no valid sample rate",
  },
  UAC_RATE_UNSUP: {
    zh: "采样率 {0} Hz 不被音频设备支持",
    en: "Sample rate {0} Hz not supported",
  },
  UAC_CAP_OPEN: { zh: "打开 UAC 采集失败：{0}", en: "UAC capture open failed: {0}" },
  UAC_CAP_START: { zh: "启动 UAC 采集失败：{0}", en: "UAC capture start failed: {0}" },
  UAC_OUT_OPEN: { zh: "打开输出 {0} 失败：{1}", en: "Output {0} open failed: {1}" },
  UAC_NO_OUTPUT: {
    zh: "蓝牙与本机输出均无法打开",
    en: "Neither Bluetooth nor local output opened",
  },
  UAC_LOCAL_SWITCH: { zh: "本机输出切换失败", en: "Failed to switch to local output" },
  UAC_CAP_XRUN: {
    zh: "UAC 采集缓冲溢出，无法恢复",
    en: "UAC capture overrun (unrecoverable)",
  },
  UAC_CAP_READ: { zh: "UAC 采集读取出错", en: "UAC capture read error" },
  UAC_OUT_PREP: { zh: "本机输出准备失败", en: "Local output prepare failed" },
  UAC_OUT_XRUN: {
    zh: "本机输出缓冲欠载，无法恢复",
    en: "Local output underrun (unrecoverable)",
  },
  UAC_SIM_OFF: { zh: "USB 声卡未启用", en: "USB DAC not enabled" },
  UAC_SIM_SWITCH: { zh: "正在切换 USB 功能", en: "Switching USB mode" },
  UAC_SIM_DISC: { zh: "主机已断开", en: "Host disconnected" },

  // EQ math, profiles, and hardware backend
  EQ_PRESET_FLAT: { zh: "平坦", en: "Flat" },
  EQ_PRESET_BASS: { zh: "低音", en: "Bass" },
  EQ_PRESET_VOCAL: { zh: "人声", en: "Vocal" },
  EQ_PRESET_TREBLE: { zh: "高音", en: "Treble" },
  EQ_PRESET_CUSTOM: { zh: "自定义", en: "Custom" },
  EQ_FAM_48K: { zh: "48 kHz 族", en: "48 kHz family" },
  EQ_FAM_44K1: { zh: "44.1 kHz 族", en: "44.1 kHz family" },
  EQ_TYPE_LS: { zh: "低架", en: "Low Shelf" },
  EQ_TYPE_PK: { zh: "峰值", en: "Peak" },
  EQ_TYPE_HS: { zh: "高架", en: "High Shelf" },
  EQ_TYPE_NOTCH: { zh: "陷波", en: "Notch" },
  EQ_TYPE_AP: { zh: "全通", en: "All-Pass" },
  EQ_INVALID: { zh: "参数无效", en: "Invalid parameters" },
  EQ_BAND_INVALID: { zh: "第 {0} 段参数无效", en: "Band {0} has invalid parameters" },
  EQ_BAND_Q37: {
    zh: "第 {0} 段 Q37 溢出：降低增益，或让 preamp 自动补偿",
    en: "Band {0} Q37 overflow: lower gain or use auto preamp",
  },
  EQ_BAND_UNSTABLE: {
    zh: "第 {0} 段不稳定：降低 Q 或增益",
    en: "Band {0} unstable: lower Q or gain",
  },
  EQ_PEAK_HIGH: {
    zh: "总响应峰值 {0} dBFS，请增加 preamp 或降低增益",
    en: "Peak {0} dBFS: lower gain or adjust preamp",
  },
  EQ_FAM_UNKNOWN: { zh: "未知采样率族", en: "Unknown sample rate family" },
  EQ_PREAMP_INVALID: { zh: "preamp 无效", en: "Invalid preamp" },
  EQ_PREAMP_Q37: { zh: "preamp 分配后 Q37 溢出", en: "Q37 overflow after preamp" },
  EQ_NO_BACKEND: { zh: "硬件 EQ 后端不可用", en: "Hardware EQ backend unavailable" },
  EQ_NO_PROC: {
    zh: "硬件 EQ 不可用：缺少 tone table/apply 接口",
    en: "Hardware EQ unavailable: missing tone interface",
  },
  EQ_SUBMIT_WRITE: { zh: "无法提交 EQ 写入任务", en: "Failed to queue EQ write" },
  EQ_SUBMIT_RESTORE: { zh: "无法提交 EQ 恢复任务", en: "Failed to queue EQ restore" },
  EQ_MIX_BUSY: {
    zh: "混音进行中，无法写入硬件 EQ，请先退出混音",
    en: "Exit mixing before applying hardware EQ",
  },
  EQ_EXT_BUSY: {
    zh: "USB 声卡或蓝牙接收占用输出，请先退出该模式",
    en: "Exit USB DAC / BT receiver before applying EQ",
  },
  EQ_PAUSE_ERR: { zh: "无法暂停播放", en: "Failed to pause playback" },
  EQ_PAUSE_TIMEOUT: {
    zh: "暂停播放超时，未写入 EQ",
    en: "Pause timed out; EQ not applied",
  },
  EQ_GATE_ERR: {
    zh: "音频暂停门未接，拒绝在设备上直接写 tone RAM",
    en: "Audio pause gate missing; refused tone RAM write",
  },
  EQ_READY_SIM: { zh: "EQ 就绪（host 模拟）", en: "EQ ready (host sim)" },
  EQ_READY_HW: { zh: "硬件 EQ 就绪", en: "Hardware EQ ready" },
  EQ_BACKEND_NA: { zh: "EQ 后端不可用", en: "EQ backend unavailable" },
  EQ_WRITE_ERR: { zh: "写入 tct_sg 失败", en: "Failed to write tct_sg" },
  EQ_APPLY_ERR: { zh: "触发 apply 失败", en: "Failed to trigger EQ apply" },
  EQ_READBACK_ERR: { zh: "读回 tct_sg 失败", en: "Failed to read back tct_sg" },
  EQ_READBACK_MISMATCH: { zh: "tct_sg 读回不一致", en: "tct_sg readback mismatch" },
  EQ_CHECKSUM_ERR: { zh: "校验和生成失败", en: "Checksum generation failed" },
  EQ_APPLIED_SIM: { zh: "已应用（host 模拟）", en: "Applied (host sim)" },
  EQ_APPLIED_HW: { zh: "硬件 EQ 已应用", en: "Hardware EQ applied" },
  EQ_RESTORED_STOCK: { zh: "已恢复原厂 tone table", en: "Stock tone table restored" },
  EQ_RESTORED_ID: {
    zh: "无原厂备份：已写 identity tone table",
    en: "No stock backup: wrote identity tone table",
  },
  EQ_NOT_SAVED: { zh: "{0}；配置未保存", en: "{0}; config not saved" },
  EQ_PROF_SAVE_ERR: { zh: "保存 EQ 配置失败", en: "Failed to save EQ profile" },
  EQ_PROF_TOO_LARGE: { zh: "EQ 配置过大", en: "EQ profile too large" },
  EQ_PROF_INVALID: {
    zh: "EQ 配置无效，保留当前设置",
    en: "Invalid EQ profile; kept current",
  },
  EQ_PROF_MKDIR: {
    zh: "无法创建 EQ 配置目录",
    en: "Failed to create EQ profile directory",
  },
  EQ_PROF_EMPTY_NAME: { zh: "名称不能为空", en: "Name cannot be empty" },
  EQ_PROF_NAME_LONG: { zh: "名称最多 24 个字符", en: "Name max 24 characters" },
  EQ_PROF_NAME_BAD: { zh: "名称包含非法字符", en: "Name contains invalid characters" },
  EQ_PROF_LIMIT: { zh: "配置数量已达上限", en: "Maximum profile count reached" },
  EQ_PROF_READDIR: { zh: "无法读取配置目录", en: "Failed to read profile directory" },
  EQ_PROF_DUP: { zh: "同名配置已存在", en: "Profile name already exists" },
  EQ_PROF_NOT_FOUND: { zh: "配置不存在", en: "Profile not found" },
  EQ_PROF_DEL_ERR: { zh: "删除配置失败", en: "Failed to delete profile" },
  EQ_PROF_ACTIVE_ERR: { zh: "无法保存当前配置", en: "Failed to save active profile" },
};

const PREFIX_TOKEN_RE = /^[A-Z0-9_]+:\s*(@i18n:.+)$/;

export function localizeDaemonToken(
  raw: string | null | undefined,
  lang: Lang,
  depth = 0
): string {
  if (!raw) return "";
  let token = raw;
  if (!token.startsWith("@i18n:")) {
    const match = PREFIX_TOKEN_RE.exec(token);
    if (!match) return raw;
    token = match[1];
  }

  const body = token.slice(6);
  const parts = body.split("|");
  const key = parts[0];
  const entry = DAEMON_TOKENS[key];
  if (!entry) return raw;

  const template = lang === "en-US" ? entry.en : entry.zh;
  if (parts.length === 1) return template;

  return template.replace(/\{(\d+)\}/g, (whole, idxStr) => {
    const idx = Number(idxStr);
    const arg = parts[idx + 1];
    if (arg === undefined) return whole;
    if (depth < 4 && arg.startsWith("@i18n:")) {
      return localizeDaemonToken(arg, lang, depth + 1);
    }
    return arg;
  });
}
