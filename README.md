# OptiScaler Genshin Port — FSR4 / FSR-FG / XeFG / DLSS

[中文](#中文) · [English](#english)

发布版本 Release: **`v1.3`** (2026-12-22) · 主 DLL 构建 Build: `20261222_1116` · 签名 Signature: `CN=zenless00` (Authenticode → Valid)
主 DLL: `OptiScaler.dll`（安装为 `dbghelp.dll`）(30,433,248 bytes, MD5 `B088F0F04DAC050CADC7526D4AEE5262`, SHA256 `7F666A5EDFA96763F4847DB2F365A91015142ABA9A998F5479EBA58DF58CB3DD`)
发布包: `releases/OptiScaler_GenshinFG_v1.3.rar` (88,696,578 bytes, MD5 `24c4ec4159e47f4279b7608037705612`, SHA256 `26c6635c252c1afefeb5720dcf630448768dbb12f4a030d1265a0dc8599e4bd0`)
源码包: `releases/OptiScaler-GenshinPort-HWFlipMeter-src-v1.3.zip` (20,119,400 bytes, MD5 `80589290ebcf3a05a480fbb791f118fd`, SHA256 `7b1b69966d8c668a23d936f857e02d58e53ec70b48c7eba2888f7e3db8896bd9`)
变更说明: `OptiScaler-GenshinPort-HWFlipMeter-src/docs/CHANGE_v1.3.md`（历史版本见同目录 `docs/`）

---

<a name="中文"></a>
## 中文

### 这是什么

这是一个基于 [OptiScaler](https://github.com/optiscaler/OptiScaler) 的《原神》(Genshin Impact) 专用修改版，
在 D3D11on12 路径下提供：

- **AMD / Intel 显卡**：FSR4 超分（`Dx11Upscaler = ffx_12`）+ FSR-FG 帧生成（`FGOutput = FSRFG`）；
- **NVIDIA 显卡（RTX）**：DLSS 超分（`Dx11Upscaler = dlss`，附带 `nvngx_dlss.dll` 310.9.16）+
  FSR-FG 帧生成（方案参考 [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS)）；
- 原神 FSR2 桥接（多视角独立 feature 槽位 / UI 切换顺序复用）、HW Flip Meter 喂帧、AMD Anti-Lag 2 直连、
  FPS 解锁、真实 Jitter 读取、动态分辨率处理；可选 XeFG 3X + MFG Unlocker 多帧生成（XeMFG）。

> 仅用于学习与个人使用。本包不包含任何游戏文件，也不分发任何官方签名证书。使用前请自行确认游戏条款与本机环境。

### 安装

1. 把压缩包内**全部文件**解压到原神游戏目录（与 `YuanShen.exe` 同级）。
2. Windows 用户双击运行 `setup_windows - 原神懒人版.bat`，按提示选择显卡类型：
   - `1` = AMD / Intel（A/I 卡）：应用 `presets/OptiScaler_AI.ini`（FSR4，`Dx11Upscaler = ffx_12`）
   - `2` = NVIDIA（N 卡，需 RTX）：应用 `presets/OptiScaler_NVIDIA.ini`（DLSS，`Dx11Upscaler = dlss`）
   - 直接回车默认 `1`；也支持命令行 `...bat ai` / `...bat nvidia`。
   - 脚本会先把已有的 `OptiScaler.ini`、`dbghelp.dll` 备份为 `.bak-<时间戳>`，应用对应预设，
     再把 `OptiScaler.dll` 改名为 `dbghelp.dll` 完成注入代理安装。
   - 需要通用安装脚本可用 `setup_windows.bat`；Linux/Wine 用 `setup_linux.sh`。
3. 启动游戏。游戏内按 `Insert` 打开 OptiScaler 菜单。

> 目录里那个 0 字节的 `!! EXTRACT ALL FILES TO GAME FOLDER !!` 是提示文件，不是程序，可以删掉。
> 切换显卡预设：重新运行安装 bat 选择另一项，或用 `presets/` 中对应 ini 覆盖 `OptiScaler.ini` 后重启。
> 完整部署包为控制在 GitHub 100 MiB 单文件限制以内未包含 3 个 Vulkan 运行库（`amd_fidelityfx_*_vk.dll`）；
> 两个 `.asi` 插件已包含在主包 `OptiScaler/plugins/` 中。

### 推荐配置（随包预设）

两套预设除 `Dx11Upscaler` 外完全一致：

- `[Upscalers] Dx11Upscaler = ffx_12`（A/I，FSR4）或 `dlss`（N 卡，DLSS）
- `[FrameGen] FGOutput = FSRFG`、`FGInput = Upscaler`、`Enabled = true`、`FramerateLimit = 240`
- `[FSRFG] DisableFlipMetering = true`、`[NvApi] DisableFlipMetering = auto`
- `[OptiFG] ResourceFlip = true`（Flip (Unity)）：翻正喂给 FG 的深度/运动矢量；原神被改后引擎检测不到 Unity，需手动开启
- `[InitFlags] DisableReactiveMask = false`、`DynamicResolution = true`、`DlssReactiveMaskBias = 0`
- `[FSR] AccAddPerFrame = auto`(0.333)、`MinDisOccAcc = auto`(0.0)、`UseReactiveMaskForTransparency = auto`
- `GenshinFsr2Bridge = true`、`GenshinTransparentJitter = true`、`GenshinUseCbJitter = true`、
  `GenshinKeepFeatureOnResize = true`、`GenshinFgPauseDelayMs = 0`、`GenshinFlipMeterMode = 2`、
  `GenshinFlipMeterFeed/TrustDriver/PresentPace = true`、`GenshinFpsUnlock = true`（目标 120）
- `[Plugins] LoadAsiPlugins = true`：加载已签名的 `GenshinTweaks.asi` 与 `MFGUnlocker.asi`
- `[Plugin.GenshinTweaks] TouchScreen = false`、`DisableUnderwaterMask = true`、`EnableAntiCensor = true`、`DisableCharFade = true`
- `[XeFG] InterpolationCount = 2`（备用：把 `FGOutput` 改为 `XeFG` 即用 v1.2 的 3X / XeMFG 多帧生成）

### 主要改动

**v1.3（2026-12-22）**

- **合并上游 OptiScaler nightly 20261221**（`08d1e649`，自 11-27 基线共 101 个提交、355 个文件）：
  保留全部原神定制并解决 `State.h` / `OptiScaler.vcxproj` / `Amdxc64_Hooks.cpp` / `FfxApi_Dx12_FG.cpp` /
  `wrapped_swapchain.h/.cpp` 冲突；适配 `LowLatencyMode::LatencyFlex` 拆分为 `LatencyFlex1/2`。
- **修复打开/关闭背包、角色界面、退出地图后卡几帧**：`IFGFeature_Dx12::NewFrame()` 恢复时不再被
  `UpdateTarget()` 压住 10 个帧计数；`FGOutput=FSRFG` 在恢复帧直接 `_targetFrame = 0`，立即恢复插帧。
- **完整部署包**：根目录 `OptiScaler.dll` + 完整 DX11/12 运行库 + 插件 + `Licenses/` + `docs/` +
  `SHA256SUMS.txt`；安装 bat 支持选择 A/I 卡或 N 卡并应用不同 ini 预设；新增 `nvngx_dlss.dll` 与
  `GenshinTweaks.asi`（均原签名 / `CN=zenless00` 签名）。

**v1.2 及沿用（2026-12-18 ~ 12-20）**

- 多视角/分屏蓝色涂抹修复：按 color SRV 为每个并发 view 分配独立 NGX feature（4 槽）并各自维护历史；
  UI/地图/场景切换复用最近槽位（保留 handle、`Reset=1`），避免 `ReleaseFeature` 约 500 ms 同步卡顿。
- HW Flip Meter 喂帧：在真实输出交换链上创建 meter，为每个 flip 构造 `presentId` / `targetQpc` /
  `framesLeft` pacing 信息；修复场景切换约 195 ms 超时卡顿。
- 高精度等待：`WaitUntilQpc()` 用 `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 替代 `Sleep()`。
- AMD Anti-Lag 2 驱动直连、FPS 解锁（IL2CPP `.data` 写入，不改代码段）、真实 Jitter 读取。
- MFG Unlocker v1.7.3 插件（`CN=zenless00` 签名）：原神无 DLSSG/streamline，仅走 XeFG 输出（XeMFG），
  最高 6X；`ResourceFlip`（Flip (Unity)）改善插帧拖影。

### 已知限制

1. Radeon 延迟监视器左上角 FPS 约为实际 2 倍（驱动按 flip 计数），请看延迟两行。
2. 开 FG 时延迟两行为灰色：`UpdateAntiLagState` 在 present 之后，拿不到完整区间。
3. 传送/切换区域后偶发 190–245 ms 单帧停顿，时间花在驱动等待不会按时到达的 flip，代码层无法中断。
4. 地图拖拽 10–17 fps 是游戏重绘地图的 GPU 时间，不在本层。
5. 运行中用菜单把上采样器热切到 XeSS 可能崩溃；更换上采样器请改 ini 后重启。
6. N 卡 DLSS 预设未在本机（AMD 显卡）实测，仅按 StillMi 参考仓库配置；若异常可切回 A/I 预设。
7. `OptiScaler-GenshinPort-HWFlipMeter-src` 目录为 v1.3 源码树；`releases/` 保留历史发布包。

### 致谢 / Credits

- [optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler) — 上游主项目
- [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS) — DLSS 超分方案与 `nvngx_dlss.dll` 310.9.16 来源
- [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) — MFG Unlocker v1.7.3 插件
- GenshinTweaks 插件作者 — 原神 7.3 反和谐 / 角色虚化 / 水下遮罩 / 触屏 UI 开关插件
- [GPUOpen-LibrariesAndSDKs/FidelityFX-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)、
  [GPUOpen-Effects/FidelityFX-FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2)、
  [GPUOpen-LibrariesAndSDKs/AntiLag2-SDK](https://github.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK)、
  [intel/xess](https://github.com/intel/xess)、[Nukem9/dlssg-to-fsr3](https://github.com/Nukem9/dlssg-to-fsr3)、
  [NVIDIA DLSS](https://developer.nvidia.com/rtx/dlss) 等开源项目与依赖库

---

<a name="english"></a>
## English

### What is this

A Genshin Impact–specific modification of [OptiScaler](https://github.com/optiscaler/OptiScaler) for the game's
D3D11on12 path:

- **AMD / Intel**: FSR4 upscaling (`Dx11Upscaler = ffx_12`) + FSR-FG frame generation (`FGOutput = FSRFG`).
- **NVIDIA RTX**: DLSS upscaling (`Dx11Upscaler = dlss`, bundled `nvngx_dlss.dll` 310.9.16) + FSR-FG
  (approach based on [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS)).
- Genshin FSR2 bridge with per-view NGX feature slots and sequential slot reuse, HW Flip Meter feeding,
  AMD Anti-Lag 2 direct drive, FPS unlock, real jitter readback and dynamic-resolution handling;
  optional XeFG 3X + MFG Unlocker (XeMFG) multi-frame generation.

> For learning and personal use only. This package contains no game files and no official signing certificates.

### Installation

1. Extract **all files** from the archive into the Genshin game folder (next to `YuanShen.exe`).
2. On Windows, run `setup_windows - 原神懒人版.bat` and choose your GPU:
   - `1` = AMD / Intel (A/I): `presets/OptiScaler_AI.ini` — FSR4, `Dx11Upscaler = ffx_12`
   - `2` = NVIDIA (RTX): `presets/OptiScaler_NVIDIA.ini` — DLSS, `Dx11Upscaler = dlss`
   - Enter defaults to `1`; CLI args `ai` / `nvidia` are also accepted.
   - The script backs up existing `OptiScaler.ini` / `dbghelp.dll` to `.bak-<timestamp>`, applies the selected
     preset and renames `OptiScaler.dll` to `dbghelp.dll`.
   - Generic installer: `setup_windows.bat`; Linux/Wine: `setup_linux.sh`.
3. Launch the game and press `Insert` to open the OptiScaler menu.

> The 0-byte `!! EXTRACT ALL FILES TO GAME FOLDER !!` file is only a reminder.
> To switch GPU presets later, re-run the installer bat or copy the other ini from `presets/` over `OptiScaler.ini`
> and restart the game.
> To stay under GitHub's 100 MiB per-file limit, the full package omits the three Vulkan runtime DLLs
> (`amd_fidelityfx_*_vk.dll`); both `.asi` plugins are included under `OptiScaler/plugins/`.

### Recommended settings (bundled presets)

Both presets are identical except `Dx11Upscaler`: `ffx_12` (FSR4, A/I) or `dlss` (NVIDIA, RTX).

- `FGOutput = FSRFG`, `FGInput = Upscaler`, `Enabled = true`, `FramerateLimit = 240`
- `[FSRFG] DisableFlipMetering = true`, `[NvApi] DisableFlipMetering = auto`
- `[OptiFG] ResourceFlip = true` (Flip (Unity)): flips depth/velocity fed to FG; manual because the modded game
  is not detected as Unity.
- `DisableReactiveMask = false`, `DynamicResolution = true`, `DlssReactiveMaskBias = 0`
- `[FSR] AccAddPerFrame = auto` (0.333), `MinDisOccAcc = auto` (0.0), `UseReactiveMaskForTransparency = auto`
- `GenshinFsr2Bridge = true`, `GenshinTransparentJitter = true`, `GenshinUseCbJitter = true`,
  `GenshinKeepFeatureOnResize = true`, `GenshinFgPauseDelayMs = 0`, `GenshinFlipMeterMode = 2`,
  `GenshinFlipMeterFeed/TrustDriver/PresentPace = true`, `GenshinFpsUnlock = true` (target 120)
- `LoadAsiPlugins = true`: loads signed `GenshinTweaks.asi` and `MFGUnlocker.asi`
- `[Plugin.GenshinTweaks] TouchScreen = false`, `DisableUnderwaterMask = true`, `EnableAntiCensor = true`,
  `DisableCharFade = true`
- `[XeFG] InterpolationCount = 2` (optional: set `FGOutput = XeFG` for v1.2's 3X / XeMFG multi-frame generation)

### Key changes

**v1.3 (2026-12-22)**

- Merged upstream OptiScaler nightly 20261221 (`08d1e649`, 101 commits / 355 files since the 11-27 baseline),
  keeping all Genshin customizations and resolving conflicts in `State.h`, `OptiScaler.vcxproj`,
  `Amdxc64_Hooks.cpp`, `FfxApi_Dx12_FG.cpp` and `wrapped_swapchain.h/.cpp`; adapted the upstream
  `LowLatencyMode::LatencyFlex` split into `LatencyFlex1/2`.
- Fixed the few stuttering frames after opening/closing the backpack, character screen or leaving the map:
  `IFGFeature_Dx12::NewFrame()` no longer lets `UpdateTarget()` hold FSRFG generation back for 10 frame counts
  after a resume; for `FGOutput=FSRFG` it sets `_targetFrame = 0` and resumes generation immediately.
- New full package layout: root `OptiScaler.dll` (installed as `dbghelp.dll`), full DX11/12 runtime,
  signed plugins, `Licenses/`, `docs/`, `SHA256SUMS.txt`; installer asks A/I vs NVIDIA and applies the matching
  ini preset; bundles `nvngx_dlss.dll` (NVIDIA-signed) and `GenshinTweaks.asi`.

**v1.2 and earlier**

- Multi-view/split-screen blue ghosting fix: one independent NGX feature per concurrent view (keyed by color SRV,
  4 slots); sequential UI/scene switches reuse the latest slot (handle kept, `Reset=1`), removing the ~500 ms
  `ReleaseFeature` hitch when opening/closing UI or the map.
- HW Flip Meter feeding: creates a meter on the real output swapchain and builds `presentId` / `targetQpc` /
  `framesLeft` pacing info per flip, fixing the ~195 ms timeout stall on scene changes.
- High-resolution wait (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`), AMD Anti-Lag 2 direct drive, FPS unlock via
  IL2CPP `.data` write (no code patch), true jitter readback from constant buffer.
- MFG Unlocker v1.7.3 plugin (signed `CN=zenless00`): Genshin has no DLSSG/streamline, so only the XeFG output
  path (XeMFG, up to 6X) applies; `ResourceFlip` (Flip (Unity)) improves motion ghosting.

### Known limitations

1. Radeon latency monitor's top-left FPS shows roughly 2× the real value (driver counts flips).
2. With FG on, the two latency rows are grey (`UpdateAntiLagState` runs after present).
3. An occasional 190–245 ms single-frame stall after teleporting/area changes is the driver waiting for a flip;
   it cannot be interrupted at the code level.
4. 10–17 fps while dragging the map is the game redrawing the map on the GPU.
5. Hot-switching the upscaler to XeSS from the menu may crash; edit the ini and restart instead.
6. The NVIDIA DLSS preset has not been tested on the author's AMD machine; it follows the StillMi reference repo.
   Fall back to the A/I preset (FSR4) if any issue occurs.

### Credits

- [optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler) — upstream main project
- [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS) — DLSS preset approach and
  the bundled `nvngx_dlss.dll` 310.9.16
- [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) — MFG Unlocker v1.7.3 plugin
- GenshinTweaks plugin author — Genshin 7.3 anti-censor / character fade / underwater mask / touch UI toggles
- FidelityFX SDK, FidelityFX-FSR2, AntiLag2-SDK, Intel XeSS, Nukem9 dlssg-to-fsr3, NVIDIA DLSS and all other
  open-source dependencies.
