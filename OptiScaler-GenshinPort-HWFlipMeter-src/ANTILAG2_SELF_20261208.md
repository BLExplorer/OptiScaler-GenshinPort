# Genshin 的 Anti-Lag 2（自驱）

## 为什么原来的 `LowLatencyOutput = 3` 没用

OptiScaler 的低延迟是"翻译器"结构：`LowLatencyInput`（游戏调用 Reflex / Anti-Lag 2 / XeLL）
→ `LowLatencyOutput`（替成 LatencyFlex / AL2 / XeLL / Reflex / FPS Limiter）。

`InputCommon::update_low_latency_tech()` 里有一条硬门槛：

```cpp
// An output asked for (OptiScaler's XeFG) starts without one
if (avaliableInputs.count() == 0 && !mode.has_value())
{
    LOG_TRACE("No avaliable inputs");
    return true;
}
```

`avaliableInputs` 只在游戏**真的调过**对应 API 时才置位（`register_call()`）。
Genshin 一个都不调（无 Reflex、无 AL2、无 XeLL），所以 `LowLatencyOutput = 3` 永远停在
"有输出配置但没有输入"，输出从不启动 —— ini 里写了也没用，日志里连 `LowLatency algo` 都不出现。

## 做法

让 OptiScaler 自己充当输入，直接调驱动自己的 DX11 Anti-Lag 2 扩展（`amdxx64.dll` 的
`AmdDxExtCreate11`），也就是 CS2 之类 DX11 游戏走的同一条路径。它与 DX12 版不同：

- 没有 marker、没有 frame type，全 API 就三个：`Initialize` / `Update` / `DeInitialize`
- `Update(ctx, true, maxFPS)` 每帧一次即可：驱动自己看 present 的时间，把 CPU 压到"刚好赶上下一帧"
  才放行

调用点选在**游戏的 present 返回之后**，因为游戏下一帧开头就要采样输入，这里正是驱动应该松手的位置。

### 修正（2026-12-08 15:06）

第一版只挂在 `wrapped_swapchain.cpp` 的 `LocalPresent` 上，实测**一次都没执行**：这个 port 走的是
`Dx11wDx12SC`，游戏的 `IDXGISwapChain` 就是它，present 全走 `dx11_with_dx12_sc.cpp` 的
`Dx11wDx12SC::Present`，`WrappedIDXGISwapChain4::LocalPresent` 根本没被调用（日志里只有配置行、
没有 `AntiLag 2.0 DX11 started`）。现在两个 present 路径都接上了。

### 改动

| 文件 | 内容 |
|---|---|
| `Config.h` / `Config.cpp` | `Inputs.GenshinAntiLag2`（默认 false）、`Inputs.GenshinAntiLag2WithFG`（默认 true） |
| `low_latency/low_latency_tech/ll_antilag2.h/.cpp` | `AntiLag2Self::Frame()` / `Stop()`：懒初始化、每帧 Update、每 2 秒记录驱动实际压了多少毫秒 |
| `wrapped/wrapped_swapchain.cpp` | `LocalPresent` 里 present 成功后调用 |
| `with_dx12/dx11_with_dx12_sc.cpp` | `Dx11wDx12SC::Present` 末尾调用（本 port 实际生效的那条） |

### 门控

`GenshinAntiLag2 && present 成功`，`GenshinAntiLag2WithFG = true` 时 FG 生成期间也照常调用；
设成 false 则只在 `FG 没在生成 / 已暂停` 时调用。

FG 期间默认可并行：DX11 版 Anti-Lag 2 没有帧类型概念，它只负责压 CPU，
不会去抢 FG swapchain 的 flip 节拍。若实测发现与 FG 打架，把这一项关掉即可，不用重编译。

## 判读

**OSD 的 Low Latency 面板里 `Active input / Active output = None` 是正常的**，不能用来判断本功能：
那是 OptiScaler 自己那套 `LowLatencyInput → LowLatencyOutput` 框架的状态，本方案**故意绕过**它
（框架要求游戏先调 Reflex/AL2/XeLL 才有 input，Genshin 一个都不调），所以永远显示 None。

真正的判读在日志（`LogToFile = true`，LogLevel 2）里三行：

```
[I] AntiLag 2.0 DX12 started by OptiScaler on the presenting device     ← DX12 扩展起来了
[I] AntiLag 2.0 DX12 held 3.40 ms per frame on average, over 240 frames ← 生效
[I] AntiLag 2.0 DX11 is not offered by the driver: <hresult>            ← 两个都没给
```

## 第二轮：DX11 扩展起来了但驱动不压（2026-12-08 15:11）

