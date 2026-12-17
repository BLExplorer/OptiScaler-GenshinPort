# OptiScaler Genshin Port —— Anti-Lag 2 集成改动说明（外部审阅用）

> 目的：把「让原神（Genshin Impact）支持 Anti-Lag 2 / 通用低延迟」这条线上做过的所有改动、证据、结论与未解问题，
> 完整交付给另一个工程师或 AI 审阅。
> 代码库：`D:\OptiScaler-GenshinPort-HWFlipMeter`（OptiScaler 的 Genshin 专用 port）
> 时间：2026-12-08 16:30
> 部署产物：`D:\Genshin Impact Game\dbghelp.dll`，28523488 字节，签名 `CN=zenless00`，`status=Valid`

---

## 1. 背景：为什么这件事本来不该由 OptiScaler 做

OptiScaler 有一套通用低延迟框架（`OptiScaler/low_latency/`），结构是 **input → output**：

- **input** 负责告诉框架「一帧开始了 / 一帧结束了」，来源可以是游戏的 Reflex、Anti-Lag 2、XeLL、UE 的 LatencyMarker；
- **output** 负责真正去调用驱动的低延迟 API（AMD Anti-Lag 2 / NVIDIA Reflex / Intel XeLL / 纯 CPU 的 LatencyFlex）。

`Output` 是按显卡自动选的，代码在 `input_common.cpp:137`：

```cpp
LowLatencyMode InputCommon::default_output(API api)
{
    auto vendorId = IdentifyGpu::getPrimaryGpu().vendorId;
    if (api == API::Vulkan) { /* AntiLagVk / Reflex / LatencyFlex */ }
    if (vendorId == VendorId::Intel && api != API::DX11) return LowLatencyMode::XeLL;
    if (vendorId == VendorId::AMD)                       return LowLatencyMode::AntiLag2;
    if (driver_reflex_available(api))                    return LowLatencyMode::Reflex;
    return LowLatencyMode::LatencyFlex;
}
```

**跨显卡能力本来就是现成的**。真正缺的是 input：原神从不调用 Reflex / Anti-Lag 2 / XeLL，框架的 `avaliableInputs` 一直是空的，
于是 `InputCommon::update_low_latency_tech()` 在 `input_common.cpp:376` 直接早退：

```cpp
if (avaliableInputs.count() == 0 && !mode.has_value())
{
    LOG_TRACE("No avaliable inputs");
    return true;   // 什么都不做，菜单里 Active input / output 都是 None
}
```

这就是「加 AL2 支持」这件事的全部起点。

---

## 2. 环境事实（决定了几个坑的形态）

| 事实 | 值 / 证据 |
|---|---|
| GPU | AMD Radeon RX 9070 XT + 核显（两块 AMD GPU，各带一个驱动包） |
| `C:\Windows\System32\amdxc64.dll` | **140 KB** —— 转发壳（forwarder stub） |
| `...\DriverStore\FileRepository\u0206168.inf_amd64_...\B026806\amdxc64.dll` | **143 MB** —— 真正的驱动实现 |
| 游戏渲染路径 | DX11 游戏 → `DxgiFactoryHooks` → `Dx11wDx12SC`（DX11-on-DX12 interop）→ FFX `FrameInterpolationSwapchain` → 真实 DX12 swapchain |
| 出屏 swapchain | 日志：`3840x2160, 2 buffers, swap effect 4`（`DXGI_SWAP_EFFECT_FLIP_DISCARD`），flags `0x2000`（ALLOW_TEARING） |
| FG | FSR 3.1.6 ML Frame Generation（FFX SDK 内嵌，非游戏自带） |
| 游戏帧率上限 | `GenshinFpsUnlockTarget = 175`（由本 port 的解锁补丁写入） |

### 2.1 一个重要细节：`FlipMeterSwapChain` 在本 port 不参与 present

OptiScaler 自己有 `OptiScaler/framegen/flipmeter/FlipMeterSwapChain.cpp`，里面 `:801` 会调用
`InputCommon::fg_frame_type(isGenerated)` 上报插值帧。**但本 port 的 FG 是 FFX 自带的 FI swapchain，不是这个类**：

- 日志里 `Flip meter` 只出现 1 次（`Amdxc64Hooks::SetFlipMeterConfig ... applied mode: 0`），
  完全没有 `Flip meter present ...` 这类每帧日志；
