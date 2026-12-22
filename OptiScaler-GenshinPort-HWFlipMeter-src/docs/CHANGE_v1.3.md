# v1.3 — 2026-12-22（合并上游 nightly 20261221 + UI 恢复卡顿修复 + 完整部署包 + A/I / N 卡预设）

- 发布包：`dist/OptiScaler_GenshinFG_v1.3.rar`
  （目录 `dist/OptiScaler_GenshinFG_v1.3/`，含 `SHA256SUMS.txt`）
- 主 DLL：`OptiScaler.dll`（安装 bat 改名为 `dbghelp.dll`），30,433,248 B
  - 版本串 `10.0.0.1`，构建日期串 `20261222_111552`（BuildInfo 嵌入 commit `8451002`，
    实际源码已含后续提交 `567dc71`，因其在构建前写入资源文件）
  - MD5 `b088f0f04dac050cadc7526d4aee5262`
  - SHA256 `7f666a5edfa96763f4847db2f365a91015142aba9a998f5479eba58df58cb3dd`
  - 签名 `CN=zenless00`（Authenticode Valid）
- 源码：`567dc71`（FG 恢复首帧修复）位于 `8451002`（Merge upstream OptiScaler nightly
  20261221 `08d1e649` into Genshin port）之上；相对 v1.2（`448ff92`）共 355 个文件变更、
  +96,768 / -45,300 行（其中绝大多数来自上游合并）。

## 相对 v1.2 的两项代码改动

### 1. 合并上游 OptiScaler nightly 20261221（`08d1e649`）

- 原基线 `5685a918a1`（2026-11-27）→ `08d1e649`（nightly 20261221），中间 101 个提交。
- 上游主要内容：LFX2 / 重投影 / FrameGen Overlap / TargetFps / 新菜单主题 / 交换链释放与队列所有权、
  FG_Hooks 重构、upscalers 适配；`LoadAsiPlugins` 模板默认改为 `auto`；`FGInput` 去掉 `ForceXeLL`；
  Nvngx `Combo` 移除；插件 SDK 仅注释变化（MFGUnlocker v1.7.3 保持 ABI 兼容）；模板 ini 默认值
  无可感知变化。
- 保持原神分支全部定制：FSR2 桥接分槽 / 顺序复用、FSRFG 直连回调与暂停延迟、Anti-Lag 2
  直连 / 框架路径、HW Flip Meter 喂帧、FPS 解锁、共享 State、插件加载。
- 冲突处理：
  - `OptiScaler/State.h`：保留 `sharedInstance` / `isSecondaryNvngx`，合入上游原子 `_instance`
    与 `InitializeInstance()`。
  - `OptiScaler/OptiScaler.vcxproj`：保留 6 个 `genshin\*.cpp`，移除上游已删的 `Nvngx_Combo.cpp`。
  - `OptiScaler/hooks/Amdxc64_Hooks.cpp`、`OptiScaler/inputs/FG/FfxApi_Dx12_FG.cpp`（去掉重复
    `fIndex` 声明、保留函数顶部 `fIndex`）、`OptiScaler/wrapped/wrapped_swapchain.h/.cpp`
    （保留 `RealOf` 注册表 + 上游 `Handle()/PresentQueue()/lfx2_device.h`）。
  - `external/nvngx_dlss_sdk/nvsdk_ngx.h`、`nvsdk_ngx_vk.h` 取上游版本。
  - 语义适配：上游把 `LowLatencyMode::LatencyFlex` 拆分为 `LatencyFlex1` / `LatencyFlex2`，
    `OptiScaler/with_dx12/dx11_with_dx12_sc.cpp` 的回退拒绝判断同步改为两者都拒绝。
- 首次构建曾报 `dx11_with_dx12_sc.cpp` 枚举名错误，按上条修复后构建成功。

### 2. 修复 UI / 地图 / 加载切换后卡几帧（`567dc71`）