修好调用点后 AL2 确实跑了，但**压住的只有 0.04 ms**：

```
[I] AntiLag 2.0 DX11 started by OptiScaler ...        ← 15:07:52，S_OK
[I] AntiLag 2.0 DX11 held 0.04 ms per frame on average, over 232~243 frames   ← 全窗口都是这个数
每 2 秒约 235 帧 → appFPS ≈ 117
```

原因在结构上：DX11 扩展靠**它看到的 present 时序**算该压多久，而本 port 的 DX11 侧是那个
**隐藏的 real11 swapchain，用 `Present(0, …)` 不等待地一张张刷**（`dx11_with_dx12_sc.cpp:485`），
真正出屏的是它上面那张 DX12 FG swapchain。DX11 这边没有 vblank 参考 → 驱动算出的目标时间就是
"现在" → 不压。

所以换成 **DX12 扩展**（`GenshinAntiLag2Mode = 2`，默认）：它初始化在真正出屏的 DX12 设备上，
并且按 SDK 要求在 FG present 之前补了 `MarkEndOfFrameRendering`（SDK 原文：开启帧生
成时必须在 FG Present 之前调用）。

| 项目 | 值 |
|---|---|
| `GenshinAntiLag2` | true |
| `GenshinAntiLag2WithFG` | true（FG 生成期间也压） |
| `GenshinAntiLag2Mode` | **2** = DX12（1 = DX11，保留做对照） |

`GenshinAntiLag2Mode = 1` 可随时回退到 DX11 那条，改 ini 即可。

## 第三轮：DX12 也是 held ≈ 0（2026-12-08 15:14）

```
15:13:22  [I] AntiLag 2.0 DX12 started by OptiScaler on the presenting device
15:14:12  [I] AntiLag 2.0 DX12 held 0.04 ms per frame on average, over 236 frames
...       （36 个采样窗口全是 0.04~0.05，实测 appFPS 115）
```

结论：**两个扩展都被驱动接受了（S_OK，每帧都调到了），但驱动认为没有需要压的余量。**

这符合 Anti-Lag 2 的机制：它不是无条件睡，而是把 CPU 压到"GPU 刚好要用下一帧"的时刻。
现在这局的 app 帧率 115、上限 120（`GenshinFpsUnlockTarget`），**帧预算本身是够的**
（要么撞在上限上，要么是 CPU 单线程瓶颈），队列里没有堆积 → 驱动算出不该等 → 0.04 ms 就是
一次 API 调用的开销。

**验证 AL2 真能压的正确场景**：让 GPU 成为瓶颈而不是上限/CPU 瓶颈，比如
FG 关掉 + 4K 原生 + 最高画质 / 把 `GenshinFpsUnlockTarget` 提到 240 不设限，
进场景后看 `held` 是否升到 1~4 ms。升上去就说明扩展可用，之前的 0.04 只是"没有余量可拿"。

`held` 就是驱动真的把 CPU 压住了多久。`0.00 ms` 说明扩展起来了但驱动没插手
（swapchain 不是 flip model、被 DWM 合成、或者帧本来就晚），这时要么换独占全屏，
要么走另一条路：用 FG 的 DX12 设备跑 AL2 DX12（带 `SetFrameGenFrameType`），
但那条路只能在 FG 打开时用。

## 第四轮：GPU 真的跑满了，held 还是 0（2026-12-08 15:23）

用户把场景压到 GPU 瓶颈再跑了一遍（`15:20:24`–`15:22:56`，每秒 **95 张 present**，即 app ≈ 47 fps、
FG 翻倍到 95），日志里 60 多个采样窗口全是 `held 0.04~0.06 ms`。**"没有余量可拿"的说法被证伪**：
GPU 已经满载，驱动依然一动不动。

### 找到的漏项：SDK 第七步没做

GPUOpen 集成文档原文：

> `AMD::AntiLag2DX12::SetFrameGenFrameType(&context, bInterpolatedFrame)` also needs to be called,
> but FSR 3.1.1 onwards calls this for you. **However, for this to work, you will need to poke some
> data into the DXGI swapchain's private data each frame** using a specific struct format using a
> specific GUID.

本仓库 `FrameInterpolationSwapchainDX12.cpp:400` 正是这段：

```cpp
struct AntiLag2Data { AMD::AntiLag2DX12::Context* context; bool enabled; } data;
// {5083ae5b-8070-4fca-8ee5-3582dd367d13}
if (SUCCEEDED(presenter->swapChain->GetPrivateData(IID_IFfxAntiLag2Data, &size, &data)))
    if (data.enabled)
        AMD::AntiLag2DX12::SetFrameGenFrameType(data.context, isInterpolated);
```

