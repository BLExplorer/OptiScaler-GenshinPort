# OptiScaler Genshin Port — v1.3（2026-12-22）

发布版本 Release: **`v1.3`** · 主 DLL 构建 Build: `20261222_1116` · 签名 Signature: `CN=zenless00` (Authenticode → Valid)
主 DLL: `OptiScaler.dll` → 安装为 `dbghelp.dll`（30,433,248 bytes，MD5 `B088F0F04DAC050CADC7526D4AEE5262`，
SHA256 `7F666A5EDFA96763F4847DB2F365A91015142ABA9A998F5479EBA58DF58CB3DD`）
源码提交 Source: `567dc71`（FG 恢复首帧修复）+ `8451002`（合并上游 nightly 20261221 / `08d1e649`）
发布包 Package: `OptiScaler_GenshinFG_v1.3.rar`（完整部署包布局）

---

## 这是什么

基于 [OptiScaler](https://github.com/optiscaler/OptiScaler) 的《原神》(Genshin Impact) 专用修改版：

- **A/I 卡（AMD / Intel）**：FSR4 超分（`Dx11Upscaler = ffx_12`）+ FSR-FG 帧生成（`FGOutput = FSRFG`）。
- **N 卡（NVIDIA RTX）**：DLSS 超分（`Dx11Upscaler = dlss`，附带 `OptiScaler\nvngx_dlss.dll` 310.9.16）+
  FSR-FG 帧生成；参考 [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS)。
- 原神 FSR2 桥接（多视角独立 feature 槽位、UI 切换顺序复用）、HW Flip Meter 喂帧、AMD Anti-Lag 2 直连、
  FPS 解锁、Jitter 读取与动态分辨率处理。
- 附带已签名的 `MFGUnlocker.asi`（v1.7.3，XeMFG 多帧生成）与 `GenshinTweaks.asi` 插件，以及完整运行库。

> 仅用于学习与个人使用。本包不包含任何游戏文件，也不分发任何官方签名证书。使用前请自行确认游戏条款与本机环境。

## 安装

1. 把压缩包内**全部文件**解压到原神游戏目录（与 `YuanShen.exe` 同级）。
2. 双击运行 `setup_windows - 原神懒人版.bat`：
   - 按提示输入 `1` = AMD / Intel 显卡（A/I 卡），`2` = NVIDIA 显卡（N 卡，需 RTX）；直接回车默认 `1`。
   - 也可命令行：`setup_windows - 原神懒人版.bat ai` 或 `setup_windows - 原神懒人版.bat nvidia`。
   - 脚本会把已有 `OptiScaler.ini` / `dbghelp.dll` 备份为 `.bak-<时间戳>`，应用 `presets\` 中对应预设到
     `OptiScaler.ini`，再把 `OptiScaler.dll` 改名为 `dbghelp.dll` 完成注入代理安装。
3. 启动游戏。游戏内按 `Insert` 打开 OptiScaler 菜单。

> 目录里那个 0 字节的 `!! EXTRACT ALL FILES TO GAME FOLDER !!` 是提示文件，不是程序，可以删掉。
> `setup_windows.bat` 为上游通用安装脚本（不选择显卡预设），Linux/Wine 用 `setup_linux.sh`。
> 主包因 GitHub 100 MiB 限制未含 3 个 Vulkan 运行库（`amd_fidelityfx_*_vk.dll`）；两个 `.asi` 插件已包含在 `OptiScaler\plugins\`。

## 显卡预设（`presets\`）

| 预设 | 适用 | `Dx11Upscaler` | 超分 | 帧生成 | 额外运行时 |
|---|---|---|---|---|---|
| `OptiScaler_AI.ini` | AMD / Intel | `ffx_12` | FSR4（DX11on12） | FSR-FG | 随包 AMD FidelityFX 运行库 |
| `OptiScaler_NVIDIA.ini` | NVIDIA RTX | `dlss` | DLSS | FSR-FG | `OptiScaler\nvngx_dlss.dll`（DLSS 310.9.16） |

两套预设除 `Dx11Upscaler` 外其余配置一致，采用当前实测配置：

- `[FrameGen] FGOutput = FSRFG`、`FGInput = Upscaler`、`Enabled = true`、`FramerateLimit = 240`
- `[FSRFG] DisableFlipMetering = true`（驱动不 hold；用户实测选择），`[NvApi] DisableFlipMetering = auto`
- `[OptiFG] ResourceFlip = true`（Flip (Unity)：翻正 Depth / Velocity）
- `[Inputs] GenshinFsr2Bridge = true`、`GenshinTransparentJitter = true`、`GenshinUseCbJitter = true`、
  `GenshinKeepFeatureOnResize = true`、`GenshinFgPauseDelayMs = 0`、`GenshinFlipMeterMode = 2`、
  `GenshinFlipMeterFeed = true`、`GenshinFlipMeterTrustDriver = true`、`GenshinFlipMeterPresentPace = true`、
  `GenshinFpsUnlock = true`、`GenshinFpsUnlockTarget = 120`
- `[InitFlags] DisableReactiveMask = false`、`DynamicResolution = true`、`DlssReactiveMaskBias = 0`
- `[FSR] AccAddPerFrame = auto`（0.333）、`MinDisOccAcc = auto`（0.0）、`UseReactiveMaskForTransparency = auto`
- `[Plugins] LoadAsiPlugins = true`；加载 `GenshinTweaks.asi`、`MFGUnlocker.asi`
- `[Plugin.GenshinTweaks] TouchScreen = false`、`DisableUnderwaterMask = true`、`EnableAntiCensor = true`、
  `DisableCharFade = true`
- `[XeFG] InterpolationCount = 2`（备用：把 `FGOutput` 改为 `XeFG` 可直接用 v1.2 的 XeFG 3X / XeMFG）

切换预设：重新运行 `setup_windows - 原神懒人版.bat` 选择另一项，或手动用 `presets\` 中对应 ini 覆盖
`OptiScaler.ini` 后重启游戏。

## v1.3 变更

### 1. 合并上游 OptiScaler nightly 20261221（`08d1e649`）

- 从上游基线 `5685a918a1`（11-27）升级到 `08d1e649`（12-21），共 101 个提交、355 个文件改动。
- 保留全部原神定制：FSR2 桥接（分槽 / 顺序复用）、FSR-FG 直连与暂停延迟、Anti-Lag 2 直连/框架路径、
  HW Flip Meter 喂帧、FPS 解锁、共享 State、插件支持。
- 解决冲突：`State.h`、`OptiScaler.vcxproj`、`Amdxc64_Hooks.cpp`、`FfxApi_Dx12_FG.cpp`、
  `wrapped_swapchain.h/.cpp`、`external/nvngx_dlss_sdk/nvsdk_ngx*.h`。
- 适配上游 `LowLatencyMode::LatencyFlex` 重命名为 `LatencyFlex1` / `LatencyFlex2`：
  `dx11_with_dx12_sc.cpp` 的回退判断同步拒绝两者。
- 上游插件 SDK 仅注释变化（MFGUnlocker ABI 兼容）；`LoadAsiPlugins` 默认 `auto`；模板 ini 默认值无破坏性变化。

### 2. 修复 UI / 地图 / 加载切换后卡几帧

- **现象**：打开/关闭背包、角色界面、退出地图等操作后，帧时间突然升至约 20 ms/帧，约 5–6 帧后恢复。
- **根因**：FSRFG 暂停后重新激活时，`IFGFeature_Dx12::NewFrame()` 先调用 `UpdateTarget()`，把 `_targetFrame`
  设为 `_frameCount + 10`，使 `IsPaused()` 在约 10 个帧计数内为真；期间 FFX 交换链已 `Configure(enabled=true)`，
  但 `Dispatch()` / `FGPresent` 跳过生成，导致游戏帧被拖慢。
- **修复**：提交 `567dc71`，当 `FGOutput::FSRFG` 时恢复帧直接把 `_targetFrame` 置 0，生成从恢复的那一帧开始；
  其他输出保持上游 `UpdateTarget()` 行为。

### 3. 完整部署包 + 显卡选择 bat

- 布局参考上一版完整包：根目录 `OptiScaler.dll` + 完整 DX11/12 `OptiScaler\` 运行库 +
  `OptiScaler\plugins\` + `Licenses\` + `docs\` + 安装脚本，不再直接放 `dbghelp.dll`。
  3 个 Vulkan 运行库为控制在 GitHub 100 MiB 单文件以内不放入主包。
- 新增 `presets\OptiScaler_AI.ini` / `presets\OptiScaler_NVIDIA.ini`，bat 选择显卡后写入 `OptiScaler.ini`。
- 新增 `OptiScaler\nvngx_dlss.dll`（NVIDIA DLSS 310.9.16，NVIDIA 原签名）与 `nvngx_dlss.license.txt`。
- 新增 `OptiScaler\plugins\GenshinTweaks.asi`（`CN=zenless00` 签名）。

## 已知限制

1. Radeon 延迟监视器左上角 FPS 约为实际 2 倍（驱动按 flip 计数），看延迟两行即可。
2. 开 FG 时延迟两行为灰色：`UpdateAntiLagState` 在 present 之后，拿不到完整区间。
3. 传送/切换区域后偶发约 190–245 ms 单帧停顿：驱动等待不会按时到达的 flip，代码层无法中断。
4. 地图拖拽 10–17 fps 是游戏重绘地图的 GPU 时间，不在本层。
5. 运行中用菜单热切到 XeSS 可能崩溃（`ffx_12 + FG` 下不支持）；请修改 ini 后重启游戏。
6. N 卡 DLSS 预设未在本机（AMD 显卡）实测，仅按参考仓库方案配置；若异常可切回 A/I 预设。
7. 原神没有 DLSSG / streamline，MFG Unlocker 的 DLSSG 预设 / DLSS 5 标签不适用，仅 XeMFG 路线有效。

## 致谢

- [optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler) — 上游主项目
- [StillMi/OptiScaler-Genshin-DLSS](https://github.com/StillMi/OptiScaler-Genshin-DLSS) — DLSS 超分配置与 `nvngx_dlss.dll` 方案参考
- [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) — MFG Unlocker v1.7.3 插件
- GenshinTweaks 插件作者 — 反和谐 / 隐藏水下遮罩 / 角色虚化 / 触屏 UI 开关插件
- GPUOpen FidelityFX SDK、Intel XeSS、NVIDIA DLSS、Nukem9 dlssg-to-fsr3 等开源项目