- `Dx11wDx12SC` 的构造日志显示 `fg: 833C97A730` 即 FFX 的 `FrameinterpolationSwapchainDX12` 对象。

**结论：framework 路径下 `InputCommon::fg_frame_type()` 永远不会被调用。** 这一点在后面的问题分析里是关键。

---

## 3. 改动清单

| # | 文件 | 内容 | 作用 |
|---|---|---|---|
| 1 | `OptiScaler/hooks/Amdxc64_Hooks.h/.cpp` | 新增 `Amdxc64Hooks::CreateInterfaceForDevice(IUnknown*)` | 按设备 LUID 拿到**该设备自己驱动包**里的 `AmdExtD3DCreateInterface`，绕开 System32 转发壳 |
| 2 | `OptiScaler/low_latency/low_latency_tech/ll_antilag2.cpp`（`AntiLag2::init`） | 不再调 `AMD::AntiLag2DX12::Initialize`，改用 `CreateInterfaceForDevice` 手工创建 `IAmdExtAntiLagApi` | 框架的 AL2 output 在双 GPU 机器上也能落到正确的驱动实例 |
| 3 | `OptiScaler/low_latency/low_latency_tech/ll_antilag2.h/.cpp` | 新增 `namespace AntiLag2Self`（约 400 行） | AMD 专用的「直连驱动」路径，作 fallback / 对照实验 |
| 4 | `OptiScaler/with_dx12/dx11_with_dx12_sc.cpp` | 新增 `selfDrivenLowLatencyInput` 常量；`Present()` 末尾 `set_sleep_mode` + 每帧 `InputCommon::sleep` | **实际接入框架的入口**：用 OptiScaler 自己的 input 冒充「游戏上报帧边界」 |
| 5 | `OptiScaler/Config.h/.cpp` | 新增 `Inputs.GenshinLowLatencySelfDriven`（默认 `true`）等配置 | 运行期切换「走框架」/「直连驱动」 |
| 6 | `D:\Genshin Impact Game\OptiScaler.ini` | `LowLatencyOutput` 由 `3`（写死 AntiLag2）改为 `1`（Auto） | 否则 NVIDIA 用户会被硬顶到 AL2 上 |
| 7 | `build_sign_deploy.py`（项目根） | 编译 → 签名 → verify → 备份 → 部署 → 原地复验 | 保证每次部署的 dll 都带有效签名（反作弊要求） |

### 3.1 `Amdxc64_Hooks::CreateInterfaceForDevice`

原有 `CreateInterfaceOf()`（本 port 早先为 flip meter 写的，注释已经点明这个坑）：

```cpp
// The hooked amdxc64 is the first one loaded, with two GPUs of a vendor it can belong to the other driver package.
// A device only works with the extension of its own driver, which is loaded by d3d12 from its driver package
static PFN_AmdExtD3DCreateInterface CreateInterfaceOf(IUnknown* pOuter)
{
    ID3D12Device* device = nullptr;
    if (pOuter == nullptr || FAILED(pOuter->QueryInterface(IID_PPV_ARGS(&device))))
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    auto luid = device->GetAdapterLuid();
    device->Release();

    std::filesystem::path store;
    for (const auto& gpu : IdentifyGpu::getAllGpus())
        if (IsEqualLUID(gpu.luid, luid))
            store = gpu.driverStore;

    if (store.empty())
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    auto module = KernelBaseProxy::GetModuleHandleW_()((store / L"amdxc64.dll").c_str());
    if (module == nullptr || module == Amdxc64Hooks::moduleAmdxc64)
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    auto createInterface = reinterpret_cast<PFN_AmdExtD3DCreateInterface>(
        KernelBaseProxy::GetProcAddress_()(module, "AmdExtD3DCreateInterface"));
    if (createInterface == nullptr)
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    static std::once_flag logOnce;
    std::call_once(logOnce, [&] { LOG_INFO(L"Using amdxc64 of the device's driver: {}", store.wstring()); });
    return createInterface;
}

PFN_AmdExtD3DCreateInterface Amdxc64Hooks::CreateInterfaceForDevice(IUnknown* pOuter) { return CreateInterfaceOf(pOuter); }
```

### 3.2 框架 `AntiLag2::init` 改成按设备创建

原来：`AMD::AntiLag2DX12::Initialize(&dx12_ctx, device)` —— 它内部用 `GetModuleHandleA("amdxc64.dll")`，
在双 GPU 机器上拿到的是**先加载的那份（System32 转发壳）**，创建出的接口不绑定这块设备，
所有调用一律 `S_OK` 但驱动一个微秒都不等。

