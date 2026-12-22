OptiScaler Genshin Port — v1.3（2026-12-22）
================================================================
发布版本 Release : v1.3
主 DLL 构建 Build: 20261222_1116（2026-12-22 11:16 构建并部署）
源码提交 Commit  : 567dc71（FG 恢复首帧修复）
                   on top of 8451002（合并上游 nightly 20261221 / 08d1e649）
签名 Signature   : CN=zenless00（Authenticode -> Valid），FileVersion 10.0.0.1
主 DLL           : OptiScaler.dll -> 由安装脚本改名为 dbghelp.dll
                   30,433,248 bytes
                   MD5    B088F0F04DAC050CADC7526D4AEE5262
                   SHA256 7F666A5EDFA96763F4847DB2F365A91015142ABA9A998F5479EBA58DF58CB3DD

本版内容
--------
- 底层升级：合并上游 OptiScaler nightly 20261221（提交 08d1e649，自 11-27 基线共 101 个提交，
  355 个文件改动），完整保留原神分支全部定制并重新构建。
- 修复：打开/关闭背包、角色界面、地图、退出加载界面后「卡几帧再恢复」。
- 打包：改为完整部署包（与 OptiScaler_GenshinFG_20261218_1624_plugins_full.rar 类似），
  包含全部运行库、插件、许可与文档；根目录放 OptiScaler.dll，由安装 bat 改名为 dbghelp.dll。
- 安装 bat：启动时询问显卡类型（A/I 卡 或 N 卡），按选择应用不同 OptiScaler.ini 预设。

安装（解压到游戏根目录，与 YuanShen.exe 同级）
------------------------------------------------
1) 把压缩包内全部文件解压到原神游戏目录（Genshin Impact Game\）。
2) 双击运行「setup_windows - 原神懒人版.bat」，按提示输入：
     1 = AMD / Intel 显卡（A/I 卡）：FSR4 超分（Dx11Upscaler = ffx_12）+ FSR-FG 帧生成
     2 = NVIDIA 显卡（N 卡，需 RTX）：DLSS 超分（Dx11Upscaler = dlss）+ FSR-FG 帧生成
   也可以直接带参数运行：setup_windows - 原神懒人版.bat ai
                         setup_windows - 原神懒人版.bat nvidia
3) 脚本会自动：
     - 备份已有的 OptiScaler.ini / dbghelp.dll 为 .bak-<时间戳>
     - 复制 presets\ 中对应预设到 OptiScaler.ini
     - 把 OptiScaler.dll 改名为 dbghelp.dll 完成代理安装
4) 启动游戏，按 Insert 打开 OptiScaler 菜单。

切换显卡预设：重新运行 bat 选择另一项（或手动把 presets\ 内对应 ini 覆盖 OptiScaler.ini）后重启游戏。

包内文件
--------
[安装与说明]
  setup_windows - 原神懒人版.bat   交互安装 + 显卡类型选择（A/I vs N）
  setup_windows.bat                上游通用安装脚本（不选择显卡预设）
  setup_linux.sh                   Linux / Wine 安装脚本
  README.md / README.txt           本说明
  !! EXTRACT ALL FILES TO GAME FOLDER !!   0 字节提示文件

[主程序与配置]
  OptiScaler.dll                   30,433,248 B，CN=zenless00 签名（安装脚本改名为 dbghelp.dll）
  OptiScaler.ini                   默认 A/I 卡预设（= presets\OptiScaler_AI.ini）
  presets\OptiScaler_AI.ini        A/I 卡：Dx11Upscaler = ffx_12（FSR4）+ FGOutput = FSRFG
  presets\OptiScaler_NVIDIA.ini    N 卡：Dx11Upscaler = dlss（DLSS）+ FGOutput = FSRFG

[运行时 OptiScaler\]
  D3D12_OptiScaler\D3D12Core.dll                                Agility SDK
  amd_fidelityfx_framegeneration_dx12.dll                       FSR 帧生成（DX12）
  amd_fidelityfx_loader_dx12.dll                                FidelityFX 加载器（DX12）
  amd_fidelityfx_upscaler_dx12.dll                              FSR 超分（DX12）
  （Vulkan 运行库不在主包内）
  dlssg_to_fsr3_amd_is_better.dll                               Nukem's FSR3 FG 兼容库
  libxess.dll / libxess_dx11.dll                                XeSS 超分（预置，供备用）
  libxess_fg.dll / libxell.dll                                  XeFG 帧生成 / XeLL
  nvngx_dlss.dll                                                NVIDIA DLSS 310.9.16 运行时（N 卡专用）
  nvngx_dlss.license.txt                                        NVIDIA RTX SDKs LICENSE
  Streamlined_fetcher_windows.bat                               Streamline 抓取脚本（备用）
  plugins\GenshinTweaks.asi                                     原神插件（已签名）
  plugins\MFGUnlocker.asi                                       MFG Unlocker v1.7.3（已签名）