- 用户反馈：合并 nightly 后打开/关闭背包、退出地图等操作会卡几帧再恢复。
- 日志分析（10:45–11:20）：53 次 `FSRFG_Dx12::Deactivate` / `Activate` 成对出现；每次暂停前有
  `Dispatched with the same frame id!`，每次恢复后恰好 6 条
  `IFGFeature::StartNewFrame Frame count jumped too much`，间隔约 20 ms/帧，直到
  `update FPS limit through AntiLag2` 从 4167 us 恢复 8334 us（约 120 ms）。
- 根因：`IFGFeature_Dx12::NewFrame()` 的重新激活路径先调用 `UpdateTarget()`，把 `_targetFrame`
  设为 `_frameCount + 10`，使 `IsPaused()` 在约 10 个帧计数（约 5–6 个游戏帧）保持为真；此时
  FFX 交换链已 `Configure(enabled=true)`，但 `FSRFG_Dx12::Dispatch()` / `FGPresent` 跳过生成，
  游戏帧被拖慢。
- 修复：`OptiScaler/framegen/IFGFeature_Dx12.cpp` 中，当
  `State::Instance().activeFgOutput == FGOutput::FSRFG` 时恢复帧直接把 `_targetFrame = 0`，
  其余输出保持上游 `UpdateTarget()` 行为。
- 验证（11:17:59 启动 `20261222_111552` 构建，日志持续至 11:38 本轮运行）：多次
  `Deactivate/Activate` 后紧随的 AL2 采样为 8.33–9.4 ms（修复前恢复窗口约 20 ms/帧），
  无崩溃；`OptiScaler.log` 仅局域网环境下的 `Version check failed` 与既有 `OptiInput WndProc`
  警告，无其他 `[E]`。

## 打包方式改为完整部署包

参考上一版完整包（`OptiScaler_GenshinFG_20261218_1624_plugins_full.rar`）的布局：

