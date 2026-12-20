# OptiScaler Genshin Port — FSR Frame Generation + AMD Anti-Lag 2 + HW Flip Meter

这是基于 [OptiScaler](https://github.com/optiscaler/OptiScaler) 的 Genshin Impact 专用分支，
补齐了 Genshin 的 D3D11on12 路径下让 FSR ML Frame Generation、AMD Anti-Lag 2 与驱动
HW Flip Meter（Driver Frame Pacing）协同工作所需的修改与修复。

> 仅用于学习与个人使用。使用前请自行确认游戏条款与本机环境；本分支不包含游戏文件，
> 也不分发任何官方签名证书。

## 主要改动

1. **HW Flip Meter 喂帧（`OptiScaler/hooks/Amdxc64_Hooks.cpp`、`AmdExtFlipMeter.h`）**
   - FSR ML FG 交换链会向驱动请求 flip metering，但不会为每次 present 发送 pacing 信息；
     驱动因此无法按时放行 flip，表现为"开了插帧但没效果"或卡顿。
   - 本分支在真实输出交换链上创建 meter，并为每个 flip 构造 `presentId` / `targetQpc` /
     `framesLeft` 等 pacing 信息，让驱动能正确 hold 生成帧与游戏帧。
   - `PaceFlipMeterPresent` 使用 `realGeneratedThisFrame` 计算 `framesLeft` / `generating`，
     修复了场景切换/开地图时承诺的生成帧未到达导致的约 195 ms 驱动超时卡顿。
   - `WaitUntilQpc` 使用 `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 高精度 waitable timer
     （最后 0.25 ms 自旋），替代 `Sleep()`，消除进程定时器 tick（1~15.6 ms）把 pre-wait
     拖过 flip 槽位造成的掉帧与延迟。

2. **AMD Anti-Lag 2 驱动直连（`OptiScaler/low_latency/low_latency_tech/ll_antilag2.cpp`）**
   - Genshin 本身不调用 Reflex / Anti-Lag / XeLL；本分支由 OptiScaler 直接驱动 DX12
     Anti-Lag 2 扩展，并在 FG 运行时用 `SetFrameGenFrameType` / `MarkEndOfFrameRendering`
     把正确的帧类型标记绑定到对应的 present。

3. **可复现的测量套件（`tools/measure/`）**
   - `collect.ps1`：管理员 PowerShell 调用 PresentMon 采集 `YuanShen.exe` 的 CSV。
   - `summarize.py`：按交换链汇总 `MsBetweenPresents`、`MsBetweenDisplayChange`、
     `MsUntilDisplayed`、`MsAllInputToPhotonLatency` 等指标。
   - 需要 PresentMon 2.6.1（从官方 Release 下载 `PresentMon-2.6.1-x64.exe` 放到 `tools/`）。

4. **原神 FSR2 桥接（`OptiScaler/genshin/GenshinFsr2Bridge.cpp`）**
   - 接管游戏内部 FSR2 pass 的输出并交给 OptiScaler 的 FSR4（DX11on12）与 FSR-FG；运动矢量按
     R10G10B10A2 平方编码解码，jitter 默认读取 `cb0[112]/[113]`（`GenshinUseCbJitter`）。
   - **多视角独立历史**：分屏/多相机场景每帧对 FSR2 评估 2 次（两套 color SRV/输出 RTV）。
     按 `color_srv` 为每个并发 view 分配独立 NGX feature（`FeatureSlot g_slots[4]`），修复共用一个
     feature 导致两视角历史交错的大面积蓝色涂抹。
   - **顺序切换复用槽位**：以 `State::frameCount` 判定同帧并发；UI/地图/场景切换（跨帧换新
     color SRV）复用最近使用槽、保留 NGX handle 并 `Reset=1` 清历史，避免 `ReleaseFeature`
     约 500 ms 的同步停顿。
   - 诊断开关 `GenshinForceReset`、`GenshinJitterProbe` 仅用于排查，正常游玩保持默认关闭/0。

详细配置项见 `OptiScaler.ini` 中 `Genshin*` 段落及 `Config.md`；本分支默认推荐配置见
最新部署包内的 `README.txt`。

## 发布包 v1.2（2026-12-20）

- 主 DLL 仍为 `20261218_1624` 构建；`OptiScaler.ini` 更新为 12-20 实测配置。
- 新增 `OptiScaler/plugins/MFGUnlocker.asi`（[dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker)
  v1.7.3，`CN=zenless00` 签名）与 `libxess_fg.dll` / `libxell.dll`：`LoadAsiPlugins = true`，
  `[FrameGen] FGOutput = XeFG`，`[XeFG] InterpolationCount = 2`（3X）。原神无 DLSSG/streamline，
  插件只能通过 OptiScaler 的 XeFG 输出提供多帧生成（XeMFG）。
- `[OptiFG] ResourceFlip = true`（菜单 `Flip (Unity)`）：翻正喂给 FG 的 Depth/Velocity（Unity 朝向）。
- `[FrameGen] DisableFlipMetering = auto`：驱动按 FSR/XeFG 请求接管 HW Flip Metering。
- 变更记录见 `docs/CHANGE_v1.2.md`。

## 目录结构

```
OptiScaler/            主源码（C++ / Visual Studio 2022 / x64）
OptiScaler.sln         解决方案
OptiScaler.ini         默认配置模板
tools/measure/         PresentMon 采集与汇总脚本
build_sign_deploy.py   本机构建 → 签名 → 可选部署到游戏目录
docs/                  版本变更与排查记录
```

## 编译（Windows x64）

依赖：
- Visual Studio 2022 Build Tools（MSVC v143 + Windows SDK）
- 第三方依赖位于 `external/`（simpleini、spdlog、unordered_dense、magic_enum、
  FidelityFX-SDK、xess、vulkan headers、nvapi、directx_agility_sdk 等）。
  由于体积较大，公开仓库不包含 `external/`，请参照上游 OptiScaler 的依赖获取方式准备该目录。

```powershell
# 仅构建 + 签名
python build_sign_deploy.py

# 构建 + 签名 + 部署为游戏目录的 dbghelp.dll
python build_sign_deploy.py --deploy
```

说明：
- 脚本默认使用证书主题 `zenless00` 做 Authenticode 签名（Genshin 反作弊要求 `dbghelp.dll`
  保持可验证签名）；没有该证书时请自行替换签名逻辑或仅做本地构建。
- 构建产物位于 `x64/Release/a/OptiScaler.dll`，部署时重命名为 `dbghelp.dll`。
- Genshin 游戏目录在脚本顶部 `GAME_DIR` 中配置，按本机路径修改。

## 已知限制

- Radeon 延迟监视器 FPS 约显示为实际 2 倍（驱动按 flip 计数），看延迟行即可。
- 开 FG 时延迟两行为灰色：`UpdateAntiLagState` 位于 present 之后，拿不到完整区间。
- 传送/切换区域后偶发约 190–245 ms 单帧停顿：驱动在 `UpdateAntiLagState` 内等待未按时
  到达的生成 flip，代码层无法中断。
- 不勾选 "Disable HW Flip Metering" 时，驱动 hold 与游戏帧到达抖动相位差仍会带来少量
  2–3 ms 短间隔（观感上拖影略重于勾选模式）；勾选后驱动不 hold、观感更干净，但插帧的
  可见收益会下降。
- 运行中在菜单把上采样器热切到 XeSS 可能崩溃（本配置为 `ffx_12` + 帧生成）；更改上采样器
  建议修改 ini 后重启游戏。
- 原神非 DLSS 游戏且无 `streamline`，MFG Unlocker 的 DLSSG 预设/DLSS 5 功能不适用，仅使用其 XeMFG 路线。
- v1.2 的发布包不附带 `libxess.dll` / `libxess_dx11.dll`（XeSS 超分运行时），仅附带 XeFG 所需的
  `libxess_fg.dll` 与 `libxell.dll`。

## 许可

继承上游 OptiScaler 的 GPLv3（见 `LICENSE`）。使用的 AMD FidelityFX SDK、Intel XeSS、
NVIDIA 等第三方组件遵循各自许可。