现在：

```cpp
Amdxc64Hooks::giveGameAl2Proxy = false;
ScopedSkipVulkanHooks skipVulkanHooks {};

auto createInterface = Amdxc64Hooks::CreateInterfaceForDevice(dx12_device);
AMD::AntiLag2DX12::IAmdExtAntiLagApi* antiLagApi = nullptr;
HRESULT init_return = createInterface != nullptr
                          ? createInterface(dx12_device, IID_IAmdExtAntiLagApi, (void**) &antiLagApi)
                          : E_NOINTERFACE;

if (SUCCEEDED(init_return) && antiLagApi != nullptr)
{
    dx12_ctx.m_pAntiLagAPI = antiLagApi;

    // What the SDK's Initialize does once it has the interface: start out disabled,
    // the first Update then flips it to enabled
    AMD::AntiLag2DX12::APIData_v1 data {};
    data.uiSize = sizeof(data);
    data.uiVersion = 1;
    data.eMode = 2;            // 2 = disabled
    antiLagApi->UpdateAntiLagState(&data);
    init_return = S_OK;
}
Amdxc64Hooks::giveGameAl2Proxy = true;
```

日志对应：

```
AntiLag2::init FSR Anti-Lag 2.0 DX12 initialized, interface from the device's own driver package
```

### 3.3 接入框架：在 `Dx11wDx12SC::Present` 里冒充 input

`OptiScaler/with_dx12/dx11_with_dx12_sc.cpp:31`：

```cpp
// OptiScaler's own low latency input, for a game that sends none of its own: the framework takes the frame
// boundary from here instead of from the game and then drives whichever output this GPU offers - Anti-Lag 2
// on AMD, Reflex on Nvidia, XeLL on Intel, the internal limiter as the last resort. localContext has to stay
// false, that is what registers OptiScaler as an available input (register_call skips local contexts).
static const InputContext selfDrivenLowLatencyInput { .caller = LowLatencyInput::OptiScaler,
                                                      .localContext = false,
                                                      .noFrameId = true,
                                                      .markerMode = InputMarkerMode::NoMarkers };
```

`Present()` 末尾（约 `:530`）：

```cpp
if (selfDriven)
{
    // The output sleeps only while the sleep mode says enabled, and a game with no low latency of its
    // own never sends one. Setting it once also initializes the output, on the device the frames are
    // presented on. GenshinAntiLag2MaxFps rides along as the output's own limiter.
    static std::atomic_bool sleepModeSet { false };

    if (!sleepModeSet.exchange(true))
    {
        const auto maxFps = Config::Instance()->GenshinAntiLag2MaxFps.value_or_default();

        SleepMode mode {};
        mode.low_latency_enabled = true;
        mode.low_latency_boost = false;
        mode.minimum_interval_us = maxFps > 0 ? (uint32_t) (1000000 / maxFps) : 0;
        mode.use_markers_to_optimize = false;
        mode.use_min_queue_time = false;

        InputCommon::set_sleep_mode(selfDrivenLowLatencyInput, _dx12Device, &mode);
    }

    // One call per frame at the point the CPU should be released: right before the game samples the
    // input of the next frame, which is where the present returns to.
    if (InputCommon::sleep(selfDrivenLowLatencyInput, _dx12Device) == InputResult::NoReadyOutput)
    {
        static std::atomic_bool reported { false };
        if (!reported.exchange(true))
            LOG_WARN("Low latency: the framework found no output for this GPU, nothing holds the CPU");
    }
}
else if (antiLag2Now && SUCCEEDED(result))
{
    AntiLag2Self::PresentTime(presentAfter.QuadPart - presentBefore.QuadPart);
    AntiLag2Self::Frame(_dx12Device);
}
```

框架内部链路（已确认可行）：

```
InputCommon::sleep(input, device)
  → update_low_latency_tech()        // 选 output（default_output: AMD→AntiLag2）
  → AntiLag2::sleep(frame_id)
  → al2_sleep()                      // AMD::AntiLag2DX12::Update(&dx12_ctx, is_enabled(), max_fps)
```

`is_enabled()` 只看 `low_latency_enabled`，而这个值只有游戏发 `SleepMode` 才会置位，原神永不发 → 所以上面手动 `set_sleep_mode` 一次。