这个私有数据**我们从来没写**，于是 FSR 3.1.6 的 presenter 线程每帧读不到、也就从不告诉驱动
"这一张是插值帧、那一张是真实帧"。而这里有两个结构性事实让这件事变致命：

1. 真正的 `Present` 发生在 **FSR FG 自己的 presenter 线程**（`presenterThread`），不是调 `Update()` 的渲染线程。
2. 一帧游戏画面会 push 两张 present（real + interpolated）。驱动如果不知道哪张是生成的，
   就没法从 present 节拍里反推出真实游戏的帧时间 → 算不出该压多久 → 返回 S_FALSE 什么都不做。

这解释了为什么 DX11 和 DX12 两条扩展都是 0.04 ms：不是选错了 API，是少喂了最关键的一路信息。

### 本轮改动

| 位置 | 内容 |
|---|---|
| `ll_antilag2.h/.cpp` | 新增 `AntiLag2Self::RegisterSwapchain()`：把 `{&dx12Context, true}` 以 `IID_IFfxAntiLag2Data` 写进 swapchain 私有数据 |
| `dx11_with_dx12_sc.cpp` | FG present 之前 `RegisterSwapchain(_fgSwapChain)`（FI 包装器会把 `SetPrivateData` 转发到内部真 swapchain） |
| `ll_antilag2.cpp` | `Stop()` 先把私有数据改成 `enabled=false` 再释放 context，避免 presenter 线程打到野指针 |
| `ll_antilag2.cpp` | 每帧调用改成**直调** `UpdateAntiLagState(nullptr)`，保留原始 HRESULT：`S_OK` = 驱动真的压了，`S_FALSE` = 驱动认为没东西可压；同时打印设置状态的返回值 |

日志新增三行判读：

```
[I] AntiLag 2.0 DX12 state set to enabled: 0            ← 状态设置被驱动接受
[I] AntiLag 2.0 DX12 handed to the frame generation swapchain, it now marks generated frames
[I] AntiLag 2.0 DX12 held 3.40 ms per frame on average, over 240 frames, 240 delayed / 0 no pacing
                                                                  ↑ 这一对数才是真正的结论
```

### 独立验证手段（不用看我们的日志）

驱动自带 Anti-Lag 2 延迟监视器：游戏里按 **Alt+Shift+L** 循环显示

- 暗灰 = `Update()` 根本没被调用（集成错误）
- 白/绿两个数字 = 延迟 ms / 延迟帧数；绿色 **1.0~2.0** 才算 AL2 真的生效，**>3** 说明集成有问题
- 按住 **右 Ctrl** 可临时旁路 AL2，绿值回到 3~5 就是原生延迟，对比即知有没有收益

## 第五轮：补上私有数据后，AL2 第一次真的压住了 CPU（2026-12-08 15:36 日志）

用户报"似乎没被调用"，但日志讲的是另一个故事：

```
15:34:13  AntiLag 2.0 DX12 handed to the frame generation swapchain, it now marks generated frames
15:34:13  AntiLag 2.0 DX12 state set to enabled: 0
15:35:20  held 0.07 ms / 220 frames, 220 delayed / 0 no pacing      ← DynRes 3072x1728
15:35:21  [GenshinFsr2] render resized 3072x1728->3840x2160          ← 动态分辨率推到原生 4K
15:35:24  held 2.50 ms / 163 frames, 163 delayed / 0 no pacing       ← ✅ 驱动真的压住了
15:35:28  render resized 3840x2160->3072x1728
15:35:30  held 0.12 ms / 221 frames, 221 delayed / 0 no pacing       ← 又回到调用开销
```

三个结论：

1. **`delayed / no pacing` 全窗口都是 217:0 这种全 delayed**，即每帧 `UpdateAntiLagState(nullptr)`
   都返回 S_OK 而不是 S_FALSE —— 驱动走的是"插入延迟"这条路，不是"没东西可压"。
2. **`held 2.50 ms` 出现在 render 分辨率跳到 3840×2160、presents 从 220 掉到 163/2s 的那一窗**，
   也就是 GPU 真正成为瓶颈的 2 秒。AL2 的机制就是这样：GPU 不是瓶颈时它本来就不该压。
3. 其余窗口的 0.04 ms 是**游戏的动态分辨率在起作用**：DynRes 把 render 压到 3072×1728 把帧率
   顶回预算内，GPU 永远不是 limiter，驱动于是每次都"不用压"。

