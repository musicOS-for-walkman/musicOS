# 前端控制面协议 v2

<!-- SPDX-License-Identifier: MIT -->
本文及其中 musicOS 原创协议示例采用 [MIT License](../LICENSES/MIT.txt)，第三方材料保留原许可。

- 状态：**Hot**（2026-12-10 建立，ADR-0100 D6）
- 事实源：本文是线上控制面协议的唯一热文档。`docs/notes/2026-12-04-split-default-spec-v1.md` §4 的协议契约**派生自本文**，ADR-0098 D3/D6 只记录演进理由。
- 校验：`python3 scripts/arch-check.py` 的 **A15** 逐条比对本文件登记的方法集合与 `player/core/rpc_*.c` 的方法注册表，任何一侧多出或缺少方法都会让 `make lint` 失败。
- 版本：协议 `2`；规格 `v1.0.1`（含 `session.operation_result` → `system.op_result` 的勘误）。

---

## 1. 传输与分帧

| 项 | 契约 |
|---|---|
| 端点 | `/run/musicos/core.sock`（桌面宿主为私有临时 socket 路径），`AF_UNIX` `SOCK_STREAM`，权限 `0660` |
| 帧 | 每行一个 UTF-8 JSON 对象，`\n` 结尾，允许 `\r\n`；单帧上限 **256 KiB**（`RPC_MAX_LINE`） |
| 连接 | 最多 8 个并发连接（`RPC_MAX_CLIENTS`）；每连接 200 ms `SO_RCVTIMEO`/`SO_SNDTIMEO`，慢读不阻塞守护进程 |
| 进程内通道 | 同一套分帧与分发经 `core/rpc_inproc.c` 的双工环运行（`mf-test`、wasm）。两条通道跑同一套 `rpc-test` 用例 |
| PCM | 不走控制面：只读 SHM tap，见 §8 |

首请求必须是 `session.hello`；握手前任何业务方法返回 `NOT_HELLO`。

## 2. 握手（`session.hello`）

请求参数：`protocol_version: 2`（整数，必须精确为 2）、`client`（字符串）、`role`（`primary` / `controller` / `observer` / `webd`）、`subscribe`（字符串数组，`"*"` 表示全部事件）。

- 版本不匹配或缺失：返回 `PROTOCOL_UNSUPPORTED`（错误体含支持版本 `2`），随后关闭连接。
- 角色权限矩阵：`observer` 严格只读（禁止调用任何 `W` 方法与 `frontend.ack`，违者返回 `ROLE_TAKEN`）；`controller` 可调用全部只读与用户 `W` 方法；`primary` 全实例唯一（冲突返回 `ROLE_TAKEN`），且是唯一允许调用 `frontend.ack` 的角色；`webd` 为 `musicos-webd` 专用受限服务角色，握手时通过 `SO_PEERCRED` 强制校验对端 UID（设备端仅允许 `musicos-web` UID 3020 或 root，未授权返回 `ROLE_TAKEN`），且受显式方法白名单约束（禁止关机、前端切换、Wi-Fi/SSH 配置、存储写入及自批设备确认）。已握手的连接禁止再次调用 `session.hello`（返回 `BAD_REQUEST`），不允许在同一连接上重新协商或升权角色。
- 成功响应携带完整快照：`protocol_version`、能力位、设备/面板信息、tap 端点、初始 `session_generation`、连接内 `seq` 水位（初始 `0`）。
- 快照的 `power` 对象为 `{state, backlight, fade, mode}`；平台有电量计时另带 `battery_capacity`（百分比，-1 未知）、`battery_mv`、`battery_charging`，供前端在首个 `power.battery` 事件之前画出状态栏电量。`state` 是权威面板态（`active`/`dim`/`off`），前端据此决定是否重建 presenter。

## 3. 请求信封与提交点

```json
{"id": 12, "method": "volume.set",
 "params": {"value": 41, "op_id": "...", "session_generation": {
   "daemon_instance": "…16 hex…", "library_generation": 7, "queue_epoch": 3}}}
```