### 3.4 `AntiLag2Self`（AMD 直连路径，保留作对照）

`ll_antilag2.cpp:256` 起，独立于框架。要点：

- **按设备创建设施**：同 3.2，`CreateInterfaceForDevice`；
- **帧类型私有数据**（这一条是整条链路能不能压的关键）：

```cpp
// {5083ae5b-8070-4fca-8ee5-3582dd367d13}, read by the FSR FI swapchain before every present
const GUID IID_IFfxAntiLag2Data = { 0x5083ae5b, 0x8070, 0x4fca, { 0x8e, 0xe5, 0x35, 0x82, 0xdd, 0x36, 0x7d, 0x13 } };

struct AntiLag2Data { AMD::AntiLag2DX12::Context* context; bool enabled; };
```

把 `{ &dx12Context, true }` 写进 FFX FI swapchain 的私有数据后，FFX 自己的 presenter 线程每张 present 前会读它并调用
`SetFrameGenFrameType`（`external/FidelityFX-SDK/.../FrameInterpolationSwapchainDX12.cpp:385-410` 原文）：

```cpp
bool isInterpolated = frameType != PacingData::Real;

UINT size = sizeof(data);
if (SUCCEEDED(presenter->swapChain->GetPrivateData(IID_IFfxAntiLag2Data, &size, &data)))
{
    if (data.enabled)
        AMD::AntiLag2DX12::SetFrameGenFrameType(data.context, isInterpolated);
}

presenter->swapChain->Present(uSyncInterval, uFlags);
```

- **每帧一次 `Update`**，直接调接口以保留原始返回值（`S_OK` = 插入了延迟，`S_FALSE` = 判定无需插入），
  并统计 held / app 帧时间 / present 耗时：

```cpp
LOG_INFO("AntiLag 2.0 {} held {:.2f} ms per frame on average, over {} frames, {} delayed / {} no pacing, "
         "app {:.2f} ms/frame, present {:.2f} ms, limiter {}",
         apiName(), held_ms, frames, delayed, skipped, app_ms, present_ms, (int) dx12Context.m_maxFPS);
```

### 3.5 配置项

`Config.h`：

```cpp
// works on any card; GenshinAntiLag2 below is the AMD only one that drives the driver's extension itself. Default true.
CustomOptional<bool, SoftDefault> GenshinLowLatencySelfDriven { true };
CustomOptional<bool, SoftDefault> GenshinAntiLag2 { false };
CustomOptional<bool, SoftDefault> GenshinAntiLag2WithFG { true };
CustomOptional<int,  SoftDefault> GenshinAntiLag2Mode { 2 };      // 1=DX11 扩展, 2=DX12 扩展
CustomOptional<int,  SoftDefault> GenshinAntiLag2MaxFps { 0 };    // AL2 自带限帧器，兼作「驱动是否受理」的判据
```

当前游戏目录 `OptiScaler.ini` 实际值：

```ini
LowLatencyInput  = auto
LowLatencyOutput = 1          ; Auto（原为 3 = 写死 AntiLag2）
GenshinAntiLag2 = true
GenshinAntiLag2WithFG = true
GenshinAntiLag2Mode = 2
GenshinAntiLag2MaxFps = 0
DisableFlipMetering = true    ; 早前修 FSR FG 时留下的，与 AL2 无关
```

---

## 4. 已有的硬证据（来自日志，已归档在 `ANTILAG2_SELF_20261208.md`）

### 4.1 驱动通路是通的 —— 用 AL2 自带限帧器证明

把 `GenshinAntiLag2MaxFps` 设为 `45`（直连路径），日志：

```
15:53:51  held 18.74 ms / 78 frames
15:53:53  held 20.82 ms / 86 frames      1/45 = 22.2 ms
15:53:57  held 21.37 ms / 91 frames
```

`held` 就是 `UpdateAntiLagState(nullptr)` 内部实际睡眠的时间；用户 OSD 上原始帧也确实被压到 45。
→ **状态调用真的到达了设备驱动包的 AL2 实现**，此前「只跟转发壳说话 / 驱动没受理」的推断全部作废。

### 4.2 `maxFps = 0` 时 held 只有 0.04 ms 的原因

| 驱动内部功能 | 依赖信息 | 本 port 表现 |
|---|---|---|
| 限帧器 | 只看 present 节拍 | 正常（22 ms 可复现） |
| 延迟插入 | CPU 领先 GPU 的排队量 | ≈ 0 |