换句话说：私有数据那一步补对了（驱动必须知道两张 present 里哪张是插值帧，才敢算真实帧节拍），
现在只差一个**持续**的 GPU 瓶颈场景来观察。

### 判读修正

之前把"driver 监视器暗灰 = Update 没被调用"当成结论，这条在 AL2 里其实有两层：
暗灰也可能是驱动在那一刻没有 pacing 信息可算（DynRes 让 GPU 不饱和时就是这种状态）。
真正的判据是日志里的 `delayed / no pacing` 比值 + `held` 的绝对值，两者现在都指向"已生效"。

## 第六轮：跟错了一份 amdxc64（2026-12-08 15:46）

用户按 `Alt+Shift+L`：**只看到一个暗黄色帧数，没有白/绿两个延迟数字**。按 AMD 文档这正是
"`Update()` 没被调用"的表现 —— 但日志同时说每帧都调了、还全是 S_OK。两个矛盾的事实放在一起，
只有一种解释：**我们调的那个对象不在这台设备的驱动里**。

本轮诊断行给出了答案：

```
AntiLag 2.0 DX12 interface object lives in amdxc64.dll, amdxc64.dll is C:\WINDOWS\SYSTEM32\amdxc64.dll
```

再看两份文件的大小：

| 路径 | 大小 |
|---|---|
| `C:\Windows\System32\amdxc64.dll` | **140,752 字节** — 转发壳 |
| `...\DriverStore\FileRepository\u0206168...\B026806\amdxc64.dll` | **143,681,296 字节** — 真驱动 |

这台机器有两块 AMD GPU（9070 XT + 核显），各自一个驱动包。`AMD::AntiLag2DX12::Initialize` 用的是
`GetModuleHandleA("amdxc64.dll")`，拿到的是**先加载的那份 System32 壳**，从壳里创建出来的
`IAmdExtAntiLagApi` 不属于这块设备 —— 于是状态设置返回 S_OK、每帧 Update 返回 S_OK，
驱动那边一次都没收到。本仓库 `Amdxc64_Hooks.cpp` 早就写明了这件事：

```cpp
// A device only works with the extension of its own driver, which is loaded by d3d12 from its driver package
```

flip meter 因此走 `CreateFlipMeter` → `CreateInterfaceOf`（按设备 LUID 找驱动包的 amdxc64）。
AL2 之前一直没走这条路。

### 第五轮的更正

`held 2.50 ms` 那一窗紧跟在 `render resized 3072x1728->3840x2160` 之后，**更可能是改分辨率时
队列/交换链停顿**，不是驱动压的。真正的证据是驱动监视器：没有白/绿延迟数字 = AL2 没生效。

### 本轮改动

| 位置 | 内容 |
|---|---|
| `Amdxc64_Hooks.h/.cpp` | 新增 `CreateInterfaceForDevice()`，暴露按设备解析的 `AmdExtD3DCreateInterface` |
| `ll_antilag2.cpp` | `startDx12` 不再调 `AMD::AntiLag2DX12::Initialize`，改为用设备自己驱动包的导出创建 `IAmdExtAntiLagApi`，并补上 SDK 初始化后那次 `eMode = 2`（禁用）状态调用 |
| `ll_antilag2.cpp` | 诊断行改为打印 API 对象 vtable 所属模块的**完整路径**，一眼能看出 System32 壳还是 DriverStore 真驱动 |

判读：下一份日志里

```
AntiLag 2.0 DX12 interface object lives in C:\WINDOWS\System32\DriverStore\...\B026806\amdxc64.dll   ← 对了
AntiLag 2.0 DX12 interface object lives in C:\WINDOWS\SYSTEM32\amdxc64.dll                          ← 还是壳
```

## 第七轮：换成真驱动包后仍然 0，用 AL2 自己的限帧器做二值判据（15:53）

上一版部署后（15:48 日志）：

```
AntiLag 2.0 DX12 interface object lives in ...\DriverStore\...\B026806\amdxc64.dll   ← 已经是真驱动
AntiLag 2.0 DX12 state set to enabled: 0, limiter 0
held 0.03~0.04 ms，全窗口 delayed / 0 no pacing
```

对象确实换成设备自己驱动包里的了，`held` 依旧 0。用户同时反馈：上一版监视器有三个数字（但没有绿色），
这一版只剩一个暗黄帧数 —— 比之前更"安静"。

推测：之前那份 140 KB 的壳虽然什么都不做，但它让驱动在自己的会话里看到过有人调 `Update`，
于是监视器给白/灰数值；现在走真驱动包，驱动判定这个进程没有有效会话，连数值都不给了。
这只是推测，不能再拿监视器当唯一判据。

