# musicOS player — WebAssembly 体验版

浏览器里跑同一套 480×800 LVGL UI 与播放引擎，用来在线体验（ADR-0059）。
当前是 **P0**：内置曲库 + 完整 UI + 播放已跑通；选本地目录、sim 硬件后端、DPR 2x
渲染还没做（TODO WEB）。

## 构建

Emscripten 用发行版包即可（Arch：`pacman -S emscripten`，wrapper 在
`/usr/lib/emscripten`，不在 PATH 里）。缓存目录必须可写：

```sh
cd musicOS

# 1) 交叉编译 FFmpeg（裁剪：audio-only + 需要的 demuxer/decoder）与 TagLib
JOBS=$(nproc) ./scripts/wasm-deps.sh        # 产物在 .tools/wasm-deps

# 2) 演示曲库（3 首 128k AAC + 封面；不入库）
LIMIT=3 OFFSET=2 ./scripts/wasm-demo-media.sh "/path/to/Album Dir"

# 3) UI 字体子集（Source Han Sans -> ~100 KB 的 .otf）与真机外框
./scripts/wasm-font.sh
./scripts/wasm-frame.sh

# 4) 构建 + 起服务
PATH=/usr/lib/emscripten:$PATH EM_CACHE=$PWD/.tmp/emcache \
    make -C player wasm -j"$(nproc)"
./scripts/wasm-serve.py --port 8111
# http://127.0.0.1:8111/
```

`player/dist/` 里是 `index.html` / `index.js` / `index.wasm` / `index.data` /
`wasm-audio-worklet.js`，可以整体丢到任何静态托管（但必须带 COOP/COEP，见下）。

## 屏幕位置

外框是一张 442×917 的 NW-ZX300A 正面照，**原图不做任何处理**：我们的 UI 是整块不透明
画布，直接盖在照片的屏幕上。当前矩形 `SX=63 SY=95 SW=313 SH=522`（宽高比 0.5996），
常量在 `shell.html`（`#screen`）与 `scripts/wasm-frame.sh` 两处，改一处必须同步另一处。
换照片后用拟合工具量：

    ./scripts/wasm-serve.py --port 8111
    open http://127.0.0.1:8111/frame-fit.html

拖框、四角缩放（锁定 480:800）、方向键微调、"预览 UI" 叠一张真实 480×800 截图，
然后把复制出来的 `SX=.. SY=.. SW=.. SH=..` 发回来。

画布的 backing store 由 SDL 的 `SDL_WINDOW_ALLOW_HIGHDPI` 决定：等于 CSS 尺寸 ×
`devicePixelRatio`，所以一个画布像素正好落在一个设备像素上（MacBook DPR 2 → 626×1044
的 canvas 显示在 313×522 的框里）。SDK 内部把 480×800 的 UI 放大到这个分辨率，
倍数不是整数时用双线性（`present_sdl.c` 按实际比例选 nearest/linear）。真正让文字
按 2x 重新排版（而不是放大）见 TODO WEB-11。

## 机身按键

真机照片两侧叠了一组透明热区（`.hw`），位置在 `shell.html` 的 `HW_BUTTONS` 表里
（442×917 的照片坐标，`x/y/w/h`，改一个数字就能挪）。用
[`button-layout.html`](button-layout.html)（`/button-layout.html`）拖动对齐，
它会把整张表输出成可直接粘贴的代码：

| 按钮 | 位置 | 注入的 evdev 码 | 对应行为 |
|---|---|---|---|
| ⏻ 电源 | 右侧 | 116 | 短按熄屏 / 唤醒（播放不中断） |
| + / − | 右侧 | 115 / 114 | 音量 +-5 |
| ⏮ / ⏯ / ⏭ | 右侧 | 165 / 164 / 163 | 上一首 / 播放暂停 / 下一首 |
| HOLD | 左侧底部 | — | 暂未实现（置灰） |

它们和键盘走同一条路径：`web_key_push(code)` → `Module.__musicosEvents` → `read_cb`
→ `key_cb`，所以模拟器和真机行为一致。

## 首次加载

冷启动要拉 `index.wasm`（约 5.4 MB，引擎）和 `index.data`（约 12 MB，字体 + 3 首演示曲），
之前这段时间设备屏幕只有一块黑屏。现在屏幕内是一张小尺寸启动卡（`#boot`）：

- musicOS 字标 + 一条 148×3 px 细进度条 + 一行状态文字，不再是大黑屏；
- `shell.html` 在 Emscripten 脚本之前包一层 `fetch`，对 `.wasm` / `.data` 的
  `Response` 做 `clone()` 读流计数，按 `Content-Length` 给出真实字节百分比；
- 阶段文案：`正在加载引擎…` → `正在下载引擎与演示曲库… 42%` → `正在解压演示曲库…`
  → `正在启动播放器…`；
