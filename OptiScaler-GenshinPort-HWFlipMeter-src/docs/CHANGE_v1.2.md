# v1.2 — 2026-12-20（XeFG 帧生成 + MFG Unlocker 插件 + Flip (Unity)）

发布包：`dist/OptiScaler_GenshinFG_v1.2.zip`（81,792,616 字节，SHA256 `3c871afbbf9470df94c20af53ff74700cd7156d45b5216122ced03c305000611`）

本版没有重新编译：主 DLL 仍是 20261218_1624 的干净构建（v10.0.0-dev `c8cc508`，版本串
`20261218_162345`，28,589,024 B，MD5 `0d921f34167f22e30ee05a116196a682`，`CN=zenless00` 签名 Valid）；
变化来自 12-19~12-20 实测通过的配置与新增的帧生成插件/运行时。源码相对提交 `e8602b7` 无改动。

## 包内文件

| 文件 | 大小 (B) | MD5 | 说明 |
|---|---:|---|---|
| `dbghelp.dll` | 28,589,024 | `0d921f34167f22e30ee05a116196a682` | 20261218_1624 构建 |
| `OptiScaler.ini` | 71,293 | `4fe1f50679b130a4becbaf598055218e` | 2026-12-20 13:50 实测配置 |
| `OptiScaler\amd_fidelityfx_framegeneration_dx12.dll` | 29,679,376 | `3f3592db077231c91ae505e4e93efcb3` | FSR 运行时 |
| `OptiScaler\amd_fidelityfx_loader_dx12.dll` | 39,184 | `08561837c75e2f9374e48b2320f473b2` | |
| `OptiScaler\amd_fidelityfx_upscaler_dx12.dll` | 57,664,272 | `c9b73b38f9f2744c7096de53429db6eb` | |
| `OptiScaler\D3D12_OptiScaler\D3D12Core.dll` | 3,351,064 | `487f2b0ba0b5c31c33f9b1a6a0d796ef` | Agility SDK |
| `OptiScaler\libxess_fg.dll` | 22,957,432 | `e5da7e91e3af8a8340b3fef922912e6e` | XeFG 运行时（新增） |
| `OptiScaler\libxell.dll` | 415,368 | `831a165eb6832a5c1ec46eee2a33de30` | XeLL（XeFG 依赖，新增） |
| `OptiScaler\plugins\MFGUnlocker.asi` | 15,882,208 | `5c0f1e3afc97500863e10199c4035dd8` | MFG Unlocker v1.7.3（签名，新增） |
| `README.txt` | 6,325 | — | 包内说明 |

`MFGUnlocker.asi`：来源 `dashdogy/MFG-Unlocker` v1.7.3（文件版本 1.7.3.5），原始未签名 DLL
MD5 `4d093cf77f1eea4f518c4ee63088274e`；用 `CN=zenless00`、SHA256、无时间戳签名后
SHA256 `137f1024618b25809abf9b881850c95c442fdebb495d6c1db4460e56782aec11`，
`Get-AuthenticodeSignature` = Valid。未签名原件留在游戏目录 `MFGUnlocker.asi.bak-unsigned`，不进包。

## 相对 20261218_1624 的改动

### 1. 帧生成输出改为 XeFG + MFG Unlocker（XeMFG）

- 安装插件：`OptiScaler\plugins\MFGUnlocker.asi`，`[Plugins] LoadAsiPlugins = auto -> true`。
  OptiScaler 10.0.0-dev 插件 API v3 接受插件（`OptiPluginInit` accepted）；日志：
  `LoadAsiPlugins Loaded: ...\MFGUnlocker.asi` → `Registered tab: MFG Unlocker` →
  `Registering provider MFGUnlocker (dlssg)`；插件日志确认 `XeMFG registered as the FG Nvngx provider`。
- `[FrameGen] FGOutput = FSRFG -> XeFG`。原神没有 DLSSG 与 `streamline` 目录，插件只能走
  OptiScaler 的 XeFG 输出实现多帧生成；插件里的 DLSS 预设/DLSS 5 标签不适用本游戏。