[许可与文档]
  Licenses\DirectX_LICENSE.txt / FidelityFX_v1_LICENSE.md / FidelityFX_v2_LICENSE.md / XeSS_LICENSE.txt
  docs\CHANGE_v1.3.md、CHANGE_v1.2.md、CHANGE_20261218-1624.md 等历史变更说明

两套显卡预设（presets\）
-----------------------
两套预设仅一处不同：Dx11Upscaler。
  A/I 卡：Dx11Upscaler = ffx_12   （FSR4 超分，DX11on12）
  N 卡  ：Dx11Upscaler = dlss     （DLSS 超分，DX11on12，需要 OptiScaler\nvngx_dlss.dll）
其余保持当前实测配置：
  [FrameGen] FGOutput = FSRFG（FSR 机器学习帧生成）；FGInput = Upscaler；Enabled = true
  [FSRFG]    DisableFlipMetering = true（驱动不 hold；用户实测选择）
  [NvApi]    DisableFlipMetering = auto
  [OptiFG]   ResourceFlip = true（Flip (Unity)，翻正 Depth/Velocity）
  [Upscalers] Dx11Upscaler 见上；Dx12Upscaler = auto；VulkanUpscaler = auto
  [FrameGen] FramerateLimit = 240；GenshinFpsUnlock = true，GenshinFpsUnlockTarget = 120
  [Inputs]   GenshinFsr2Bridge = true，GenshinTransparentJitter = true，GenshinUseCbJitter = true，
             GenshinKeepFeatureOnResize = true，GenshinFgPauseDelayMs = 0，
             GenshinFlipMeterMode = 2，GenshinFlipMeterFeed/TrustDriver/PresentPace = true
  [InitFlags] DisableReactiveMask = false，DynamicResolution = true，DlssReactiveMaskBias = 0
  [FSR]      AccAddPerFrame = auto（0.333），MinDisOccAcc = auto（0.0），
             UseReactiveMaskForTransparency = auto
  [Plugins]  LoadAsiPlugins = true（加载 GenshinTweaks.asi 与 MFGUnlocker.asi）
  [Plugin.GenshinTweaks] TouchScreen=false，DisableUnderwaterMask=true，EnableAntiCensor=true，DisableCharFade=true
  [XeFG]     InterpolationCount = 2（备用：切到 XeFG 时默认 3X）

说明：
- N 卡预设参考 StillMi/OptiScaler-Genshin-DLSS 的 DLSS 超分方案（Dx11Upscaler=dlss + nvngx_dlss.dll）。
  原神没有 DLSSG / streamline，所以帧生成仍使用 FSR-FG，不使用 DLSS FG。
  N 卡预设未在本机（AMD 显卡）实测；若 N 卡上遇到画面问题，可改回 A/I 预设的 FSR4（ffx_12）。
- A/I 预设的更多帧生成选项：如需 v1.2 的 XeFG 3X + MFG Unlocker（XeMFG）多帧生成，
  把 OptiScaler.ini 改成 FGOutput = XeFG、[XeFG] InterpolationCount = 2，重启游戏即可（运行库与插件已随包附带）。
- 请勿在游戏运行中用菜单把上采样器热切到 XeSS（ffx_12 + FG 下可能当场崩溃）；更换上采样器请改 ini 后重启。
- 回退：把游戏目录中的 dbghelp.dll.bak-<时间戳> 改回 dbghelp.dll 即可。