FSR FG 的 presenter 线程会阻塞渲染线程，app 每帧都在 present 上等 → CPU 从不领先 GPU → 「该等多久」算出来是 0。
加上出屏 swapchain 只有 2 个 buffer，队列本来就浅。

### 4.3 关键测量（直连路径，关 FG，原生 4K）

```
app 11.5 ms/frame   （≈87 fps，上限 175，没撞限）
present 0.41 ms
held 0.04 ms
```

→ 队列从未堆积，驱动不压是**正确行为**。原神在 4K 下通常是 CPU（引擎主线程）瓶颈。

---

## 5. 当前状态与未解问题

### 5.1 最近一次运行（16:24，framework 路径）

日志确认框架**已经起来了**：

```
16:24:03  fakenvapi.LowLatencyOutput: 1
16:24:06  InputCommon::update_low_latency_tech  Low latency input: OptiScaler
16:24:06  AntiLag2::init  FSR Anti-Lag 2.0 DX12 initialized, interface from the device's own driver package
16:24:06  InputCommon::init_tech::<lambda_1>::operator ()  LowLatency algo: AntiLag2
```

菜单里也应该显示 `Active input: OptiScaler / Active output: FSR Anti-Lag 2.0`。

### 5.2 现象：按 `Alt+Shift+L`（AMD 驱动自带 AL2 延迟监视器）仍然只有**一个暗黄色帧数**，没有白/绿延迟数字

按 AMD 文档，正常生效时应该有两个数字（绿值 1.0~2.0 = 已生效，>3 = 集成有问题）；只有一个帧数意味着驱动认为
「这个进程的 AL2 没有可显示的帧内延迟数据」。

### 5.3 我的三个假设（按可能性排序）

**假设 A（最可能）：framework 路径下，驱动收不到「哪些 present 是插值帧」。**

- 直连路径靠 `IID_IFfxAntiLag2Data` 私有数据让 **FFX 自己的 presenter 线程**逐帧调用 `SetFrameGenFrameType`；
- framework 路径把这段整个丢掉了，改为依赖 `InputCommon::fg_frame_type()`；
- 而 `fg_frame_type()` 的**唯一调用点**是 `FlipMeterSwapChain.cpp:801`，本 port 的 FG 是 FFX 的 FI swapchain，
  **这个类根本不参与 present**（见 2.1）→ `fg_frame_type()` 一次都不会被调用；
- 于是框架的 `AntiLag2::set_fg_type()` 也从没被调用 → 驱动看到一帧两张 present，无法区分真实/生成帧 → 不 pacing。

**假设 B：held 数据其实存在，只是我们把诊断删了。**
framework 的 `AntiLag2::al2_sleep()` 不打印 held（只有 `LOG_TRACE_LOWLATENCY`），
所以现在**完全没有可观测数据**。这本身是个必须修掉的盲区——否则任何结论都是猜。

**假设 C：这条 DX11-on-DX12 链路对驱动不透明**（app 已提交、present 立刻返回，队列浅到没有可压缩空间）。
4.3 的测量支持这个假设在「CPU 瓶颈场景」下成立，但无法解释「GPU 满载时也只有 0.04 ms」——那是假设 A 的领域。

### 5.4 给审阅者的具体问题

1. **在 framework 路径下，如何正确把 FFX FI swapchain 的 AntiLag2 私有数据指向 framework 的 `dx12_ctx`？**
   框架的 `AntiLag2::get_tech_context()` 返回 `&dx12_ctx`，但 `dx11_with_dx12_sc.cpp` 里拿不到这个指针。
   是应该 (a) 给 `AntiLag2` 加一个 `RegisterSwapchain(IUnknown*)`（内部写私有数据），
   还是 (b) 干脆在 `Dx11wDx12SC::Present` 里按 FFX 的语义自己调 `SetFrameGenFrameType`（每帧两张 present，第一张 real、第二张 interpolated）？
   哪种更符合 AL2 的 pacing 语义？
2. **一帧游戏画面 push 两张 present，而框架只给一次 `sleep`。** AL2 的延迟插入是「每次 Update 一次」还是「每次 present 一次」？
   如果是后者，framework 的 input 抽象（每 app frame 一次 sleep）是否天生不够？