- 倍率：`[XeFG] InterpolationCount = 2`（1=2X / 2=3X / 3=4X）→ 3X；`DynamicMFG = auto`。
  日志：`XeFG context created`、`Max supported interpolations: 5`（最高 6X）、
  `Interpolation count changed -1 -> 2`、`Activate SetEnabled: true ... SUCCESS`。
  实测（13:37 启动至 13:53）持续出帧，`flip_queue_stats/flip_queue_timing` 正常。
- 运行时：`libxess_fg.dll`、`libxell.dll` 随包附带（从 `OptiScaler\` 加载，日志已确认）；
  `libxess.dll`（XeSS 超分）不在包内，本配置用 FSR4，不需要。

### 2. `[OptiFG] ResourceFlip = true`（Flip (Unity)）

- 菜单 `Flip (Unity)`：把喂给帧生成的 Depth 与 Velocity 逐行上下翻转，V 分量同时取反，
  修正 Unity 深度/运动矢量朝向与颜色缓冲不一致的问题。
- 原神为 Unity 2017.4.30.0，但被改过后 OptiScaler 引擎检测为 `Other`，自动启用逻辑不会触发；
  手动勾选后用户实测快速转镜头/移动时插帧更干净。颜色缓冲不受此开关影响。

### 3. `[FrameGen] DisableFlipMetering = true -> auto`

- 允许驱动按 FSR/XeFG 请求接管 HW Flip Metering（日志 `we asked 2 (as FSR asked), driver applied 2`）。
- 与上一项同轮测试，用户确认整体观感更好后保留；想回到“驱动不 hold”的观感可改回 `true` 重启。

### 4. 其余沿用 12-18 已确认配置

- `Dx11Upscaler = ffx_12`、`FrameGen.Enabled = true`、`FGInput = Upscaler`、`FramerateLimit = 240`。
- `[InitFlags] DisableReactiveMask = false`、`DynamicResolution = true`、`DlssReactiveMaskBias = 0`；
  `[FSR] AccAddPerFrame = auto`(0.333)、`MinDisOccAcc = auto`(0.0)、`UseReactiveMaskForTransparency = auto`。
- `GenshinFsr2Bridge = true`、`GenshinTransparentJitter = true`、`GenshinUseCbJitter = true`、
  `GenshinKeepFeatureOnResize = true`、`GenshinForceReset = false`、`GenshinJitterProbe = 0`；
  `GenshinFlipMeterMode = 2`、`GenshinFlipMeterFeed/TrustDriver/PresentPace = true`；
  `GenshinFgDiag = false`、`GenshinOsdDiag = false`；
  `GenshinFpsUnlock = true`、`GenshinFpsUnlockTarget = 120`。
- 另有两处非功能差异：`[Menu] Height = 823 -> 736`（菜单窗口高度，拖拽保存）；
  `[XeFG] InterpolationCount = auto -> 2`（见上）。

## 验证与注意

- 12-20 13:37 启动后插件加载、XeFG 激活、`CreateFeature OK` / `Evaluate OK` 正常；
  OptiScaler.log 仅 `OptiInput` 的既有 WndProc 警告，无 `[E]` 错误。
- `FramerateLimit = 240` 是输出帧上限，3X 时游戏逻辑帧约 80，6X 约 40。
- 已知未处理：运行中菜单热切上采样器到 XeSS 可能当场崩溃（`ffx_12 + FG` 下不支持），
  更换上采样器请改 ini 后重启（`libxess.dll` 也未随包附带）。
- 回退到 12-18 FSR-FG 配置：用 `dist/OptiScaler_GenshinFG_20261218_1624/` 或把
  `FGOutput` 改回 `FSRFG`、`LoadAsiPlugins = false/auto`、删除插件后重启。

## Git 同步

- 本地仓库：提交本文件与 `README_GENSHIN.md`（源码未变）。
- 局域网仓库（`/run/media/mxy/软件/Git仓库/OptiScaler-GenshinPort`）：
  - `releases/OptiScaler_GenshinFG_v1.2.zip`（81,792,616 B，SHA256 `3c871afb…0611`）
  - `releases/OptiScaler-GenshinPort-HWFlipMeter-src-v1.2.zip`（当前 HEAD 源码）
  - `README.md` 更新到 v1.2；源码目录更新 `docs/CHANGE_v1.2.md`、`README_GENSHIN.md`
- GitHub（`BLExplorer/OptiScaler-GenshinPort`）：局域网机 SSH deploy key 尚未授权，暂未推送。