- 服务器没给 `Content-Length`（或对 payload 开了 gzip）时退化成脉冲条，不会卡在 0%；
- `onRuntimeInitialized` 后等两帧 + 约 0.35 s 再淡出并 `hidden`，避免盖住第一帧；
- 20 s 没起来提示「加载较慢，请检查网络…」；`onAbort` 时卡片显示失败原因，
  缺 COOP/COEP 仍由 `#isolation-warn` 覆盖。

启动卡只做反馈，不改变加载策略（体积/按需加载见 TODO WEB-12）。

## 虚拟设备面板

页面左下角是 sim 的设备面板，分「电源」和「外设」两组：电量、接入电源、关机；
USB 主机（插拔）、主机播放、手机推流。

面板默认**收起**成左下角一枚「模拟设备 ⌃」胶囊，点胶囊或右上角按钮展开；展开后
右上角 `⌄` 收起。选择记在 `localStorage["musicos.sim.panel"]`（`1` 收起、`0` 展开），
刷新和下次打开都沿用，清掉 localStorage 回到默认收起。这样首屏不会有一大块面板
压住设备（窄窗口尤其明显）。

- 「USB 主机 / 主机播放」对应主菜单「USB 声卡」页的 `READY` / `STREAMING`；
- 「手机推流」对应「蓝牙接收器」页：打开接收模式后虚拟手机会自己连上来并推流，
  取消勾选即断开；
- 电量会按 20 s/% 放电、8 s/% 充电；`<=3%` 触发低电量关机，10 s 无操作变暗、
  30 s 熄屏（背光值经 `Module.musicosSimBacklight` 映射成页面亮度）；
- 休眠（`auto_suspend`）跟随产品默认关闭（ADR-0034 / PWR-30），sim 不做假。</它通过
`-sEXPORTED_FUNCTIONS` 导出的 `sim_set_battery`、`sim_set_charger`、`sim_poweroff`
调用 C 侧；反向由 `sim/sim.c` 的 EM_JS 把电量变化推回面板。host 上没有面板，用
环境变量进入同一状态：

    SIM_BATTERY=12 SIM_CHARGER=1 ./musicos-player-host

电量模型：放电 1%/20 s、充电 1%/8 s，电压按 3.40–4.23 V 线性映射；这些常量在
`sim/sim.c` 顶部，改完 host 与 wasm 同时生效。

## SD 卡：选本地目录

面板的「选择 SD 卡目录…」用 `showDirectoryPicker()`（不支持时退回
`<input webkitdirectory>`），把目录树挂到 `/contents_ext/MUSIC`：

- 只建目录索引（名字/大小/mtime），**不复制文件**；
- `read()` 时才用 `file.slice()` + `blob:` URL + 同步 XHR 取一段（32 KB ≈ 1 ms）；
- 每次读按 256 KB 窗口预读缓存（解码器一次只要几 KB）；
- 挂载后调用 `web_sd_rescan()` **在主线程同步**重新索引——扫描线程看不到主线程挂的
  JS 文件系统；
- 目录句柄存在 IndexedDB，下次打开自动恢复（权限还在就直接挂，否则按钮变成
  「恢复上次的 SD 卡目录…」）；
- 路径统一规范化成 NFC，`lookup` 做大小写折叠，和设备 exFAT 的行为对齐。

同步 XHR 已废弃，但这是主线程上唯一能同步取字节的办法（`Atomics.wait` 在主线程
被禁、`WORKERFS` 要求 worker）。真要换，就得把模块整体搬进 worker。

## 分辨率（DPR）

只支持 1x / 2x：`devicePixelRatio >= 2` 时整屏按 2x 渲染（显示 960×1600、字体 2 倍、
几何由 `ui/ui_scale.h` 的宏层统一放大），再缩进照片里 313×522 的屏幕区域，所以文字
是超采样后的锐利版本。`MUSICOS_SCALE` 由页面写进 `Module.ENV`。

图标（`LV_SYMBOL_*`）用的是 LVGL 内置 Montserrat 字面，2x 时换更大的字号；超过 48px 的
几档由 `scripts/wasm-icons.sh` 预先生成（`player/ui/fonts/symbols_{56,64,80}.c`），
页面统一通过 `ui_icon(px)` 取字面。

## 部署要求

**发布 `player/dist/` 里的产物，不是 `wasm/shell.html`。** 后者是模板，`{{{ SCRIPT }}}`
要由 Emscripten 在链接时替换成 `<script src="index.js">`，直接上传只会得到白页。

整目录上传即可（所有路径都是相对的，可以放在任意子路径下）：

```text
index.html            ← 由 shell.html 生成
index.js
index.wasm
index.data            ← 字体 + 3 首演示曲
wasm-audio-worklet.js
frame-zx300.jpg
frame-fit.html        （可选，拟合工具）
button-layout.html    （可选，按键布局工具）
```

### 响应头