3. **如何在不改框架公共 API 的前提下测量 held？** 是否可以在 `AntiLag2::al2_sleep()` 里直接 QPC 计时并每 2 秒打日志（只在本 port 的 fork 里）？
4. **`LowLatencyInput::OptiScaler` 这个 input 的语义**：它本来是给 DLSSG 用的（`noFrameId = true`），
   现在被拿来给「完全没有低延迟 API 的游戏」用，是否违背设计意图？会不会导致 `dlssg_types_presents()` 之类的旁路逻辑误判？
5. 在 NVIDIA / Intel 上这条路径**完全没有实测**（本机只有 AMD）。Reflex 需要 nvapi、XeLL 需要 xell 运行库，
   缺失时框架会退到 `LatencyFlex`（纯 CPU 计时，不压驱动）。这种降级是否可接受？

---

## 6. 已知风险

| 风险 | 说明 |
|---|---|
| 签名 | 部署的 `dbghelp.dll` 必须带 Authenticode 签名，否则被反作弊判定。当前 `CN=zenless00`，`status=Valid`，由 `build_sign_deploy.py` 强制保证 |
| 双 GPU | 若某个用户只有一块 GPU 或只有核显，`CreateInterfaceForDevice` 会回落到 `o_AmdExtD3DCreateInterface`（原始 hook），行为等同旧路径 |
| 非 AMD 卡 | framework 路径会选 Reflex / XeLL / LatencyFlex，未实测 |
| 观测盲区 | framework 路径当前无 held 日志（见假设 B），必须先补回观测再谈优化 |
| 与 FG 的交互 | `GenshinAntiLag2WithFG = true` 时 AL2 与 FG 同时开。直连路径实测可共存（限帧器在 FG 下也生效），framework 路径未验证 |

---

## 7. 构建 / 部署流程

```bash
cd D:\OptiScaler-GenshinPort-HWFlipMeter
python build_sign_deploy.py            # 只编译 + 签名 + verify
python build_sign_deploy.py --deploy   # 追加：备份 → 部署到 D:\Genshin Impact Game → 原地复验签名
```

签名为 `signtool sign /sha1 9291B14E388EF0BC98E303CFB572B526F4DEBEA3 /fd SHA256 /a`（证书 `CN=zenless00`，当前用户证书库带私钥，不加时间戳）。

复验：

```powershell
$f = Get-Item "D:\Genshin Impact Game\dbghelp.dll"
$s = Get-AuthenticodeSignature $f.FullName
"{0} bytes  {1:HH:mm:ss}  {2}  status={3}" -f $f.Length, $f.LastWriteTime, $s.SignerCertificate.Subject, $s.Status
```

---

---

## 8. 一句话总结（给审阅者）

> AL2 的驱动通路已经实证打通（限帧器能精确压到 45 fps），但**在 FSR-FG 场景下，驱动需要逐帧知道「这张 present 是生成的」才会 pacing**；
> 直连路径用 FFX 的私有数据做到了这一点，而把它改造成通用框架路径时**丢掉了这一路信息**，
> 所以现在监视器只剩一个帧数。下一步应该是：把「写 FFX 私有数据」这个能力接到 framework 的 `AntiLag2` 上，
> 同时把 held 计时补回日志，用 `app / present / held` 三个数做判据。

---

## 9. v2 修订（16:40）—— 针对审阅意见的处理

审阅意见共 5 组，逐条对应如下。

### 9.1 补观测（意见「Q3 / 先做这一步」）

框架路径之前没有 held，等于没有判据。现在两条路径共用同一套计数（`Al2Diag`，`ll_antilag2.cpp` 顶部）：

- `al2_sleep()` 里对 `Update` 前后取 QPC；
- 每次调用与上一次调用的间隔 = app 帧时间；
- `Update` 的返回值分别计入 `delayed`（`S_OK`）/ `no pacing`（`S_FALSE`）；
- present 耗时由 `Dx11wDx12SC::Present` 计时后送入同一模块（两条路径都记）。

每 2 秒一条，两条路径格式完全相同，只差标签，便于 A/B：

```
AntiLag 2.0 DX12 (framework) held 0.04 ms per frame on average, over 220 frames, 220 delayed / 0 no pacing, app 11.50 ms/frame, present 0.41 ms
AntiLag 2.0 DX12 (self)      held ...
AntiLag 2.0 DX11 (self)      held ...
```

### 9.2 接上帧类型（意见「Q1 选 (a)」）