- **读写判定**：只读方法（§5 标 `R`）不需要 `op_id`/`session_generation`；所有标 `W` 的方法两者都必须携带。`frontend.ack` 是唯一例外：它不带 `session_generation`，而由在途转换的 `(event, ack_id, 期限)` 校验。
- **提交点校验**：三元组必须与 daemon 当前值完全一致，否则 `STALE`。旧代次不会被重绑到新代次。
- **曲目身份**：定点操作携带渲染时的 `track_uid` + `path`，队列重复项还要匹配具体行；`queue.set`/`queue.set_shuffled` 的每个候选都带 UID 与路径，整批校验后才执行。

## 4. 幂等、操作账本与结果查询

- `op_id` 在实例内唯一，重连可复用；服务端在 `session_generation` 校验之前先查询已登记的 `op_id`，同 ID 且方法/参数完全一致的重试直接重放原终态或返回 `BUSY`（即使该操作本身推进了 `queue_epoch` 也不会误报 `STALE`），绝不重放副作用；同 ID 换请求返回 `BAD_PARAMS`。
- 变更回包携带 `op_id` 与 `pending` / `applied` / `rejected` / `not_executed`，`applied` 可辨认实际提交点。
- 结果查询方法为 **`system.op_result`**（`params.op_id`，可选 `daemon_instance`）。终态至少保留 60 s；可重连通道上已发出的在途操作在短暂断连时保持 `PENDING`，重连到同一 `daemon_instance` 后自动经 `system.op_result` 核实终态；跨实例或查不到且无法核实时报告 `OUTCOME_UNKNOWN`，该 ID 仍不得再次执行。
- **不要**使用 `session.operation_result`：该名称从未存在于代码中，是历史文档笔误（spec v1.0.1 已勘误）。

## 5. 方法表

`R` = 只读（无需提交点），`W` = 变更（必须 `op_id` + `session_generation`）。读写判定由 [`daemon/rpc/rpc_ack.c`](../player/daemon/rpc/rpc_ack.c) 的 `rpc_method_is_mutating()` 决定，本节与它逐条一致；新增方法必须同时更新两处。