### 二值判据：AL2 的限帧器

`Update(ctx, enabled, maxFPS)` 的 `maxFPS` 是 Anti-Lag 2 自带的帧率限制器，由驱动在同一套机制里执行。
于是加 `Inputs.GenshinAntiLag2MaxFps`（默认 0 关闭），运行时写进状态调用：

- 帧数真的被卡到设定值 → 这个进程的 AL2 状态**确实到了驱动**，问题只剩"什么时候压"；
- 帧数毫无变化 → 驱动**完全没受理**，问题在 Adrenalin/驱动包一侧，不是这个 hook 的锅。

测试值取 **45**（刻意的怪数字，一眼能认出来）。

| 项目 | 值 |
|---|---|
| `GenshinAntiLag2` | true |
| `GenshinAntiLag2Mode` | 2 |
| `GenshinAntiLag2MaxFps` | 45（测完改回 0） |

## 第八轮：限帧器实证 —— 通路完全打通，held 0.04 是"没有排队可减"（15:56）

15:53 那次带 `GenshinAntiLag2MaxFps = 45` 的日志：

```
15:53:51  held 18.74 ms / 78 frames
15:53:53  held 20.82 ms / 86 frames    1/45 = 22.2 ms
15:53:57  held 21.37 ms / 91 frames
```

`held` 就是 `UpdateAntiLagState(nullptr)` 内部的睡眠时间，用户 OSD 上原始帧也被压到 45。这说明：

- 状态调用真的到了设备自己驱动包里的那份 amdxc64（不是转发壳）；
- 私有数据、帧类型标记、每帧调用链全都正确；
- 之前几轮"驱动没受理"的推断全部作废。

### 那 maxFPS = 0 时为什么是 0.04 ms

驱动有两条独立的计算：

| 功能 | 依赖的信息 | 在本 port 的表现 |
|---|---|---|
| 限帧器 | 只看 present 节拍 | 正常工作（22 ms） |
| 延迟插入 | app 相对 GPU 的领先量 | ≈ 0，因为 FG 的 presenter 已经把 app 线程节流 |

FSR FG 的 presenter 线程会 block 渲染线程，app 每帧都在等 present，CPU 从来没有领先 GPU，
于是"要等多久"算出来就是 0。加上出屏 swapchain 只有 2 个 buffer（日志 `2 buffers, swap effect 4`），
队列本来就浅，AL2 没有可压缩的空间。这不是集成失败，是这条链路本来就不产生排队延迟。

### 本轮诊断

日志尾部加 `app X ms/frame`（两次 Update 的间隔），与 held 并排：

| app ms/frame | held | 含义 |
|---|---|---|
| ≈ 1/帧率上限 | 0.04 | CPU 已被 present 节流，无排队，AL2 无收益 |
| 明显小于帧时间 | 1~4 | 有排队，AL2 正在压 |

`GenshinAntiLag2MaxFps` 已改回 0。部署 28521952 字节 / 15:56 / 签名 Valid。

## 第九轮：关 FG 的第一次测量无效，补上 present 耗时（16:02）

16:00 关掉 FG 后跑了约 3 分钟：

```
app 8.32 ~ 9.64 ms/frame      ← 1/120 = 8.33，正好钉在 GenshinFpsUnlockTarget=120 上
held 0.03 ~ 0.04 ms
```

帧率上限 120 与 GPU 能力之间没有余量差，CPU/GPU 一起被上限钉住，队列恒空，测不出东西。
`render resized` 出现 0 次，动态分辨率也没在动，3840x2160 原生跑 117 fps 说明画质设置很轻。

### 新增诊断：present 耗时

最后一个未验证的假设是"驱动把 delay 插在 present 里而不是 Update 里"。现在在
`Dx11wDx12SC::Present` 里只对 `antiLag2Now` 计时（不影响 XeFG 路径），日志变成：

```
held X ms per frame ... , app Y ms/frame, present Z ms, limiter N
```

三个数字的关系就是完整答案：

| app | present | held | 读法 |
|---|---|---|---|
| 20+ ms | 0.2 | 0.04 | 驱动完全没压，且 delay 也不在 present 里 → 这条链路对驱动不透明 |
| 20+ ms | 1~4 | 0.04 | delay 在 present 里 |
| 20+ ms | 0.2 | 1~4 | delay 在 Update 里（SDK 设计的位置） |
| ~8.3 ms | — | 0.04 | 撞帧率上限，无效数据 |

部署 28522976 字节 / 16:02 / 签名 Valid。

## 第十轮：接入 Low Latency 框架，按显卡自动选后端（16:22）