- **没有**在 `Dx11wDx12SC::Present` 里调 `SetFrameGenFrameType`（那是 app 线程，FFX 的真实 present 在 presenter 线程且经过 pacing，时序会错位）；
- 改为复用 FFX 现成机制：把 output 的 context 写进 swapchain 私有数据，让 FFX 自己的 presenter 线程逐帧标记。
- 新增 `LowLatencyTech::attach_swapchain / detach_swapchain`（默认空实现），框架的 `AntiLag2` 实现它，
  `InputCommon::attach_swapchain()` 转发到当前 output；`Dx11wDx12SC::Present` 在 output 就绪后调用一次（按 swapchain 指针变化触发，改分辨率后重挂）。
- **生命周期**按意见改成「静态间接」思路的等价物：`AntiLag2::dx12_ctx` 改成 **静态存储**（`static` 成员），
  地址整个进程不变，presenter 线程任何时刻读到的都不是野指针；`deinit()` 第一步先写 `enabled = false` 再释放 API；
  换 swapchain 时先把旧的那个置 `enabled = false`（旧 swapchain 里残留的 presenter 线程会跳过），再挂新的。
- 私有数据写入统一到一个函数 `SetFfxAntiLag2Data(swapchain, context, enabled, log)`，两条路径同一份代码。

### 9.3 Q2：每帧一次 Update 够用

按你的判断实现：`Update` 仍是每个 app 帧一次（框架的 `sleep`），帧类型由 `SetFrameGenFrameType` 每张 present 一次，交给 FFX 转发。
若后续实测仍无 pacing，再考虑「两张 present 各一次 Update」的实验分支。

### 9.4 Q4：`LowLatencyInput::OptiScaler` 的复用风险

已 grep：`avaliableInputs[LowLatencyInput::OptiScaler]` 只出现在 `default_input()` / `experimental_input()` 的兜底分支，
`fg_frame_type()` / `dlssg_types_presents()` 的判断都基于 `activeOutput`，不看 input 是谁。耦合点不超过两处，暂不新增枚举，
但在文档里记录为「若后续出现误判，改新增 `SelfDriven` 值」。

### 9.5 Q5：非 AMD 降级不再默认接受

- 当 output 解析成 `LatencyFlex`（即没有 nvapi / xell 的纯 CPU 计时），自驱动**直接放弃**并打 WARN，
  不再假装在压；提示把 `GenshinLowLatencySelfDriven` 改成 `false` 走直连 AL2。
- `GenshinLowLatencySelfDriven` 的默认值仍是 `true`，但由于上一条，无驱动扩展的机器实际不会启动，
  等同「不默认开启」。是否把默认值改成 `false`，等非 AMD 实测后决定。

### 9.6 其余小问题

| 意见 | 处理 |
|---|---|
| `sleepModeSet` 一次性静态标志 | 改为按设备指针（`sleepModeDevice`）判定，设备/交换链重建后重新下发 `SleepMode` |
| `CreateInterfaceOf` 回落静默 | 三条回落路径各打一条 WARN（「驱动包没解析到 / dll 未加载 / 没有导出」），并说明「返回 S_OK 但什么都不做」 |
| 配置歧义（`GenshinAntiLag2` 与 selfDriven 同时为 true） | 两条路径在 `Present` 里按 `selfDriven` 互斥：`antiLag2Now = lowLatencyAllowed && !wantsFramework`，不会同时初始化 |
| Update 与游戏限帧器的顺序 | 保持「Present 返回后再 Update」；已知在「GPU 瓶颈 + 撞游戏帧率上限」时顺序会影响压的幅度，列为待测项 |

### 9.7 仍未做 / 待你确认的实验

1. **对照实验（最关键）**：直连路径（`GenshinLowLatencySelfDriven = false`，带私有数据）+ FG 开，
   看 `Alt+Shift+L` 是一个数字还是两个，以及日志里的 `held / app / present`。
   - 两个数字 + held 有值 → 假设 A 成立，framework 路径补上 attach 后应当同样有值；
   - 仍是一个数字 → 假设 A 不成立或不唯一，回到假设 C（DX11 设备 vs DX12 设备）。
2. **DX11 扩展对照**：`GenshinAntiLag2Mode = 1` 再跑一次，比较 `held`。
3. **GPU 瓶颈实测**：渲染精度 1.5 + 关 FG，确认 `app` 涨到 25 ms 以上时 `present` 与 `held` 是否跟着涨。
4. 上述三项都通过后，再决定 `GenshinLowLatencySelfDriven` 的默认值与非 AMD 支持范围。