| 方法 | 型 | 要点 |
|---|---|---|
| `session.hello` | R | 握手；见 §2 |
| `session.ping` | R | `{"ok":true,"uptime_ms"}` |
| `session.get` | R | 当前角色、客户端名、订阅状态 |
| `session.set` | W | 设置持久化会话字段（如音量记忆） |
| `session.subscribe` | R | 更新事件订阅（`["*"]` 或具体事件名） |
| `state.snapshot` | R | 播放/队列/音量/路由/存储/外设/电源的权威快照 + `session_generation` + `seq` |
| `system.info` | R | pid、实例身份、primary 归属、协议版本 |
| `system.op_result` | R | 按 `op_id` 查询操作终态 |
| `system.shutdown` | W | 受理关机流程（受理 ≠ 完成） |
| `system.enter_ums` | W | 请求进入 UMS 导出 |
| `system.switch_frontend` | W | 按 `/etc/musicos/frontends.json` manifest 的 `id`（或已登记规范路径）请求 launcher 热切换前端，拒绝未登记可执行文件 |
| `playback.play` | W | 开始播放 |
| `playback.pause` | W | 暂停 |
| `playback.toggle` | W | 播放/暂停切换 |
| `playback.stop` | W | 停止 |
| `playback.next` | W | 下一首 |
| `playback.prev` | W | 上一首 |
| `playback.seek` | W | `position_ms` 跳转 |
| `playback.set_mode` | W | 播放模式（顺序/单曲/随机） |
| `queue.get` | R | 分页读取队列（按提交点返回或 `STALE`） |
| `queue.set` | W | 整批替换队列（逐项 UID+path） |
| `queue.set_shuffled` | W | 以随机顺序建立队列（先整批校验） |
| `queue.play_index` | W | 播放指定行 |
| `queue.set_repeat` | W | 重复模式 |
| `queue.set_shuffle` | W | 随机模式开关 |
| `volume.get` | R | 音量轴 0..120 与步进 |
| `volume.set` | W | 绝对值设置 |
| `volume.step` | W | `dir: 1/-1` 步进 |
| `volume.set_loudness` | W | 响度均衡开关/目标 |
| `loudness.get` | R | 曲目响度分析结果 |
| `loudness.request` | W | 请求分析指定曲目 |
| `library.list` | R | 分页曲库（过滤/排序/窗口） |
| `library.stats` | R | 曲目/艺术家/专辑计数与扫描状态 |
| `library.dirs` | R | 曲库根目录与忽略列表 |
| `library.playlists` | R | 歌单列表 |
| `library.playlist_tracks` | R | 歌单曲目（按提交点） |
| `library.playlist_refresh` | W | 重新读取 m3u |
| `library.scan` | W | 触发扫描 |
| `library.rebuild` | W | 清空曲库索引并触发全量重建 |
| `library.scan_status` | R | 扫描进度 |
| `library.set_dir_ignored` | W | 目录忽略开关 |
| `settings.get` | R | 读取设置项（`key`） |
| `settings.schema` | R | 设置项 schema（数据驱动渲染） |
| `settings.set` | W | 写入设置项 |
| `storage.get` | R | 介质挂载状态、自动挂载开关、UMS 状态；用量按 `internal`（/contents）与 `sd`（SD 卡）两个对象返回 |
| `storage.mount` | W | 挂载 SD/内部介质 |
| `storage.unmount` | W | 卸载介质 |
| `storage.set_auto_mount` | W | 自动挂载开关 |
| `storage.ums` | W | UMS 导出辅助（start/stop/recover） |
| `power.get` | R | 电源配置与当前状态 |
| `power.battery` | R | 电量/电压/充电 |
| `power.set` | W | 屏幕/背光等单项设置 |
| `power.set_config` | W | 整份 `power.conf` schema v2 提交 |
| `power.set_screen` | W | 请求屏幕目标状态 |
| `power.poke` | W | 用户活动打点（唤醒/续期） |
| `power.dialog_closed` | W | 前端电源对话框已关闭 |
| `route.get` | R | 当前输出路由与混音源 |
| `route.set_mix` | W | 双源混音设置 |
| `audio.set_mix` | W | 混音电平 |
| `audio.set_mix_format` | W | 混音采样格式 |
| `display.get` | R | 显示/GPU 开关与缩略图策略 |
| `display.set` | W | 显示设置写入 |
| `region.get` | R | 当前时区、12/24 小时制、自动对时开关与 NTP 同步状态 |
| `region.set` | W | 更新并持久化 `timezone` / `clock_24h` / `ntp_auto`（`region.conf`） |
| `region.set_time` | W | 手动设置系统时间（`epoch_s`，写 `CLOCK_REALTIME` 并尽力同步 RTC；桌面构建返回 `NOT_SUPPORTED`） |
| `region.ntp_sync` | W | 异步触发一次 NTP 对时（进行中返回 `BUSY`） |
| `bt.get` | R | 蓝牙适配器/连接状态（含可用/首选编码、LDAC 码率与空闲自动关闭计时） |
| `bt.power` | W | 适配器上下电 |
| `bt.scan` | W | 扫描 |
| `bt.pair` | W | 配对 |
| `bt.connect` | W | 连接/断开 |
| `bt.forget` | W | 忘记已配对设备（`address`） |
| `bt.set_auto_off` | W | 设置空闲无连接自动关闭蓝牙超时秒数（`seconds`，持久化到 `bt.conf`） |
| `bt.set_codec` | W | 设置首选 A2DP 编码（`codec`: `auto`/`LDAC`/`AAC`/`SBC`）与 LDAC 码率模式（`ldac_quality`: `abr`/`hq`/`sq`/`mq`），已连接时尝试热切换 |
| `wifi.get` | R | Wi-Fi 状态、扫描结果、已保存网络与无线 SSH 状态 |
| `wifi.power` | W | Wi-Fi 开关（`on: 0\|1`，默认关闭，持久化到 `prefs.json`） |
| `wifi.scan` | W | 触发主动 2.4 GHz 扫描 |
| `wifi.connect` | W | 连接指定 `ssid`（可选 `psk`，PBKDF2 落盘且绝不回显/记日志） |
| `wifi.disconnect` | W | 断开当前 Wi-Fi 连接 |
| `wifi.forget` | W | 忘记已保存网络（`ssid`） |
| `wifi.config` | W | 更新 `keep_awake`（休眠保活）或 `ssh_enabled`（公钥 SSH 开关） |
| `airplay.get` | R | AirPlay 发射端状态、当前连接与局域网发现的接收端列表 |
| `airplay.enable` | W | AirPlay 发射开关（`on: 0\|1`，按需启停 `musicos-airplayd`） |
| `airplay.scan` | W | 触发局域网 mDNS `_airplay._tcp.local.` 扫描 |
| `airplay.connect` | W | 连接指定 AirPlay 接收端（`id`，可选 `pin` 绝不回显/记日志） |
| `airplay.disconnect` | W | 断开当前 AirPlay 发射会话并恢复本机输出 |
| `web.get` | R | Web/MCP 服务状态（模式、运行态、访问 URL、活跃配对码、待决确认与防休眠租约） |
| `web.set_mode` | W | 切换 Web 服务暴露模式（`mode`: `off`/`lan`/`tunnel`，仅 `primary`/`controller`） |
| `web.set_high_security` | W | 开关高安全模式（`on: 0\|1`，默认 `1`，仅 `primary`/`controller`） |
| `web.pair_start` | W | 生成 8 位一次性浏览器配对码（5 min 有效，仅 `primary`/`controller`） |
| `web.pair_stop` | W | 关闭/消费当前浏览器配对码 |
| `web.confirm_request` | R* | `musicos-webd` 发起设备端二次确认模态（仅 `webd` 角色，无 `session_generation`） |
| `web.confirm_decide` | W | 设备 UI 允许/拒绝待决确认（`confirm_id` + `approved: 0\|1`，仅 `primary`/`controller`） |
| `web.revoke_all` | W | 吊销全部浏览器会话与 Agent token（仅 `primary`/`controller`） |
| `web.lease` | R* | `musicos-webd` 续期或释放临时 `power_inhibit_mem` 租约（`ttl_s`: `0..600`，仅 `webd` 角色） |
| `web.quiesce_ack` | R* | `musicos-webd` 确认已完成存储静默与句柄释放（`quiesce_id`，仅 `webd` 角色） |
| `btsink.get` | R | 蓝牙接收器状态 |
| `btsink.set` | W | 接收器开关/编码 |
| `btsink.forget` | W | 接收器页忘记配对设备（`address`） |
| `btsink.scope` | R | 外接输入示波器 PCM（JSON 数组，过渡实现，见 §8） |
| `usbdac.get` | R | USB DAC 状态 |
| `usbdac.set` | W | DAC 开关/参数 |
| `usbdac.set_buffer` | W | 缓冲/延迟档位 |
| `usbdac.scope` | R | 外接输入示波器 PCM（同 `btsink.scope`） |
| `eq.get` | R | 硬件 EQ 当前曲线/状态/补偿值 |
| `eq.set_band` | W | 单段增益/Q/频率 |
| `eq.set_preamp` | W | 前级 |
| `eq.set_curve` | W | 整条曲线提交（含 `view`） |
| `eq.apply` | W | 异步应用到 CXD3778GF（返回 `pending:true`，终态由 `op.finished`/`system.op_result` 上报） |
| `eq.restore` | W | 异步恢复原厂/identity tone table 并重置曲线 |
| `eq.apply_result` | R | 按 `seq` 查询写表结果 |
| `eq.profile_list` | R | 列出已保存的按耳机 EQ Profile 及当前激活项 |
| `eq.profile_load` | W | 载入指定 Profile（默认立即提交硬件写表） |
| `eq.profile_save` | W | 将当前曲线保存为新 Profile（`name`）或覆写已有 Profile（`id`） |
| `eq.profile_rename` | W | 重命名指定 EQ Profile |
| `eq.profile_delete` | W | 删除指定 EQ Profile |
| `artwork.resolve` | R | 封面解码为 ARGB8888 文件（§8） |
| `frontend.ack` | R* | 屏幕/休眠转换 ACK（请求参数 `event` + `id`，其中 `id` 即事件下发的 `ack_id`），无 `session_generation` |