之前的 `AntiLag2Self` 是 AMD 专用：它直接 `CreateInterfaceForDevice` → `IAmdExtAntiLagApi`，
NVIDIA / Intel 的机器上一行都不跑。这轮改成走 OptiScaler 自己的 Low Latency 框架。

### 框架本来就支持，缺的只是 input

读 `input_common.cpp` 后确认三件事：

1. `default_output(api)` 已经是按厂商选的：AMD → AntiLag2、Intel(DX12) → XeLL、
   NVIDIA（有 nvapi）→ Reflex、都没有 → LatencyFlex。**跨显卡能力框架里已经写好**。
2. `LowLatencyInput::OptiScaler` 这个"自驱 input"枚举早就存在，只是原先只喂给 DLSSG。
3. `InputCommon::fg_frame_type()` 就是给 FSR-FG 用的插值帧上报，而且
   `FlipMeterSwapChain.cpp:801` 每张 present 前已经在调。

也就是说：只要有一个 input 告诉框架帧边界，output 就会自己起来，帧类型也有现成的路。
之前框架在 Genshin 里 Active input/output 都是 None，只因为 `avaliableInputs.count() == 0`
（input_common.cpp:378 直接 return）。

### 三处改动

| 文件 | 改动 |
|---|---|
| `dx11_with_dx12_sc.cpp` | 新增 `selfDrivenLowLatencyInput` 常量（caller = OptiScaler，localContext = false），Present 末尾 `InputCommon::set_sleep_mode` 一次 + 每帧 `InputCommon::sleep` |
| `ll_antilag2.cpp` (`AntiLag2::init`) | 不再用 `AMD::AntiLag2DX12::Initialize`（GetModuleHandleA 拿到的是转发壳），改成 `Amdxc64Hooks::CreateInterfaceForDevice` |
| `Config.h/.cpp` | 新增 `Inputs.GenshinLowLatencySelfDriven`（默认 true），true 时走框架、false 回退到原来的 AntiLag2Self |

`GenshinAntiLag2` 保留为总开关，`GenshinAntiLag2MaxFps` 变成框架 output 的限帧值。
`LowLatencyOutput` 从 3（硬编码 AntiLag 2）改成 1（Auto），否则 NVIDIA 用户会被顶到 AL2 上。

### 验证点

菜单 Low Latency 一栏应该从 `Active input: None / Active output: None` 变成：

```
Active input: OptiScaler        Active output: FSR Anti-Lag 2.0   (AMD)
                                Active output: Reflex            (NVIDIA)
                                Active output: XeLL              (Intel)
```

日志对应：

```
Low latency input: OptiScaler
FSR Anti-Lag 2.0 DX12 initialized, interface from the device's own driver package
```

部署 28523488 字节 / 16:22 / 签名 Valid。

## 第十一轮：按外部审阅意见重构 —— 统一观测、私有数据接入框架、降级门控（16:40）

外部审阅提了 5 组意见，逐条落地：

1. **观测**：新增 `Al2Diag`（`ll_antilag2.cpp` 顶部），两条路径共用。`al2_sleep()` 计时 `Update`、
   统计 `S_OK`/`S_FALSE`、记录 app 帧间隔；`Dx11wDx12SC::Present` 计时后送入同一模块。每 2 秒一条，
   标签区分 `DX12 (framework)` / `DX12 (self)` / `DX11 (self)`。
2. **帧类型**：不在 `Present`（app 线程）里调 `SetFrameGenFrameType`，改为给框架的 `AntiLag2` 加
   `attach_swapchain()`，把 `{&dx12_ctx, true}` 写进 FFX FI swapchain 私有数据，让 FFX presenter 线程自己标。
   `LowLatencyTech` 新增 `attach_swapchain/detach_swapchain` 虚函数（默认空），`InputCommon::attach_swapchain()` 转发。
3. **生命周期**：`AntiLag2::dx12_ctx` 改静态存储（地址恒定，presenter 线程永不读到野指针）；
   `deinit()` 第一步写 `enabled=false`；换 swapchain 时先关旧的再挂新的。
4. **降级**：output 落到 `LatencyFlex`（纯 CPU 计时）时自驱动直接放弃 + WARN，不再假装在压。
5. **小项**：`sleepModeSet` 改为按设备指针；`CreateInterfaceOf` 三条回落路径各打 WARN；两条路径在 Present 里互斥。

部署 28524000 字节 / 16:38 / 签名 Valid。待做：直连路径（selfDriven=false）+ FG 的对照实验、mode 1 对照、GPU 瓶颈实测。