`-pthread` 构建需要 SharedArrayBuffer，页面必须是 cross-origin isolated：

```text
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

`.wasm` 必须是 `application/wasm`，否则浏览器会警告
`wasm streaming compile failed … Expected 'application/wasm'` 并退回 ArrayBuffer 实例化
（能跑，但 5 MB 的文件启动明显变慢）。Caddy 默认不认这个类型：

```caddy
header /path/*.wasm Content-Type application/wasm
# 或全局 mime 配置里加 { ".wasm", "application/wasm" }
```

如果站点还发了 `Content-Security-Policy: sandbox …`，必须带上 `allow-same-origin`，
否则页面是 opaque origin（`origin 'null'`）：Worker 起不来、`index.data` 取不到、
`SharedArrayBuffer` 也不存在。少 `allow-same-origin` 的 CSP 比不设还糟。

GitHub Pages 不能设响应头；用 Cloudflare Pages / Netlify / 自建 nginx / Caddy。
另外页面**不能被第三方跨域 iframe 嵌入**（COEP 会拦）。

### 症状对照

| 现象 | 原因 |
|---|---|
| 白页，源码里能看到 `{{{ SCRIPT }}}` | 上传的是模板 `wasm/shell.html` |
| 控制台 `index.js` / `index.wasm` 404 | 只传了 html，没传整目录 |
| 屏幕里提示"无法启动 / 需要跨域隔离" | 缺 COOP/COEP，或 CSP `sandbox` 少了 `allow-same-origin`；模块 2.5 s 内没初始化就会显示，初始化成功后自动隐藏 |
| `DataCloneError: … requires self.crossOriginIsolated` | 同上（SAB 不可用） |

## 结构

| 文件 | 作用 |
|---|---|
| `shell.html` | 页面外壳：纯白背景、真机照片、屏内启动进度卡、机身侧键热区、默认收起的虚拟设备面板（无开始遮罩，打开即开机） |
| `audio.js` | `--pre-js`：主线程侧的 AudioContext / AudioWorklet 装配，C 侧用 `MAIN_THREAD_EM_ASM` 调用 |
| `wasm-audio-worklet.js` | 音频线程消费者：从共享内存 ring 取 PCM；用 generation 避免与 `ring_clear()` 的读指针 store 互踩，并在 AudioContext 采样率回退时线性重采样 |
| `out_web.c` | `AudioOutputOps` 实现：写 ring、阻塞等空间、pause/seek 清空；close 保留 ring 到下一次 open，避免 Worklet 仍在 `process()` 时释放 |
| `indev_web.c` | LVGL 输入：DOM pointer + 键盘；滚轮/双指滚动合成为按住拖动 |
| `frame-fit.html` | 屏幕拟合工具（拖框到照片的屏幕上，复制 SX/SY/SW/SH） |
| `button-layout.html` | 机身按键布局工具：拖动热区对准侧键，复制 `HW_BUTTONS` 表 |
| `../sim/{sim,power_sim}.c` | 虚拟设备：电量模型与 PowerPlatform（host/wasm 共用） |
| `../sim/usbdac_sim.c` | USB DAC 状态机与合成示波器信号（host/wasm 共用） |
| `../sim/bt_sim.c` | 蓝牙发射状态机：上电/扫描/配对/连接/断开（host/wasm 共用） |
| `sdcard.js` | 把用户选的本地目录挂成 `/contents_ext/MUSIC`（只读 shadow FS，按需分片读取，不复制） |
| `sd_web.c` | 挂载后触发 `library_rescan()`，让新曲目进库 |
| `assets/frame-zx300.jpg` | 真机照片做外框，原图不动，UI 直接盖在屏幕上（`scripts/wasm-frame.sh` 取图，不入库） |
| `unistring_shim.c` + `include/` | 设备用 libunistring 做 casefold；wasm 用 ASCII 折叠顶替 |
| `demo-media/`、`assets/` | 演示曲库与字体子集，都被 `.gitignore` 排除 |
| `../../Makefile` 的 `wasm` 目标 | 编译（`build-wasm/`）与链接（`dist/`） |

![wasm demo](screenshot.png)

## 已知限制（P0）

- 演示曲目有版权，只用于本地/内测；对外分发前必须替换（WEB-13）。
- 曲库是预置的 `/contents/Music`，不能选本地目录（WEB-08/WEB-09）。
- USB DAC / 蓝牙 / 电池等仍显示“不可用”，因为 sim 后端还没写（WEB-02…WEB-07）。
- 480×800 位图被浏览器放大到设备像素，手机上偏软；DPR 2x 需要 `ui_scale`（WEB-11）。
- 字体是 UI 字符集子集，中文歌名可能显示豆腐块；用户曲库接入时需要换成全量或按需加载。
- 只在 Chromium（含无头 + 软件 WebGL）验证过；Safari/Firefox 未验证。
