# OptiScaler Genshin Port — FSR4 / FSR-FG / XeFG

[中文](#中文) · [English](#english)

发布版本 Release: **`v1.2`** (2026-12-20) · 主 DLL 构建 Build: `20261218_1624` · 签名 Signature: `CN=zenless00` (Authenticode → Valid)
主 DLL: `dbghelp.dll` (28,589,024 bytes, MD5 `0D921F34167F22E30EE05A116196A682`)
发布包: `releases/OptiScaler_GenshinFG_v1.2.zip` (81,792,616 bytes, SHA256 `3c871afbbf9470df94c20af53ff74700cd7156d45b5216122ced03c305000611`)
变更说明: `docs/CHANGE_v1.2.md`（历史版本见 `docs/`）

---

<a name="中文"></a>
## 中文

### 这是什么

这是一个基于 [OptiScaler](https://github.com/optiscaler/OptiScaler) 的《原神》(Genshin Impact) 专用修改版，
让游戏在 D3D11on12 路径下可以使用 **FSR4 超分**、**FSR 机器学习帧生成 (FSR-FG)**、**XeSS 帧生成 (XeFG)**，
并让 **AMD Anti-Lag 2** 与驱动的 **HW Flip Meter (Driver Frame Pacing)** 协同工作。同时包含原神 FPS 解锁
（突破原始 60 帧上限）。

> 仅用于学习与个人使用。本包不包含任何游戏文件，也不分发任何官方签名证书。使用前请自行确认游戏条款与本机环境。

### 安装

1. 把压缩包内**全部文件**解压到原神游戏目录（与 `YuanShen.exe` 同级）。
2. Windows 用户双击运行 `setup_windows - 原神懒人版.bat`：它会先把已有的 `dbghelp.dll` 备份为
   `dbghelp.dll.bak-<时间戳>`，再把 `OptiScaler.dll` 改名为 `dbghelp.dll` 完成注入代理安装。
   - 需要通用安装脚本可用 `setup_windows.bat`；Linux/Wine 用 `setup_linux.sh`。
3. 启动游戏。游戏内按 `Insert` 打开 OptiScaler 菜单进行设置。

> 目录里那个 0 字节的 `!! EXTRACT ALL FILES TO GAME FOLDER !!` 是提示文件，不是程序，可以删掉。

### 推荐配置（随包 `OptiScaler.ini`）

- 超分：FSR4（`Dx11Upscaler = ffx_12`）；帧生成：**XeFG**（`FGOutput = XeFG`，默认 3X = 1 游戏帧 + 2 生成帧，
  范围 2X~6X，菜单 XeFG Settings 可调）；`GenshinFlipMeterMode = 2` (Adaptive)
- **MFG Unlocker v1.7.3 插件**：`OptiScaler/plugins/MFGUnlocker.asi`（`CN=zenless00` 已签名），
  `[Plugins] LoadAsiPlugins = true`。原神无 DLSSG/streamline，插件仅走 OptiScaler 的 XeFG 输出（XeMFG）；
  随包附带 `libxess_fg.dll` 与 `libxell.dll`。
- `[OptiFG] ResourceFlip = true`（Flip (Unity)）：把喂给 FG 的深度/运动矢量上下翻正，改善运动拖影；
  原神被改动后引擎检测识别不到 Unity，需手动开启。
- `DisableFlipMetering = auto`（允许驱动按 FSR/XeFG 请求接管 HW Flip Metering；想回到驱动不 hold 可改 `true` 重启）。
- `GenshinFgDiag = false`、`GenshinOsdDiag = false`：关闭诊断日志，避免周期性顿挫
- `GenshinFsr2Bridge = true`、`GenshinTransparentJitter = true`、`GenshinUseCbJitter = true`、`GenshinKeepFeatureOnResize = true`
- `DisableReactiveMask = false`（FSR4 使用游戏 R8 透明度/合成遮罩，`DlssReactiveMaskBias = 0` 直通）；
  `[FSR] AccAddPerFrame = auto`(0.333)、`MinDisOccAcc = auto`(0.0)
- `FramerateLimit = 240`（输出上限；6X 时游戏逻辑帧约 40，嫌闷就降倍率）

### 主要改动

- **v1.2：XeFG 帧生成 + MFG Unlocker 插件**：`FGOutput = XeFG` + `LoadAsiPlugins = true` +
  签名后的 `MFGUnlocker.asi` v1.7.3，多帧生成走 XeMFG（默认 3X，最高 6X，支持 Dynamic MFG）。
- **v1.2：Flip (Unity) / ResourceFlip**：翻正喂给 FG 的 Depth 与 Velocity（V 取反），修复 Unity 朝向
  不一致导致的运动重投影错位与鬼影；同时 `DisableFlipMetering = auto` 让驱动接管 flip metering。
- **原神 FSR2 桥接多视角修复**：按 color SRV 为每个并发 view 分配独立 NGX feature（4 槽）并各自维护历史，
  修复任务分屏/多视角场景两个 view 历史交错导致的大面积蓝色波纹；UI/场景切换复用最近槽位（保留 handle、
  `Reset=1` 清历史），避免 `ReleaseFeature` 约 500 ms 同步卡顿，打开/关闭角色界面、地图不再顿一下。
- **HW Flip Meter 喂帧**：在真实输出交换链上创建 meter，为每个 flip 构造 `presentId` / `targetQpc` /
  `framesLeft` 等 pacing 信息，让驱动正确 hold 生成帧与游戏帧；修复场景切换时的约 195 ms 超时卡顿。
- **高精度等待**：`WaitUntilQpc()` 用 `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 替代 `Sleep()`，把 pre-wait
  误差从 1~15.6 ms 压到 0.1~0.3 ms，消除掉帧与延迟尖峰。
- **AMD Anti-Lag 2 驱动直连**：原神不调用 Reflex/Anti-Lag，本版由 OptiScaler 直接驱动 DX12 Anti-Lag 2 扩展，
  并在 FG 运行时绑定正确的帧类型标记。
- **FPS 解锁**：扫描 IL2CPP 段特征 `B9 3C 00 00 00 E8` 定位 `pFramerate`，在 `.data` 段写入目标帧率
  （不 patch 代码段，反作弊友好）。
- **Jitter / 抖动修复**：每帧从游戏 constant buffer offset 448 读取真实 jitter，替代推断值，根治全屏抖动；
  配合动态分辨率避免切渲染精度时的 `ReleaseFeature` 阻塞卡顿。

### 已知限制

1. Radeon 延迟监视器左上角 FPS 约为实际 2 倍（驱动按 flip 计数），请看延迟两行而不是 FPS 行。
2. 开 FG 时延迟两行为灰色：`UpdateAntiLagState` 在 present 之后，拿不到完整区间。
3. 传送/切换区域后偶发 190~245 ms 单帧停顿，时间花在驱动等待不会按时到达的 flip，代码层无法中断。
4. 地图拖拽 10~17 fps 是游戏重绘地图的 GPU 时间，不在本层。

### 致谢 / Credits

本项目站在以下开源工作的肩膀上，特此感谢（按用途分类）：

**核心框架与超分 / Core framework & upscaling**
- [optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler) — 上游主项目，一切的基础
- [reimner/OptiScaler](https://github.com/reimner/OptiScaler) — 研究与参考分支
- [optiscaler/OptiPatcher](https://github.com/optiscaler/OptiPatcher) — 无 spoofing 启用 DLSS/DLSSG 输入
- [GPUOpen-LibrariesAndSDKs/FidelityFX-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) — FSR / FSR4 / FSR-FG
- [GPUOpen-Effects/FidelityFX-FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2) — FSR2 原始实现
- [GPUOpen-LibrariesAndSDKs/AntiLag2-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK) — Anti-Lag 2 驱动扩展
- [intel/xess](https://github.com/intel/xess) — XeSS 与 XeSS-FG
- [Nukem9/dlssg-to-fsr3](https://github.com/Nukem9/dlssg-to-fsr3) — `dlssg_to_fsr3_amd_is_better.dll`
- [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) — MFG Unlocker v1.7.3 plugin (XeMFG)

**低延迟与代理 / Low latency & proxy**
- [optiscaler/fakenvapi](https://github.com/optiscaler/fakenvapi) ·
  [FakeMichau/fakenvapi](https://github.com/FakeMichau/fakenvapi) ·
  [xXHappypigXx/fakenvapi](https://github.com/xXHappypigXx/fakenvapi) ·
  [fakenvapi/fakenvapi](https://github.com/fakenvapi/fakenvapi) — Reflex / Anti-Lag / LatencyFlex 注入
- [ishitatsuyuki/LatencyFleX](https://github.com/ishitatsuyuki/LatencyFleX) — LatencyFlex
- [cdozdil/d3d12-proxy](https://github.com/cdozdil/d3d12-proxy) ·
  [cdozdil/vulkan-spoofer](https://github.com/cdozdil/vulkan-spoofer) ·
  [cdozdil/CyberXeSS](https://github.com/cdozdil/CyberXeSS) — 代理与 spoofing 研究

**原神注入与 FPS 解锁研究 / Genshin injection & FPS unlock research**
- [AizawaHikaru233/genshin-fps-unlock](https://github.com/AizawaHikaru233/genshin-fps-unlock) —
  FPS 解锁核心（`unlockfps_nc` / IL2CPP `pFramerate` 定位思路）
- [AizawaHikaru233/genshin_fsr_brigde](https://github.com/AizawaHikaru233/genshin_fsr_brigde) —
  Bridge 注入与 jitter hook 研究，帮助理解原神 D3D11on12 路径
- [GPUOpen-Tools/frame_latency_meter](https://github.com/GPUOpen-Tools/frame_latency_meter) — PresentMon 测量参考

**依赖库 / Dependencies**
- [brofield/simpleini](https://github.com/brofield/simpleini) ·
  [gabime/spdlog](https://github.com/gabime/spdlog) ·
  [martinus/unordered_dense](https://github.com/martinus/unordered_dense) ·
  [Neargye/magic_enum](https://github.com/Neargye/magic_enum) ·
  [NVIDIA/nvapi](https://github.com/NVIDIA/nvapi) ·
  [jp7677/dxvk-nvapi](https://github.com/jp7677/dxvk-nvapi) ·
  [KhronosGroup/Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) ·
  [SveSop/nvapi_standalone](https://github.com/SveSop/nvapi_standalone)

---

<a name="english"></a>
## English

### What is this

A Genshin Impact–specific modification of [OptiScaler](https://github.com/optiscaler/OptiScaler) that enables
**FSR4 upscaling**, **FSR machine-learning frame generation (FSR-FG)** and **XeSS frame generation (XeFG)**
on the game's D3D11on12 path, and makes **AMD Anti-Lag 2** work together with the driver's
**HW Flip Meter (Driver Frame Pacing)**. It also unlocks the in-game FPS beyond the original 60 cap.

> For learning and personal use only. This package contains no game files and no official signing certificates.
> Check the game's terms and your own environment before use.

### Installation

1. Extract **all files** from the archive into the Genshin game folder (next to `YuanShen.exe`).
2. On Windows, run `setup_windows - 原神懒人版.bat`. It backs up any existing `dbghelp.dll` to
   `dbghelp.dll.bak-<timestamp>` and renames `OptiScaler.dll` to `dbghelp.dll` to install the proxy.
   - Use `setup_windows.bat` for the generic installer and `setup_linux.sh` for Linux/Wine.
3. Launch the game. Press `Insert` in-game to open the OptiScaler menu.

> The 0-byte `!! EXTRACT ALL FILES TO GAME FOLDER !!` file is just a reminder, not a program.

### Recommended settings (bundled `OptiScaler.ini`)

- Upscaler: FSR4 (`Dx11Upscaler = ffx_12`); Frame generation: **XeFG** (`FGOutput = XeFG`, 3X by default =
  1 game frame + 2 generated, 2X–6X via the XeFG Settings menu); `GenshinFlipMeterMode = 2` (Adaptive)
- **MFG Unlocker v1.7.3 plugin**: `OptiScaler/plugins/MFGUnlocker.asi` (signed with `CN=zenless00`),
  `[Plugins] LoadAsiPlugins = true`. Genshin has no DLSSG/streamline, so the plugin uses OptiScaler's XeFG
  output (XeMFG); `libxess_fg.dll` and `libxell.dll` are bundled.
- `[OptiFG] ResourceFlip = true` (Flip (Unity)): flips depth/velocity fed to FG to match Unity's orientation,
  improving motion reprojection; manual enable because OptiScaler no longer detects the modded game as Unity.
- `DisableFlipMetering = auto` (lets the driver apply HW flip metering as requested by FSR/XeFG; set `true`
  and restart to return to driver-not-holding behaviour).
- `GenshinFgDiag = false`, `GenshinOsdDiag = false`: diagnostics off to avoid periodic stutter
- `GenshinFsr2Bridge = true`, `GenshinTransparentJitter = true`, `GenshinUseCbJitter = true`, `GenshinKeepFeatureOnResize = true`
- `DisableReactiveMask = false` (FSR4 consumes the game's R8 transparency/composition mask, passed straight
  through with `DlssReactiveMaskBias = 0`); `[FSR] AccAddPerFrame = auto` (0.333), `MinDisOccAcc = auto` (0.0)
- `FramerateLimit = 240` (output cap; at 6X the game logic runs at ~40 fps — lower the multiplier if it feels sluggish)

### Key changes

- **v1.2: XeFG frame generation + MFG Unlocker plugin**: `FGOutput = XeFG`, `LoadAsiPlugins = true` and the
  signed `MFGUnlocker.asi` v1.7.3; multi-frame generation uses XeMFG (3X default, up to 6X, Dynamic MFG).
- **v1.2: Flip (Unity) / ResourceFlip**: flips Depth and Velocity fed to FG (negating V) to match Unity's
  orientation, fixing motion reprojection mismatch and ghosting; `DisableFlipMetering = auto` lets the driver
  manage flip metering.
- **Genshin FSR2 bridge multi-view fix**: one independent NGX feature per concurrently active view
  (keyed by color SRV, 4 slots) with its own temporal history, fixing the large blue ghosting in split-screen /
  multi-camera scenes; UI/scene switches reuse the most recent slot (handle kept, `Reset=1`), removing the
  ~500 ms `ReleaseFeature` hitch when opening/closing the character screen or map.
- **HW Flip Meter feeding**: creates a meter on the real output swapchain and builds `presentId` / `targetQpc` /
  `framesLeft` pacing info per flip, fixing the ~195 ms driver timeout stall on scene changes.
- **High-resolution wait**: `WaitUntilQpc()` uses `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` instead of `Sleep()`,
  cutting pre-wait error from 1–15.6 ms to 0.1–0.3 ms.
- **AMD Anti-Lag 2 direct drive**: Genshin does not call Reflex/Anti-Lag, so OptiScaler drives the DX12
  Anti-Lag 2 extension directly and binds the correct frame-type tags during FG.
- **FPS unlock**: scans the IL2CPP pattern `B9 3C 00 00 00 E8` to locate `pFramerate` and writes the target
  into `.data` (no code-section patch, anti-cheat friendly).
- **Jitter fix**: reads the true jitter from the game's constant buffer offset 448 every frame, eliminating
  full-screen jitter; dynamic resolution avoids the `ReleaseFeature` stall when changing render scale.

### Known limitations

1. Radeon latency monitor's top-left FPS shows roughly 2× the real value (driver counts flips) — read the latency rows instead.
2. With FG on, the two latency rows are grey: `UpdateAntiLagState` runs after present, so it lacks a full interval.
3. An occasional 190–245 ms single-frame stall after teleporting/area changes is the driver waiting for a flip
   that never arrives on time; it cannot be interrupted at the code level.
4. 10–17 fps while dragging the map is the game redrawing the map on the GPU, outside this layer.

### Credits

This project stands on the shoulders of the following open-source work. Thanks to all of them:

**Core framework & upscaling**
- [optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler) — upstream main project, the foundation of everything
- [reimner/OptiScaler](https://github.com/reimner/OptiScaler) — research/reference branch
- [optiscaler/OptiPatcher](https://github.com/optiscaler/OptiPatcher) — enable DLSS/DLSSG inputs without spoofing
- [GPUOpen-LibrariesAndSDKs/FidelityFX-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) — FSR / FSR4 / FSR-FG
- [GPUOpen-Effects/FidelityFX-FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2) — original FSR2
- [GPUOpen-LibrariesAndSDKs/AntiLag2-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK) — Anti-Lag 2 driver extension
- [intel/xess](https://github.com/intel/xess) — XeSS and XeSS-FG
- [Nukem9/dlssg-to-fsr3](https://github.com/Nukem9/dlssg-to-fsr3) — `dlssg_to_fsr3_amd_is_better.dll`
- [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) — MFG Unlocker v1.7.3 plugin (XeMFG)

**Low latency & proxy**
- [optiscaler/fakenvapi](https://github.com/optiscaler/fakenvapi) ·
  [FakeMichau/fakenvapi](https://github.com/FakeMichau/fakenvapi) ·
  [xXHappypigXx/fakenvapi](https://github.com/xXHappypigXx/fakenvapi) ·
  [fakenvapi/fakenvapi](https://github.com/fakenvapi/fakenvapi) — Reflex / Anti-Lag / LatencyFlex injection
- [ishitatsuyuki/LatencyFleX](https://github.com/ishitatsuyuki/LatencyFleX) — LatencyFlex
- [cdozdil/d3d12-proxy](https://github.com/cdozdil/d3d12-proxy) ·
  [cdozdil/vulkan-spoofer](https://github.com/cdozdil/vulkan-spoofer) ·
  [cdozdil/CyberXeSS](https://github.com/cdozdil/CyberXeSS) — proxy & spoofing research

**Genshin injection & FPS unlock research**
- [AizawaHikaru233/genshin-fps-unlock](https://github.com/AizawaHikaru233/genshin-fps-unlock) —
  FPS unlock core (`unlockfps_nc` / IL2CPP `pFramerate` location approach)
- [AizawaHikaru233/genshin_fsr_brigde](https://github.com/AizawaHikaru233/genshin_fsr_brigde) —
  Bridge injection & jitter hook research, for understanding Genshin's D3D11on12 path
- [GPUOpen-Tools/frame_latency_meter](https://github.com/GPUOpen-Tools/frame_latency_meter) — PresentMon measurement reference

**Dependencies**
- [brofield/simpleini](https://github.com/brofield/simpleini) ·
  [gabime/spdlog](https://github.com/gabime/spdlog) ·
  [martinus/unordered_dense](https://github.com/martinus/unordered_dense) ·
  [Neargye/magic_enum](https://github.com/Neargye/magic_enum) ·
  [NVIDIA/nvapi](https://github.com/NVIDIA/nvapi) ·
  [jp7677/dxvk-nvapi](https://github.com/jp7677/dxvk-nvapi) ·
  [KhronosGroup/Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) ·
  [SveSop/nvapi_standalone](https://github.com/SveSop/nvapi_standalone)