## 第十二轮：框架路径接上私有数据后，监视器首次出现绿值（16:41）

第一轮（`GenshinLowLatencySelfDriven = true`，即框架路径）实测：

```
16:39:45  Low latency input: OptiScaler
16:39:45  FSR Anti-Lag 2.0 DX12 initialized, interface from the device's own driver package
16:39:45  LowLatency algo: AntiLag2
16:39:45  AntiLag 2.0 swapchain AA15CAA1D0: 3840x2160, 2 buffers, swap effect 4, flags 2
16:39:45  AntiLag 2.0 private data set on AA15CAA1D0, read back 0 (ours), context 7FF85C863468
```

`flags 2` = `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING`，`swap effect 4` = `FLIP_DISCARD`，2 buffer，
正是 AL2 要求的出屏形态；private data `read back 0 (ours)` 说明驱动侧读回的确实是我们的 context。

55 个采样窗口全部一致：

```
held 0.03 ~ 0.05 ms,  256~276 frames,  256 delayed / 0 no pacing,  app 7.3 ~ 8.4 ms/frame,  present 0.45 ~ 0.72 ms
```

**关键变化：`Alt+Shift+L` 从「一个暗黄帧数」变成三个数字，且延迟值 1.27 frames 是绿色。**

三数含义：fps / 延迟 ms / 延迟帧数。绿值 1.0~2.0 = 驱动在正常算并按目标 pacing。

### 结论

| 证据 | 说明 |
|---|---|
| 绿值 1.27 frames | 驱动现在能算出「帧内延迟」的度量 —— 之前只有一个数字，就是因为缺 `IID_IFfxAntiLag2Data` 这路信息，算不出来 |
| 55/55 窗口 S_OK `0 no pacing` | 驱动每帧都在「已插入延迟」这条路上，不是拒绝受理 |
| `held 0.04` | 插入量就是 0：app 7.3 ms、present 0.45 ms，说明 CPU 从未领先 GPU，队列本来就是空的 |

也就是说：**集成正确，且当前链路已经没有可压缩的排队。** held≈0 是「无事可做」，不是「没有生效」——
监视器那个绿值 1.27 本身就是它给出的度量，1.27 帧已接近 FSR-FG 下可实现的下限。

### 与 §第九轮的差别

第九轮 framework 路径没有任何观测，只能猜；现在两条路径共用 `Al2Diag`，framework 路径有了 held /
S_OK 计数 / app / present 四个数，加上监视器，判据齐了。

### 仍待做

1. GPU 瓶颈场景（渲染精度 1.5，FG 开）确认：`present` 涨到 1 ms 以上时 `held` 是否跟着涨、绿值是否仍在 1~2。
2. 对照：`GenshinLowLatencySelfDriven = false` 再跑一次，比较 self 路径的 held（现在 self 路径监视器应当也是三个数，
   因为 `AntiLag2Self` 同样写私有数据）。

## 第十三轮：FG 开时监视器数值是坏的，根因是 present 没有被驱动 pace（16:51）

用户澄清：上一轮的绿值截图是 **FG 关** 的状态；**FG 开**时监视器是 `999 / 200 / 1.50`（灰，无绿）。
所以第十二轮「私有数据接上就生效」只覆盖了非 FG 路径。

### 三个数字互相矛盾，说明是坏数据

| 读数 | 折算 | 与日志对照（app 7.3~8.5 ms，118~136 fps） |
|---|---|---|
| 999 fps | 1 ms/帧 | 不可能 |
| 200 ms | 5 fps | 不可能 |
| 1.50 frames | 133 ms/帧 | 不可能 |

三者互不自洽 ⇒ 驱动在 FG 模式下算不出有效值，不是「被锁在 999」。

### 根因链（日志证据）

1. `SetFlipMeterConfig Flip meter requested mode: 2, applied mode: 0` —— FG 开时 FSR 请求 meter 走
   mode 2，但第一阶段的优雅降级只放行 mode 0（宁可让 FFX 自己 sleep，也不让 meter 挂在包装 swapchain
   上假装 pacing）。
2. 出屏 swapchain `flags 2` = `ALLOW_TEARING`，FFX 的 `presentToSwapChain` 在非 vsync 时用
   `uSyncInterval = 0` → Present 立即返回。
3. 于是 FG 的两张 present（real + interpolated）背靠背发出，驱动看到的节拍是成对突发，
   fps 估计撞上限（999）、延迟估计失真 ⇒ 没有可信的「真实帧节拍」 ⇒ AL2 算不出该等多久，held = 0。

### 不是私有数据的问题