### 9.8 当前部署

`dbghelp.dll` 28524000 字节 / 16:38 / `CN=zenless00` / `status=Valid`（游戏目录原地复验）。

## 10. v3 修订（17:09）—— meter 被建在包装对象上，改绑到真交换链

### 10.1 这一轮实测（信任驱动模式，17:00~17:01）

- `SetFlipMeterConfig requested 2 / applied 2 / result 0`：meter 确实开了，不是被压成 0 的老问题。
  但 FSR 在 17:00:12、17:00:43、17:00:52、17:01:02 四次 `requested 0`（它自己想关），被 `GenshinFlipMeterMode=2` 又改回 2。
- `Flip meter left to the driver: status 0, result 0, frames left 0/1, target` 以约 58k QPC（≈5.1 ms）递增。
  驱动答 Ok，说明它接受配置，也接受我们的 Present。
- 但：`Al2Diag` 全程 `held 0.03~0.06 ms`，100 % `delayed`、0 `no pacing`，`app 8.4~10.4 ms`，`present 0.55~1.65 ms`；
  `FgDiag` 为 `flips/s=195 appFps=97 flipsPerFrame=2.00 avgAheadMs≈1.97 late=88~150/390`。
  → 驱动的 target 只领先 2 ms 且三成 present 迟到，等于把 present 原样镜像，没有 pacing 任何一 flip。监视器 999 不消失。

### 10.2 根因：meter 建在了包装对象上

启动日志的地址已经能把链子对上：

| 地址 | 对象 |
| --- | --- |
| `EF46E13A90` | meter 的 `pOuter`，即 `WrappedIDXGISwapChain4`（我们的包装类） |
| `EF46E10D80` | 该包装类包住的**真 DXGI 交换链** |
| `EF46E08460` | FFX 的 FG 代理交换链（`IID_IFfxAntiLag2Data` 写在这里） |

FFX 把「你给我的这个 swapchain」直接拿去 `CreateInterface(..., IID_IAmdExtFlipMeter)`，于是驱动拿到的是包装类；
真正提交给 DWM 的 flip 发生在 `EF46E10D80` 上。驱动手里没有那个对象的 flip 队列，能做的只有答 Ok + 按 present 节奏推进 target，
这与 `held≈0`、`status 0`、`999` 三个现象完全自洽。

### 10.3 改动

1. `wrapped/wrapped_swapchain.h/.cpp`：新增 `static IDXGISwapChain* RealOf(IUnknown*)`，
   构造/析构里维护 `proxy → real` 注册表。用注册表而不是 `dynamic_cast`，不依赖 RTTI，也不需要调用方知道类型。
2. `hooks/Amdxc64_Hooks.cpp`：新增 `MoveFlipMeterToRealSwapchain()`，在 `hkFactoryCreateInterface` 里
   （`riid == IID_IAmdExtFlipMeter`）用 `real->GetDevice()` + `CreateFlipMeter(device, real, ...)` 在真交换链上重建 meter；
   **新 meter 建成功才**释放旧的并替换 `ppvObject`，失败保留旧对象并 WARN（不会把 FSR 弄成没 meter）。
   成功后 `flipMeterFeed.meterOnOwnSwapChain = false`，掩码分支自然不再走。
3. `Config.h/.cpp`：新增 `Inputs.GenshinFlipMeterRealSwapchain`，默认 `true`；设 false 即回旧绑定，无需重编。

### 10.4 下一次运行要看的三条

1. 必须有 `Flip meter moved from the wrapper XXXXX to the swapchain YYYYY it presents on`。
2. `status`：0 且 `held` 上升 = 驱动真在 pace；7/8 = 驱动仍拒绝（换链也救不了，那就收手，结论是 FG 下不可计量）。
3. 若出现 `Flip meter on the real swapchain ... was refused` + `CreateFlipMeter` 失败码，说明驱动不允许二次创建，
   那就要改成「一开始就别让 FFX 建在包装对象上」，即 hook `ffxCreateContext` 传内层交换链。

### 10.5 当前部署

`dbghelp.dll` 28533216 字节 / 17:09 / `CN=zenless00` / `status=Valid`（备份 `dbghelp.dll.bak-20261208-1709-before-deploy`）。