## 6. 事件表

每帧：`{"event":"<name>","seq":<n>,"session_generation":{…},"data":{…}}`，无 `id`。

| 事件 | 触发 | data 要点 |
|---|---|---|
| `state.heartbeat` | 每 5 s | 连接与水位健康 |
| `playback.state` | 播放状态变化 | 状态、曲目、模式 |
| `playback.position` | 播放进度（≥1 Hz） | `position_ms`/`duration_ms` |
| `queue.changed` | 队列/随机/重复变化 | 新队列摘要 |
| `volume.changed` | 音量变化 | `value`、`source`（`key`/`avrcp`/`client`） |
| `artwork.ready` | 后台缩略图完成 | `path`、`side` |
| `bt.changed` | 蓝牙状态 | 适配器/连接/编码 |
| `wifi.changed` | Wi-Fi 状态 | `state`/`powered`/`connected`/`ssid`/`ip`/`rssi`/`ssh_running` |
| `airplay.changed` | AirPlay 发射状态 | `state`/`enabled`/`connected`/`streaming`/`current_id`/`current_name`/`codec`/`sample_rate` |
| `web.changed` | Web/MCP 服务状态变化 | `web.get` 同构对象（模式、URL、配对码、确认与租约状态） |
| `web.confirm` | 请求设备端二次确认 | `confirm_id`/`kind`/`name`/`scopes`/`code`/`source`/`ttl_s` |
| `web.confirm_result` | 设备端确认终态 | `confirm_id`、`decision`（`approved`/`denied`/`expired`） |
| `web.quiesce` | 存储静默指令（UMS/卸载前） | `quiesce_id`、`storage_busy` |
| `web.revoke_all` | 设备端吊销全部会话 | `reason` |
| `eq.changed` | EQ 曲线/时钟族/写表状态变化 | `eq.get` 同构对象 |
| `power.battery` | 抽样上报 | 电量/电压/充电 |
| `power.screen_off` | 熄屏转换 | `ack_id`、目标 |
| `power.screen_on` | 亮屏转换 | `ack_id`、目标 |
| `power.suspend_resume` | 休眠/唤醒握手 | `ack_id` |
| `power.screen_applied` | 转换结束 | 原事件名、`ack_id`、`acked` |
| `toast` | 前端提示 | 文本与级别 |
| `op.finished` | 异步操作终态 | `op_id`、终态 |