- 根目录：`OptiScaler.dll`（由 bat 改名为 `dbghelp.dll`，不再直接附带 `dbghelp.dll`）、
  `OptiScaler.ini`、`presets\`、`setup_windows - 原神懒人版.bat`、`setup_windows.bat`、
  `setup_linux.sh`、`README.md`、`README.txt`、`SHA256SUMS.txt`、0 字节
  `!! EXTRACT ALL FILES TO GAME FOLDER !!`。
- `OptiScaler\`：DX11/DX12 完整运行库（FSR 超分/帧生成、D3D12 Agility SDK、XeSS、XeSS-FG、XeLL、
  `dlssg_to_fsr3_amd_is_better.dll`、`Streamlined_fetcher_windows.bat`、`nvngx_dlss.dll` 及许可证）。
  主包不含 `amd_fidelityfx_*_vk.dll`（3 个共约 73 MB），以把 RAR 压在 GitHub 100 MiB 单文件限制以内
  （约 88.7 MB）；两个 `.asi` 插件已包含在 `OptiScaler\plugins\`。
- `OptiScaler\plugins\`：`GenshinTweaks.asi`、`MFGUnlocker.asi`（均为 `CN=zenless00` 签名；
  不含 `.bak-unsigned` 未签名备份）。
- `docs\`：含本文件与历史变更记录；`Licenses\`：DirectX / FidelityFX v1、v2 / XeSS 许可。

### 新增显卡预设与安装 bat

- `presets\OptiScaler_AI.ini`（A/I 卡）：`Dx11Upscaler = ffx_12`（FSR4 on DX11on12）。
- `presets\OptiScaler_NVIDIA.ini`（N 卡）：`Dx11Upscaler = dlss`（DLSS on DX11on12，
  需要 `OptiScaler\nvngx_dlss.dll`）。
- 其余配置两套一致，取自 12-21/12-22 当前实测 ini（原始未自改版见下方「配置状态」）：
  `FGOutput = FSRFG`、`FGInput = Upscaler`、`Enabled = true`、`FramerateLimit = 240`；
  `[FSRFG] DisableFlipMetering = true`、`[NvApi] DisableFlipMetering = auto`；
  `[OptiFG] ResourceFlip = true`；`DisableReactiveMask = false`、`DynamicResolution = true`、
  `DlssReactiveMaskBias = 0`；`[FSR] AccAddPerFrame = auto`(0.333)、`MinDisOccAcc = auto`(0.0)；
  `GenshinFsr2Bridge = true`、`GenshinTransparentJitter = true`、`GenshinUseCbJitter = true`、
  `GenshinKeepFeatureOnResize = true`、`GenshinFgPauseDelayMs = 0`、`GenshinFlipMeterMode = 2`、
  `GenshinFlipMeterFeed/TrustDriver/PresentPace = true`、`GenshinFpsUnlock = true`（目标 120）；
  `LoadAsiPlugins = true`；`[Plugin.GenshinTweaks] TouchScreen=false`、
  `DisableUnderwaterMask=true`、`EnableAntiCensor=true`、`DisableCharFade=true`；
  `[XeFG] InterpolationCount = 2`（切回 XeFG 3X 时使用）。
- `setup_windows - 原神懒人版.bat`（GBK / CRLF）：
  - 显示显卡类型菜单：`1` = AMD/Intel（A/I 卡），`2` = NVIDIA（N 卡，RTX）；直接回车默认 `1`；
    也支持参数 `ai` / `nvidia`。
  - 备份现有 `OptiScaler.ini`、`dbghelp.dll` 为 `.bak-<时间戳>`；复制对应 `presets\*.ini`
    到 `OptiScaler.ini`；检查 N 卡的 `OptiScaler\nvngx_dlss.dll`；将 `OptiScaler.dll`
    移动为 `dbghelp.dll`（若 `OptiScaler.dll` 不存在但已有 `dbghelp.dll`，视为已安装，仅切换 ini）。
  - 已在临时目录验证 4 种输入（参数 `nvidia`、`ai`、交互输入 `2`、直接回车）均正确应用预设并安装。

### 新增文件与哈希

| 文件 | 大小 (B) | MD5 | SHA256 |
|---|---:|---|---|
| `OptiScaler.dll` | 30,433,248 | `b088f0f04dac050cadc7526d4aee5262` | `7f666a5edfa96763f4847db2f365a91015142aba9a998f5479eba58df58cb3dd` |
| `OptiScaler.ini` / `presets\OptiScaler_AI.ini` | 71,491 | `3e16f3c1a631b41856aff26f18335474` | `ba394aa7c8f9d023e19e8b0419cba6c0b735df0ca6b72f66e3d85aaa339199cb` |
| `presets\OptiScaler_NVIDIA.ini` | 71,520 | `17a7a70eb0b4465efada548860d2ed47` | `16139aa3cf626ca2de226cade824410eeb0ec1fa661d6ab52d766314aa1cfcce` |
| `OptiScaler\nvngx_dlss.dll`（DLSS 310.9.16，NVIDIA 原签名） | 58,956,912 | `dc1a83569dcbe51823c1b108a9ede468` | `d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e` |
| `OptiScaler\nvngx_dlss.license.txt` | 26,727 | `7d22ec8cf3399c21c4212bcb64239b45` | `3027f23ca5a46dd9cb8183fbd522983a86f64d7daac5982912bf9f214671f294` |
| `OptiScaler\plugins\GenshinTweaks.asi`（CN=zenless00） | 80,864 | `eafb6cd6f850597d3b5d658ca5b3cf14` | `1f2a5c8ed192b5f27daba20dbe6c1b060ae1a73cc7752400c4e30a3741ae72ad` |
| `OptiScaler\plugins\MFGUnlocker.asi`（CN=zenless00） | 15,882,208 | `5c0f1e3afc97500863e10199c4035dd8` | `137f1024618b25809abf9b881850c95c442fdebb495d6c1db4460e56782aec11` |
| `setup_windows - 原神懒人版.bat` | 3,268 | `6fa93a5794957000ad576f243e63ed31` | `8fb8371ecf01b7249c02298fbf7bc6ce86926d7699f7b1a72daec3caaf8e59b0` |
| `README.txt` | 10,876 | `051200e0019ca47f7c6aa2eb1ee8e8c1` | `ed85d70ec733d3d9b93db24ee34e5cd602255a83a55732012562d00b0acbff68` |
| `README.md` | 7,932 | `98297820475ad07213fb1d1e94824133` | `0168d894767e0accd01faf54b7bcef139ef3e5a847882c7ed04547cc8e1365ba` |

- `nvngx_dlss.dll`：取自 `StillMi/OptiScaler-Genshin-DLSS` 仓库 `OptiScaler/nvngx_dlss.dll`
  （git blob `23c4672e4a31ef303e8f98ff4f0d146bd1718ccf` 校验一致），文件版本 310.9.16，
  `NVIDIA Corporation` 原签名 Valid。许可证文本未改动（git blob 字节一致）。
- `GenshinTweaks.asi`：取自游戏目录 `OptiScaler\plugins\GenshinTweaks.asi`（12-21 13:08，
  `CN=zenless00` 签名 Valid，80864 B），支持原神 7.3 的反和谐、关闭角色虚化、隐藏水下遮罩、
  触屏 UI 开关；设置写入 `[Plugin.GenshinTweaks]`。未随包附带其未签名备份。
- `MFGUnlocker.asi`：沿用 v1.2 的 v1.7.3 签名版（来源 dashdogy/MFG-Unlocker，已签名 Valid），
  仍处于 `LoadAsiPlugins=true` 加载路径；当前 A/I 预设 `FGOutput=FSRFG` 下多为待命，
  切到 XeFG 时用于 XeMFG 多帧生成。
- 其余运行库、`D3D12_OptiScaler\D3D12Core.dll`、`dlssg_to_fsr3_amd_is_better.dll`、
  `libxess*.dll`、`libxell.dll` 均沿用上一版构建所带版本（哈希见包内 `SHA256SUMS.txt`）。
- `README.md` / `README.txt`：更新为 v1.3，包含完整包清单、两套显卡预设说明、N 卡 DLSS 方案、
  上游合并与 UI 恢复修复说明、已知限制与致谢。

## 配置状态说明

- 游戏目录当前 `OptiScaler.ini`（71,422 B，MD5 `58f38ea6350b1e1f862fdc87387059da`）
  为 12-21/12-22 实机使用配置（`FGOutput=FSRFG`、`[FSRFG] DisableFlipMetering=true`、
  `ResourceFlip=true`、`LoadAsiPlugins=true`、`[Plugin.GenshinTweaks]` 4 项），本包 A/I 预设
  即取自该配置，仅在最前面加了一行预设标识注释（大小 71,422 → 71,491 B）。
- N 卡预设与 A/I 预设仅 `Dx11Upscaler` 不同（`ffx_12` → `dlss`）；方案参考
  `StillMi/OptiScaler-Genshin-DLSS`（其 `README` 说明仅 RTX、`Dx11Upscaler=dlss`、
  `OptiScaler/nvngx_dlss.dll` 310.9.16，帧生成仍为 `FSRFG`）。本机为 AMD 显卡，N 卡预设
  未实机验证，已在 README 中注明；如异常可切回 A/I 预设。
- 未修改游戏目录任何文件；打包期间游戏进程仍在运行（11:17 起），仅读取复制。

## 待办 / 后续

- 同步局域网 Git：已完成（v1.3 主包 `OptiScaler_GenshinFG_v1.3.rar`、源码包与文档）。
- GitHub `BLExplorer/OptiScaler-GenshinPort`：已推送 v1.3 发布。