v1.3 相对 v1.2 的改动
----------------------
1) 合并上游 OptiScaler nightly 20261221（08d1e649）
   - 基线 5685a918a1（11-27）→ 08d1e649（12-21），中间 101 个提交、355 个文件改动。
   - 上游新增/调整：LFX2、重投影、FrameGen Overlap、TargetFps、新菜单主题、交换链释放与队列所有权、
     FG_Hooks 重构；LoadAsiPlugins 默认 auto；模板 ini 默认值无破坏性变化；
     插件 SDK 仅注释变化（MFGUnlocker.asi 保持 ABI 兼容）。
   - 保留全部原神定制并解决冲突：State.h（保留 sharedInstance / isSecondaryNvngx，
     合入上游原子 _instance 与 InitializeInstance）、OptiScaler.vcxproj（保留 6 个 genshin 源文件）、
     Amdxc64_Hooks.cpp、FfxApi_Dx12_FG.cpp（fIndex）、wrapped_swapchain.h/.cpp
     （RealOf 注册表 + 上游 Handle/PresentQueue）、external/nvngx_dlss_sdk 头文件取上游。
   - 适配：上游把 LowLatencyMode::LatencyFlex 拆成 LatencyFlex1/LatencyFlex2，
     dx11_with_dx12_sc.cpp 中的回退判断同步改为拒绝两者。

2) 修复 UI / 地图 / 加载切换后「卡几帧」
   - 现象：打开关闭背包、角色界面、退出地图等操作后帧时间突然升到约 20 ms/帧，约 5-6 帧后恢复。
   - 原因：FSRFG 暂停后重新激活时，IFGFeature_Dx12::NewFrame() 先调用 UpdateTarget()，
     把 _targetFrame 设为 _frameCount + 10，使 IsPaused() 在约 10 个帧计数（约 5-6 个游戏帧）内保持为真；
     期间 FFX 交换链已经 Configure(enabled=true)，但 Dispatch()/FGPresent 跳过生成，游戏帧被拖慢。
   - 修复（提交 567dc71）：FGOutput=FSRFG 时恢复帧直接把 _targetFrame 置 0，使生成从恢复的那一帧开始；
     其他 FG 输出保持上游 UpdateTarget() 行为。

3) 打包与安装变更
   - 采用完整部署包布局（参考 OptiScaler_GenshinFG_20261218_1624_plugins_full.rar）：
     根目录 OptiScaler.dll + 完整 OptiScaler\ 运行库 + 插件 + Licenses + docs + 安装脚本；
     不再把 dbghelp.dll 直接放进根目录，而由 bat 安装时改名（原 dbghelp.dll 自动备份）。
   - 新增 presets\OptiScaler_AI.ini 与 presets\OptiScaler_NVIDIA.ini，
     setup_windows - 原神懒人版.bat 启动时选择 A/I 卡或 N 卡并应用对应预设。
   - 新增 OptiScaler\nvngx_dlss.dll（NVIDIA DLSS 310.9.16，NVIDIA Corporation 原签名）与许可证；
     新增 OptiScaler\plugins\GenshinTweaks.asi（原神插件，CN=zenless00 签名）。
   - 随包附带 GenshinTweaks.asi 的开关位于 [Plugin.GenshinTweaks]；当前为关闭触屏 UI、
     隐藏水下遮罩、开启反和谐（EnableAntiCensor）与关闭角色虚化（DisableCharFade）。

已知限制
--------
- Radeon 延迟监视器左上角 FPS 约显示为实际 2 倍（驱动按 flip 计数），看延迟两行即可。
- 开 FG 时延迟两行为灰色：UpdateAntiLagState 位于 present 之后，拿不到完整区间。
- 传送/切换区域后偶发约 190-245 ms 单帧停顿：驱动在 UpdateAntiLagState 内等待未按时到达的 flip。
- 地图拖拽 10-17 fps 是游戏重绘地图的 GPU 时间，不在本层。
- 运行中用菜单把上采样器热切到 XeSS 可能崩溃；请改 ini 后重启。
- N 卡 DLSS 预设未在本机实测，仅按参考仓库方案配置；如异常请切回 A/I 预设验证或反馈。
- 原神无 DLSSG/streamline，MFG Unlocker 的 DLSSG 预设/DLSS 5 标签不适用于本游戏，仅 XeMFG 路线有效。

致谢
----
optiscaler/OptiScaler、BLExplorer/OptiScaler-GenshinPort、StillMi/OptiScaler-Genshin-DLSS（DLSS 超分配置与
nvngx_dlss.dll 方案参考）、dashdogy/MFG-Unlocker（MFG Unlocker v1.7.3）、GenshinTweaks 插件作者，
以及 FidelityFX SDK / Intel XeSS / NVIDIA DLSS / Nukem9 dlssg-to-fsr3 等开源项目。