序号按连接独立递增，且仅对命中该连接订阅过滤器的事件推进（因此按具体事件名订阅时同样保持连续，无虚假缺口）；客户端从 `snapshot.seq + 1` 检查缺口。发现缺口、环满、`STALE`、心跳超时或断连 → 进入重同步：保留旧视图只读，重新拉快照/分页并在同代校验后原子发布；分页期间到达的快照后事件按序缓冲并在提交后重放（若发生缺口、缓冲溢出或曲库代次变化则自动重启重同步）。服务端事件非阻塞写出遇到半帧 `EAGAIN` 时直接关闭连接，避免破坏 NDJSON 帧边界。

## 7. 错误码

| 码 | 语义 | 客户端动作 |
|---|---|---|
| `PROTOCOL_UNSUPPORTED` | 未精确声明协议 2 | 记录并断连 |
| `NOT_HELLO` | 握手前发业务请求 | 先发 `session.hello` |
| `ROLE_TAKEN` | 已有 primary / observer 调写方法 / 非 primary 发 ACK | 等待交接或换角色 |
| `BAD_REQUEST` | 非 JSON 对象或缺失 `method` | 修正调用方 |
| `BAD_PARAMS` | 缺必填字段/类型错/同 ID 换请求 | 终止本次提交 |
| `METHOD_NOT_FOUND` | 未注册方法 | 修正调用方 |
| `STALE` | 提交点/曲目/转换已失效 | 同步权威状态，用户重新选择 |
| `BUSY` | 所有权或前置操作占用 | 等待或查原操作 |
| `OVERLOAD` / `TOO_LARGE` | 队列或帧超限 | 退避/拆分 |
| `NOT_FOUND` | 目标不存在（封面/曲目） | 显示占位 |
| `NOT_SUPPORTED` | 首发关闭的能力被请求开启 | 显示不可用 |
| `NOT_READABLE` / `IO_ERROR` | I/O 失败 | 按领域状态恢复 |
| `OUTCOME_UNKNOWN` | 原操作结果无法核实 | 查询与同步，禁止自动重发 |
| `INTERNAL` | 未分类失败 | 记录并报告 |

## 8. 数据面契约

### PCM tap（`MusicosTapShm`）

`wire/tap_shm.h` 定义的只读环：`magic = 0x4D544150`（"MTAP"）、`version = 1`、`sample_rate`、`channels = 2`、`active_sources` 位图（bit0 local / bit1 usbdac / bit2 btsink / bit2=4 mix）、`ring_frames = 32768`、单调 `write_frame`、`peak_l`/`peak_r`、单调饱和计数 `clip_seq`（混音输出削波递增），后跟 `pcm[32768*2]`（S16 交织立体声）。读者用 `tap_reader_read()` 按 `write_frame` 检测回绕，或用 `tap_reader_meter()` 增量扫描新帧峰值与过载计数，绝不写映射。