`FrameInterpolationSwapchainDX12.cpp` 的 `presentToSwapChain()` 从 `presenter->swapChain` 读
`IID_IFfxAntiLag2Data`，命中且 enabled 时每张 present 前调 `SetFrameGenFrameType`；我们的写入
`read back 0 (ours)` 已确认命中。这一环是对的。

### 本轮改动：把 present 的 pace 状态打出来

`Al2Diag::Present()` 现在接收 `syncInterval` 与 `flags`，日志尾部追加：

```
..., app 7.33 ms/frame, present 0.45 ms, 273 presents (273 unsynced / 273 tearing)
                                                        ↑ 全部 unsynced + tearing = 驱动没有 pace
```

判据：`unsynced == presents && tearing == presents` ⇒ 每张 present 都没被驱动 pace，与上面的推断一致；
若 unsynced 明显小于 presents，则推断错误，需另找原因。

部署 28524000 字节 / 16:51 / SHA256 前缀 b4f2d981 / 签名 Valid（与构建产物哈希一致）。

### 下一步的两个选项

1. **游戏内开垂直同步**（或关掉 tearing 路径）：若监视器数值恢复合理且出现绿值，因果确认。
2. **放开 flip meter 的真实 pacing**（让 `applied mode` 变成 2）：这是第一阶段为了 FG 能跑才压下去的，
   若要 AL2 有可信节拍可能绕不开它，需要改代码并重新验证 FG 是否还能正常出帧。

## 第十四轮：走方案 2 —— 放开真实 flip meter pacing，并把驱动答复原样放行（16:58）

### 垂直同步实验的结论

用户开垂直同步后：presents 的 `unsynced` 从 215~257 变成 **0**（确实走了 syncInterval 1），
但 `held` 依旧 0.04~0.08 ms，监视器数值依旧坏（999/200/1.50）。所以**「present 没被 pace」
不是唯一原因**，垂直同步这条只排除了一个因素，不能改变结论。

日志对照（16:54:49–16:55:07）：

```
0 unsynced / 0 tearing    held 0.04    app 9.39    present 1.26     ← 垂直同步开
215~257 unsynced / 0     held 0.04~0.08             ← 垂直同步关
```

### 方案 2 的实现

`DisableFlipMetering` 之前一直是 true，`SetFlipMeterConfig` 因此把 FSR 请求的 mode 2 压成 0 —— 也就是
**meter 从头到尾没被真正启用过**。这轮反过来：

| 项 | 值 | 作用 |
|---|---|---|
| `DisableFlipMetering` | false | 不再把 mode 压成 0 |
| `GenshinFlipMeterMode` | 2 | 强制 Adaptive（DirectCapture pacer，需要 target QPC） |
| `GenshinFlipMeterFeed` | true | 由我们按 PLL 算出 `targetQpc / frameTimeNs / framesLeft` 喂给 meter |
| `GenshinFlipMeterTrustDriver` | true（新增） | **不再**把答复改成 `NoPacingInfo + E_FAIL`，驱动的 status 原样放行 |
| `GenshinFgDiag` | true | 前 100 次 present 逐条打印 presentId/targetQpc/framesLeft/status |

代码改动（`Amdxc64_Hooks.cpp` 的 `hkFlipMeterPresent`）：`inert` 分支拆成两条 —— 默认仍按老路掩码
（保证原行为不变），只有 `GenshinFlipMeterTrustDriver = true` 时才放行，并每 600 次打一条：

```
Flip meter left to the driver: status 0, result 0, flags 0, target <qpc>, frames left 1
```

### 判据

| 日志 | 含义 | 下一步 |
|---|---|---|
| `applied mode: 2` + `status 0` + `held` 上升 | 驱动真在 hold flip | AL2 有了可信节拍，继续看监视器/延迟 |
| `applied mode: 2` + `status 7/8` | 驱动明确拒绝（meter 挂在包装 swapchain 上） | 需要把 meter 换到真出屏 swapchain，改动更大 |
| 观感回到 60、presents 成对同 vblank | 驱动答 Ok 但不 hold | 立即回退（`DisableFlipMetering = true`） |

部署 28527072 字节 / 16:58 / 签名 Valid。

## 风险与回退

- 关掉：`GenshinAntiLag2 = false`（不用重新编译）
- 与游戏自身 60/120 上限叠加：如果观感变成卡顿或帧数掉到上限以下，说明驱动的延迟和
  引擎自己的等待重复了，关掉即可
- 没有新增 DLL 加载（`GetModuleHandleA("amdxx64.dll")`，游戏本来就在用），
  也不改任何游戏代码，签名照旧走 `build_sign_deploy.py`