### 封面缓存

`artwork.resolve` 把任意封面解码/裁剪/缩放到 `max_side`（32..1024，默认 448）并写成 `<配置目录>/cache/art/<fnv1a(src):08x>-<side>-<mtime:llx>-<size:llx>.argb`，内容为 `side*side*4` 字节 **B,G,R,A**（LVGL ARGB8888 的字节序，非 LVGL 依赖）。返回 `{"path","width","height","stride","bytes","format":"argb8888","cached"}`；`nowait: true` 时未命中返回 `{"pending":1}` 并在完成时发 `artwork.ready`。`artwork.ready.data.path` 是**请求时的源路径**（不是缓存文件名），`side` 是缩放边长；前端收到后再调用一次 `artwork.resolve` 即命中缓存并拿到 `.argb` 文件路径（`libmusicos_frontend.a` 以 `MF_EV_ARTWORK_READY` 同时携带 `source_path` 与 `path` 表达这一点）。

### wasm 打包清单

`make wasm` 的 `manifest`/预载清单（字体、示例媒体、封面帧）由 `player/Makefile` 的 `--preload-file` 行定义；前端 SDK 只依赖协议，不依赖清单内容。

## 9. 时限（来自 spec §7，摘要）

| 项 | 值 |
|---|---|
| 单次 RPC handler / 控制循环占用 | ≤ 25 ms |
| 请求到完整回包 | ≤ 5 s |
| 事件完整交付 | ≤ 1 s |
| 心跳 / 失联判定 | 5 s / 12 s |
| 重同步单次重拉 / 总预算 | 5 s / 30 s |
| 操作终态保留 | ≥ 60 s |
| 屏幕 ACK 窗口 | 500 ms（失败后 ≤1 s 重试，≤15 s 收敛或降级） |

## 10. 变更流程

1. 改方法/事件/字段 → 先改本文与 `core/rpc_*.c`，同一个提交内完成，`A15` 必须绿。
2. 破坏性变更（改名、删字段、改语义）→ 走 spec 勘误/版本流程，不在线上加别名（`session.operation_result` 的教训）。
3. 新增变更方法 → 必须同时回答：`op_id`、`session_generation`、STALE 判定、事件通知，缺一不得合入。
4. 前端 SDK（`libmusicos_frontend.a`）落地后，本文的方法表就是 SDK 的契约测试输入。
5. **Phase 1a 实现范围（2026-12-11）**：`libmusicos_frontend.a` 已按本文实现 `session.hello`、`state.snapshot`、`playback.{play,pause,toggle,stop,next,prev,seek,set_mode}`、`queue.{play_index,set_shuffle,set_repeat}`、`volume.{set,step,set_loudness}`、`power.{set_screen,poke,dialog_closed}`、`library.{scan,set_dir_ignored}`、`system.{shutdown,op_result}`、`frontend.ack` 与相应事件（`playback.*` / `queue.changed` / `volume.changed` / `power.*` / `toast` / `op.finished`）；`make mf-test` 在 AF_UNIX 与进程内两条通道验证握手、提交点与 `STALE`、`seq` 缺口、心跳与 ACK、`system.op_result`。
6. **Phase 1b 实现范围（2026-12-11）**：SDK 已补齐 `library.list`（128 行/页全量窗口，严格同代且行索引连续）、`library.dirs`、`library.playlists`、`settings.schema`、`route.get`、`storage.*`、`bt.*`、`btsink.*`、`usbdac.*`、`eq.*`、`display.*`、`queue.{set,set_shuffled}`、`library.playlist_refresh`、`loudness.request`、`system.{enter_ums,switch_frontend}`、`artwork.resolve` 与 `btsink.scope`/`usbdac.scope`（后者在 SDK 内为非阻塞缓存，`ARCH-04` 再切 SHM）。领域读在 `mf_tick()` 内以每 200 ms 一个请求节流刷新；`artwork.ready` / `bt.changed` 等事件映射为强类型 `MF_EV_*`。`make mf-test` 增加 4096 曲目 × 30 轮重同步与 LSan 压力门禁（`make mf-leak-test`）。
