# 原神（DX11）经 OptiScaler 包装 + FSR FG 时，AMD Anti-Lag 2 监视器 FPS 恒为 999

写给外部审阅者。全部结论都来自实机日志，日志原文在本目录 `OptiScaler.log`（游戏目录同名文件）。
需要的是判断：**还缺哪一环，或者这条路根本走不通。**

---

## 1. 架构（决定了后面所有诡异现象）

```
Genshin.exe (D3D11)
  └─ Dx11wDx12SC            ← OptiScaler 实现的 IDXGISwapChain4 壳（dbghelp.dll 注入）
       ├─ real11            ← 真实的 D3D11 交换链
       └─ fg12              ← DX12 交换链，3854x2160, 2 buffers, FLIP_DISCARD, flags=2 (ALLOW_TEARING)
            └─ 被 FFX 的 FrameInterpolationSwapchainDX12 代理（EF46E08460）
```

- 游戏从不调用任何低延迟 API（无 Reflex / 无 Anti-Lag / 无 XeLL）。
- AL2 由我们代为驱动：`IAmdExtAntiLagApi::UpdateAntiLagState(nullptr)` 每帧一次 + 把
  `{IAmdExtAntiLagApi*, true}` 写进 FFX FG 交换链的私有数据（`IID_IFfxAntiLag2Data`），由 FFX 自己在每张 present 前
  调 `SetFrameGenFrameType`。
- AL2 接口来自**设备自己驱动包**里的 `amdxc64.dll`（`DriverStore\...\B026806`，143MB 真驱动），
  不是 System32 的 140KB 转发壳。日志：`interface from the device's own driver package`。
- 显卡 RX 9070 XT，双 GPU 笔记本（另一块是核显），显示器 200Hz 左右。

---

## 2. 现象

`Alt+Shift+L` 的 AMD 监视器三个数字：

| 字段 | FG 关 | FG 开 |
| --- | --- | --- |
| FPS | 正常（~100+） | **999**（哨兵值，用户确认第一个数就是 FPS） |
| 延迟 ms | 正常 | 200 |
| 延迟 frames | **1.27（绿色，1.0~2.0 生效区间）** | 1.50 |

也就是说：**FG 关时 AL2 完全正常（绿色 1.27 frames）；一开 FG，FPS 字段变成 999。**
`1.50 frames` 其实也落在绿色区间，但 FPS=999 说明驱动没有可用于计算帧率/延迟的翻转节拍。

同时（主观）：metering 开着时画面节奏不对，必须勾上 `Disable HW Flip Metering` 才顺畅。

---

## 3. 我们的日志能证明的事实

### 3.1 AL2 通路本身是通的

```
Al2Diag::Frame AntiLag 2.0 DX12 (framework) held 0.04 ms per frame on average,
    over 200 frames, 200 delayed / 0 no pacing, app 10.24 ms/frame, present 0.70 ms,
    200 presents (200 unsynced / 0 tearing)
```

- `UpdateAntiLagState` 每次返回 **S_OK**（= 驱动认为它插入了延迟），100 % 命中，0 次 S_FALSE。
- `app 10.2 ms / present 0.7 ms`：GPU 侧每帧 10.2 ms，CPU 侧提交只花 0.7 ms，**CPU 不领先 GPU**。
- `held 0.04 ms`：AL2 实际只延迟了 40 µs。我们判断这是「没有排队可压」而不是「没生效」，
  依据是 FG 关时监视器给出绿色 1.27 frames（此时同一条 AL2 通路）。

### 3.2 flip meter 配置确实成功

```
SetFlipMeterConfig Flip meter requested mode: 2, applied mode: 2, generated frames: 1,
    flags: 5, pacer: 0, status: 0, result: 0
```

按 `AmdExtFlipMeter.h`（从 FFX SDK 逆向）语义：`pacerType` 是**输出**字段（0 = KMD flip timer，
1 = DirectCapture PID pacer），`status 0 = Ok`。所以驱动接受了 mode 2。

### 3.3 每一张 present 驱动都答「已 pace」

```
hkFlipMeterPresent statusOut=0, result=0   ← status 位定义：bit0 = 这张 flip 被 pace 过
FlipMeterPresentCall #1001 presentId=6632 targetQpc=244708121164 targetDelta=62955
    ahead=-20478 frameTimeNs=10660100 framesLeft=1 flags=0 statusIn=11 statusOut=0 result=0
```

`targetDelta≈60k ticks`（QPC 10 MHz ⇒ 6.0 ms/flip），每 app 帧 2 张 present，flips/s ≈ 200，与 `frameTimeNs` 一致。
**矛盾点：驱动逐帧答「已 pace」，但监视器的 FPS 字段仍是 999。**

### 3.4 我们换过 meter 的绑定对象，行为零变化

FFX 请求 meter 时传的是我们自己的包装对象（`WrappedIDXGISwapChain4`，`864C73B420`），
而不是真正提交给 DWM 的内层 DXGI 交换链（`86783969B0`）。我们改成：

1. `WrappedIDXGISwapChain4` 维护 `包装对象 → 真交换链` 注册表；
2. 在 `hkFactoryCreateInterface` 里拿到 FSR 的 meter 之后，用 `CreateFlipMeter(real->GetDevice(), real, ...)`
   在**真交换链**上重建，成功才替换。

```
Flip meter moved from the wrapper 864C73B420 to the swapchain 86783969B0 it presents on
```

结果：`held` / `flips/s` / `avgAheadMs` / `late` 全部与换绑前一致，监视器仍 999。
⇒ **「meter 建在包装对象上」不是 999 的原因。**

---

## 4. 已排除的假设

| 假设 | 排除依据 |
| --- | --- |
| AL2 接口拿错（System32 转发壳，S_OK 空转） | 已改成按设备 LUID 解析驱动包内 amdxc64，日志有 `own driver package` |
| 限帧器/驱动没受理 | 把 AL2 限帧压到 45 fps 时 held 升到 20.8 ms ≈ 1/45，通路成立 |
| FFX 拿不到 AL2 上下文（生成帧类型没喂进去） | `private data set ... read back 0 (ours)`，FFX 的 presenter 线程每帧读并 `SetFrameGenFrameType` |
| `DisableFlipMetering=true` 把 mode 2 压成 0 | 已改 false，日志 `applied mode: 2` |
| swapchain 没 pace（syncInterval 0 / ALLOW_TEARING） | 游戏内开垂直同步使 unsynced presents 从 215~257 变 0，held 仍 0.04，监视器仍 999 |
| meter 建在包装对象上 | 见 3.4，换到真交换链后指标零变化 |

---

## 5. 仍然可疑、需要判断的点

1. **FPS=999 到底由什么算出来？** 如果是「meter 所在 swapchain 的翻转率」，那驱动等于没看到任何 flip；
   但 `Present` 又逐张答 status 0（已 pace）。这两个信号在驱动内部是两套不同的数据吗？
   需要 flip 真正登记到 KMD 的 flip 队列，`Present` 只是「登记意图」吗？
2. **`presentId` 的语义**：FFX 传的是它自己的 present 计数（6132、6133…），而我们这个 port 里
   一张 app present 会变成 2 张 DXGI present（FG），中间还夹着 Dx11wDx12SC 的 interop 拷贝。
   驱动如果要求 `presentId` 与 `IDXGISwapChain::Present` 的实际调用次数一一对应，这里必然对不上。
   `AmdExtFlipMeterPresent_Discontinuity`（bit1）是否应该在这种情况下置位？
3. **`framesLeft` 语义**：结构中写的是「本 app 帧还剩几张 present：生成帧从 `generatedFrames` 递减到真实帧 0」。
   FSR 传的是 1 / 0，和我们理解一致。但 mode 2 的说明是「pace 一张生成帧，其余立即翻」，这与我们观察到的
   `ahead 第一张 ≈ 0、第二张 ≈ +5 ms` 是否吻合？
4. **窗口状态**：`AmdExtFlipMeter.h` 注释说 pacer 只在这个窗口是「全屏、翻到主平面」时可用，
   否则 status 7 (`WindowNotEligible`)。我们从未见到 7，一直是 0；但游戏是**窗口化/无边框**，
   DWM 合成中。是否可能 status 0 在窗口化下是「假 Ok」？
   （下一步打算让用户切独占全屏再测一次。）
5. **2 buffers + ALLOW_TEARING**：这个交换链是 `2 buffers, FLIP_DISCARD, flags 2`。
   DirectCapture pacer 是否需要 ≥3 buffers、或不允许 `ALLOW_TEARING`？
   （ALLOW_TEARING 是我们自己加上的，游戏并没有要；去掉它需要改 DX12 交换链创建，代价不大。）
6. **驱动是否根本不给「包装过的设备」出延迟读数**：AL2 的 latency 估算可能依赖 KMD 侧的
   present 历史（`AmdExtFlipMeter` 只是 pacer），而这个 port 的 present 路径经过了 interop 拷贝 +
   DX11→DX12 两次 present，KMD 看到的时间戳和游戏帧的对应关系已经断了。

---

## 6. 期望的回答

- 上面 5 里哪一条是**必要的**？如果都不必要，请指出我们漏掉的环节。
- 如果结论是「FG 下这套包装架构不可能拿到 AL2 延迟读数」，也请直说，我们会停止在 meter 上投入，
  改为只保留 AL2 的 CPU 侧压缩（FG 关时可验证、FG 开时 held≈0 无害）。

## 7. 当前配置（INI）

```ini
GenshinLowLatencySelfDriven = true    ; 走 OptiScaler 低延迟框架，output 按 vendor 自动选
GenshinAntiLag2 = true
GenshinAntiLag2WithFG = true
GenshinAntiLag2Mode = 2
GenshinAntiLag2MaxFps = 0
GenshinFgDiag = true
GenshinFlipMeterFeed = true           ; 我们自己算 targetQpc 填进 PresentInfo
GenshinFlipMeterTrustDriver = true    ; 驱动 status 原样放行，不掩码成 NoPacingInfo
GenshinFlipMeterMode = 2
GenshinFlipMeterRealSwapchain = true  ; meter 绑到真 DXGI 交换链
```

部署：`dbghelp.dll` 28533216 字节 / 17:09 / `CN=zenless00` / 签名 Valid（反作弊校验签名，不能丢）。

---

## 8. 补充（针对「statusOut=0 可能读反」的质疑）

质疑：如果 bit0 置位才表示已 pace，那 `statusOut=0` 应该读成「没 pace」。

三条证据表明 `statusOut=0` 就是 **Ok（已 pace）**：

1. **头文件自身的一致性**：`AmdExtFlipMeter.h` 写的是「Present returns S_OK **only with bit0**」。
   日志里 `result=0`（S_OK）与 `statusOut=0` 同时出现；若 0 表示 bit0 清零，S_OK 不可能出现。
   另外枚举值是 `0 / 7 / 8 / 10 / 11`：若 status 是原始位掩码，`7` 就等于 bit0+bit1+bit2 全置位
   （「已 pace」且「窗口不合格」且「没有可用 pacing 信息」），语义自相矛盾。
   所以这里的 status 是 amdxc64 **映射后的枚举值**，注释里那三句 bit 描述的是 KMD 写进映射页的原始 dword。
2. **反例可对照**：同一份日志里有 `status 10, result 80004005 (E_FAIL)`（= Retry，metering 没配置），
   此时 S_OK 消失。0 与 10 在 S_OK/E_FAIL 上是分开的，说明 0 属于成功一侧。
3. **行为证据**：早期我们把回答掩码成 `8 / E_FAIL` 时，FSR 会继续用它自己的 CPU sleep（所以观感正常）；
   改成原样放行 `0 / S_OK` 后，FSR 立刻不再自己 sleep（观感变差）。FSR 只在「成功」时停止自己 pace。
   这也解释了我们为什么要加 `GenshinFlipMeterTrustDriver`。

结论：`statusOut=0 = 驱动声称已 pace` 这个读法成立，3.3 的矛盾（答已 pace 但 FPS=999）是**真实存在**的，
不是解读错误。要解释它，需要下面的实验数据。

## 9. 已加入的观测（本轮构建 17:24）

`SetFrameGenFrameType` 在 SDK 里就是 `UpdateAntiLagState(&APIData_v2{flags.signalFgFrameType, isInterpolatedFrame})`，
所以我们在 `IAmdExtAntiLagApi::UpdateAntiLagState` 的 vtable 槽上挂了 detour，逐次打时间戳：

```
[Al2Marker] call 1234 type real gap 6.021 ms
[Al2Marker] call 1235 type generated gap 5.987 ms
[Al2Marker] real 120 generated 120 gap avg 6.004 ms min 5.812 max 6.401 under 1 ms 0 real twice 0 generated twice 0
```

- `type real / generated`：这张标记的真实帧还是插值帧
- `gap`：与上一次标记的间隔（QPC）
- 每 2 秒一条汇总，含 `under 1 ms`（挤在一起的对数，正是「帧率被 clamp 到 999」最可能的来源）、
  `real twice`（某个 app 帧没有生成帧）、`generated twice`（多插了一帧）

## 10. 建议的实验矩阵（只改 ini / 菜单，不用重编）

`GenshinAntiLag2WithFG=false` 关掉整条 AL2（含私有数据标记），
菜单里的 `Disable HW Flip Metering` 勾上 = meter 关。

| 格 | FG | 标记 | meter | ini / 操作 | 看什么 |
| --- | --- | --- | --- | --- | --- |
| A | 开 | 关 | 关 | `GenshinAntiLag2WithFG=false` + 勾 Disable HW Flip Metering | FPS 是否恢复正常（哪怕是 2 倍） |
| B | 开 | 开 | 关 | 只勾 Disable HW Flip Metering | 标记单独是否导致 999 |
| C | 开 | 开 | mode 2 | 当前状态 | 999 + `[Al2Marker]` 序列 |
| D | 开 | 关 | mode 2 | `GenshinAntiLag2WithFG=false`，不勾 | meter 单独是否导致 999 |

若 A 格就恢复，则 flip meter 对这个目标不必要，可直接停手；若四格全 999，才说明是 FG 本身的问题。

---

## 11. 按审阅意见修正：独立的标记开关 + detour 重写（17:31 构建）

审阅指出两处必须先修：**A/D 格没有把「标记」单独隔离出来**（`GenshinAntiLag2WithFG=false` 连每帧 `Update` 也一起停了，
此时 FPS 变成什么都无法归因），以及 **detour 本身有观测缺陷**（分不清调用类型、逐条同步写日志、缺 Update 与标记的归属）。
第 11.1~11.3 是改动，第 11.4 是替换第 10 节的矩阵。

### 11.1 新开关 `Inputs.GenshinAntiLag2FgTagging`（默认 true）

FFX 的 presenter 每次 present 前做的判断只有一句（`FrameInterpolationSwapchainDX12.cpp:400`）：

```cpp
if (SUCCEEDED(presenter->swapChain->GetPrivateData(IID_IFfxAntiLag2Data, &size, &data)))
    if (data.enabled)
        AMD::AntiLag2DX12::SetFrameGenFrameType(data.context, isInterpolated);
```

`data.enabled` 是**唯一的**标记开关，`data.context` 与它无关。所以把上下文写进去、只把 `enabled` 置 false，
就得到「Anti-Lag 2 全在、只有标记没有」这一格：每帧 `Update(nullptr)`、meter、`MarkEndOfFrameRendering` 全部照旧。

实现放在 `SetFfxAntiLag2Data()` 这一个出口（`attach_swapchain` 与每帧 `Frame` 都走它）：

```cpp
const bool tagging = enabled && Config::Instance()->GenshinAntiLag2FgTagging.value_or_default();
FfxAntiLag2Data data { context, tagging };
```

日志会明确写出状态，并有回读校验（FSR 的 presenter 读的是同一个键，回读到的才是它真正会看到的）：

```
AntiLag 2.0 private data set on 86783969B0 with frame type tagging off, read back 0 (ours), context EF46E...
```

关掉时 `Frame()` 的那条日志也改成 `handed to the frame generation swapchain without frame type tagging`，
两者不会混淆。

### 11.2 detour 重写

| 审阅意见 | 处理 |
| --- | --- |
| 按参数区分调用类型 | `pData == nullptr` → 每帧 Update；`version 1` → 使能调用（只记一次 mode/max fps/result）；`version 2` 再按 `signalFgFrameType` / `signalEndOfFrameIdx` 分流；其余计入 `other`。三者不再互相污染 |
| 核对虚表槽位 | 已对头文件确认：`class IAmdExtAntiLagApi : public IUnknown { virtual HRESULT UpdateAntiLagState(VOID*) = 0; }`，IUnknown 占 0~2，`UpdateAntiLagState` 是槽 **3**（原实现正确，已加注释写明依据） |
| presenter 线程逐条写日志会扰动 | 逐条只打前 **80** 个标记和**前 20** 个 Update；`gap < 1 ms` 的异常行**最多 40 条**；其余只每 2 秒一条汇总。所有日志都在**释放锁之后**输出 |
| 把 Update 打进同一条时间线 | 每个标记都记 `after update <索引>`、`<N> updates since previous marker`、`<age> ms`（距最近一次 Update 的时间）。汇总给出分布 `markers after 0/1/2/more updates` 与 age 的 avg/min/max，并在首行带 `updates` / `end of frame` 计数 |

槽位还顺带核实了**每帧调用的真实形态**：`AMD::AntiLag2DX12::Update()` 只在 enable/maxFPS 变化时发 v1 结构，
之后每帧都发 `UpdateAntiLagState(nullptr)`（SDK 头 195~212 行）。所以 `nullptr` 就是每帧 Update，
v1 只在状态变化时出现；汇总里的 `enable` 计数若持续增长，说明状态在反复翻转，这本身也是信息。

新增的逐条格式（前 80 条）：

```
[Al2Marker] call 42 type real      gap 6.021 ms after update 21 (1 updates since previous marker, 0.043 ms ago)
[Al2Marker] call 43 type generated gap 5.987 ms after update 21 (0 updates since previous marker, 6.030 ms ago)
```

新增的每 2 秒汇总：

```
[Al2Marker] real 390 generated 390 gap avg 3.004 ms min 0.910 max 6.402 under 1 ms 0 real twice 0 generated twice 0
[Al2Marker] updates 194 end of frame 0 enable 1 other 0 markers after 0/1/2/more updates 194/196/0/0, marker age avg 3.02 ms min 0.04 max 6.03
```

读法：`markers after 0/1/2/more` 里若稳定是 1 个「0 次」+1 个「1 次」，说明 Update 与两张标记严格一一对应；
若出现大量「2 次」，说明某次 Update 之后两张标记才挤到一起，即审阅说的错位。
`marker age` 的 min 若贴近 0、max 接近一帧，说明两张标记分别落在 Update 的两侧。

### 11.3 一个新发现：框架路径从来没发过 `MarkEndOfFrameRendering`

写观测时顺手查了「谁发 EOF 标记」，结果是没有：

- `AntiLag2Self::EndOfFrameRendering()` 只在 `antiLag2Now` 时调用，也就是 `GenshinLowLatencySelfDriven=false`
  那条自驱路径；我们默认走框架路径，`antiLag2Now` 为 false，所以**一次都没发**。
- FFX 的 `FrameInterpolationSwapchainDX12.cpp` 里只有 `SetFrameGenFrameType`，**没有** `MarkEndOfFrameRendering`；
  Cauldron 那边是应用自己在 `device_dx12.cpp:339` 调的，属于调用方责任。

SDK 的注释写的是：`MarkEndOfFrameRendering` 要在渲染线程、主渲染工作量提交后、会生成帧的 Present 之前调用，
`SetFrameGenFrameType` 在 presenter 线程每次 Present 前调用。前者缺席意味着驱动手里只有「哪张是生成帧」，
没有「app 帧的工作什么时候结束」。

这正好落在审阅第 3 点说的「拿不到有效时间基准」上：时间基准最可能就是 EOF 与两张 present 的关系。
所以加了一个独立开关（默认 **false**，避免和本轮矩阵混在一起）：

```
Inputs.GenshinAntiLag2EndOfFrame = false   ; 打开后框架路径也会发 MarkEndOfFrameRendering
```

实现是 `AntiLag2::end_of_frame()`，在 `dx11_with_dx12_sc.cpp` 里紧跟 `AntiLag2Self::EndOfFrameRendering()` 的位置调用，
只在框架路径 + FG 激活时触发。打开后 `[Al2Marker]` 汇总里的 `end of frame` 应当从 0 变成 ≈ app fps，这就是它确实发出去的证据。

### 11.4 观测边界的说明

- `end of frame 0` 不是噪声，而是确认上面那条：框架路径下驱动没有任何 EOF 标记。打开 `GenshinAntiLag2EndOfFrame`
  后这个计数必须涨起来，否则说明调用点没命中。
- `other` 若不为 0，说明还有第三种 v2 调用（如 `signalGetUserInputIdx`），需要再细分。

### 11.5 替换用的矩阵（第 10 节的 A/D 作废）

| 格 | FG | 每帧 Update | 标记 | meter | 操作 | 目的 |
| --- | --- | --- | --- | --- | --- | --- |
| **A'** | 开 | 开 | **关** | 关 | `GenshinAntiLag2FgTagging=false` + 勾 Disable HW Flip Metering | 只去掉标记与 meter，其余全保留 |
| B | 开 | 开 | 开 | 关 | 勾 Disable HW Flip Metering | 标记单独的影响 |
| C | 开 | 开 | 开 | mode 2 | 当前状态 | 基线 999 |
| D' | 开 | 开 | **关** | mode 2 | `GenshinAntiLag2FgTagging=false`，不勾 | meter 单独的影响 |
| E | 开 | 开 | 开 | mode 2 | 再设 `GenshinFlipMeterFeed=false` | 排除我们自己算的 targetQpc |
| F | 开 | 开 | 开 | 关（或 mode 2） | `GenshinAntiLag2EndOfFrame=true` | 补上从未发出的 EOF 标记 |

预期（跑之前写死，避免事后解释）：

- **A' 正常**（FPS 变成约 2×app fps 或至少不再是 999）→ 祸首在标记或 meter，看 B 与 D' 分辨：
  B 仍 999 → 标记；B 正常而 D' 999 → meter。
- **A' 仍 999** → 与标记、meter 都无关，剩下「一帧两张 present」本身，或 FG 下 `Update` 的时机；此时才轮到架构层面。
- **A' 的额外判据**：这一格里 `[Al2Marker] real 0 generated 0`（有 updates 但没标记）必须成立，
  否则说明 `enabled` 没有真正关掉标记，这一格无效。
- **F 的额外判据**：`end of frame` 从 0 变成 ≈ `updates` 的量级。若 F 格 FPS 恢复，则根因是「驱动缺 EOF 时间基准」，
  与标记和 meter 都无关，这也正好对上审阅第 3 点的推断。

### 11.6 本轮部署

`dbghelp.dll` 28548064 字节 / 17:34 / `CN=zenless00` / 游戏目录内验签通过
（备份 `dbghelp.dll.bak-20261208-1734-before-deploy`）。ini 新增两项、其余值未动：

```
GenshinAntiLag2FgTagging = true    ; 关掉只停标记
GenshinAntiLag2EndOfFrame = false  ; 打开补发 EOF 标记
```

---

## 12. 新一轮实测：每 app 帧被发了 3 个标记（2 张 present），其中一对间隔 8 微秒

`[Al2Marker]` 第一次跑起来就抓到东西了，18:00 的日志（24 分钟、13 万 app 帧）：

```
real 131622 generated 262961 gap avg 3.682 ms min 0.000 max 11107.922
under 1 ms 136380  real twice 141  generated twice 131480
```

每 2 秒的增量：`real +209, generated +421, updates +210` —— 也就是

- **每个 app 帧 105 次 Update、2 张 present（FgDiag `flipsPerFrame=2.00`）、3 个标记**；
- `generated` 精确是 `real` 的两倍；
- `under 1 ms 136380`，占全部间隔的 **34.6%**；
- `generated twice 131480` ≈ app 帧数，即**几乎每个 app 帧都出现「连续两个 generated」**。

逐条序列（前 80 条，时间戳来自日志）：

```
16.081145  call 5   generated  gap 47.571 ms  after update 2714
16.081421  call 6   generated  gap  0.278 ms  after update 2714   ← 同一个 Update，挨着
16.081428  call 7   real       gap  0.008 ms  after update 2714   ← 8 微秒
```

`8 微秒` 这个数量级只可能来自**同一次函数调用里的两次连续调用**，不可能是两张真实的 present。

### 12.1 出处：`AntiLag2::set_fg_type()` 的「一次调用发两个标记」

```cpp
const bool afterGenerated = std::exchange(previous_interpolated, interpolated);

if (afterGenerated || interpolated)  SetFrameGenFrameType(&dx12_ctx, true);
if (afterGenerated || !interpolated) SetFrameGenFrameType(&dx12_ctx, false);
```

一次 generated present 调一次 → 发 1 个 `true`；随后一次 real present 调一次 → `afterGenerated` 为真 → 发
`true` + `false` 两个。合计 **G, G, R = 3 个标记对应 2 张 present**，与实测完全一致。

那段注释写的是 `HACK: To make AL2 somewhat work with MFG`：多帧生成时一个 app 帧有 2 张以上生成帧，
它想补一个「生成帧」标记；但在本机 2 倍 FG 下，生成帧只有 1 张，于是每帧多报一个生成帧，
并且多出来的那对间隔只有 8 微秒。

### 12.2 另一个（同样重要的）推论：FFX 那条路一个标记都没发

如果 FFX 通过私有数据也在标记（每帧 1 个 `true` + 1 个 `false`），总数应按 1:1 增长，
`generated / real` 会从 2.0 掉回 1.0 附近。实测精确 2.0，唯一自洽的拆分是
**框架的 `set_fg_type` 贡献 3 个/帧，FFX 贡献 0 个/帧**。

若下一轮 `markers from the frame generation ... generated 0` 成立，则 11.1 那个 `GenshinAntiLag2FgTagging`
开关实际上没有可关的东西——真正起作用的是我们自己的标记。这也是为什么 A' 格必须换成
`GenshinAntiLag2OwnMarker=false`。

### 12.3 本轮改动

1. **`GenshinAntiLag2SingleMarker`（默认 true）**：一次调用只发一个标记，类型就是这张 present 的类型。
   MFG 也不需要补：每个输出帧都会各调一次，3 倍 FG 时自然得到 G,G,R。设 false 即回旧行为。
2. **`GenshinAntiLag2OwnMarker`（默认 true）**：整条自有标记的总闸。关掉后标记只剩 FFX 那条，
   用来区分两条路各自的效果。
3. **来源归因**：`set_fg_type` 里用 `thread_local` 打标，hook 据此分流，汇总多出一行

```
[Al2Marker] markers from this fork real 131622 generated 262961, from the frame generation real 0 generated 0
```

下一轮这一行就是判据：`from the frame generation` 全 0 → FFX 那条路确实没通，问题只在自有标记上。

### 12.4 修正后的矩阵

| 格 | 自有标记 | FFX 标记 | meter | 预期与含义 |
| --- | --- | --- | --- | --- |
| **G1** | 单发 | 开 | 关 | 默认。每个 app 帧 2 个标记、无 8 微秒对；若 999 消失即结案 |
| G2 | 单发 | 开 | mode 2 | 同上 + meter，看 AL2 数值是否也开始给出真数 |
| G3 | **关** | 开 | 关 | 只剩 FFX 标记；若 `from the frame generation` 全 0 → 屏幕上应变成「完全没有标记」 |
| G4 | 单发 | **关** | 关 | 与 G1 等价（若 12.2 的推论成立），验证 `FgTagging` 是否真的是空开关 |

其中 G1 最关键：它只改一件事，就是去掉那 8 微秒的重复标记。若 FPS 从 999 变成真数，
根因就是这个重复标记；若仍是 999，则驱动在这条链上确实没有可用时间基准，
下一步只剩 11.3 的 EOF（G5：`GenshinAntiLag2EndOfFrame=true`）。

### 12.5 部署

`dbghelp.dll` 28550624 字节 / 18:05 / `CN=zenless00` / 游戏目录内验签 Valid
（备份 `dbghelp.dll.bak-20261208-1805-before-deploy`）。ini 增 `GenshinAntiLag2SingleMarker = true`、
`GenshinAntiLag2OwnMarker = true`，其余未动。

---

## 13. 重复标记修掉之后：仍是 999，而且 999 不来自标记

### 13.1 这一轮（18:08~18:10）拿到的三个确定结论

1. **重复标记确实消失了**：`real 6642 / generated 6636`（1:1）、`generated twice 0`、`under 1 ms` 冻结在 1159
   （只在启动最初几秒增长过），每个 app 帧 2 个标记、2 张 present。
2. **FFX 那条路一个标记都没发**：

```
[Al2Marker] markers from this fork real 6642 generated 6636, from the frame generation real 0 generated 0
```

   24 分钟那轮是按 2:1 推断的，这一轮是直接测出来的。结论：`GenshinAntiLag2FgTagging` 是**空开关**，
   `SetPrivateData(IID_IFfxAntiLag2Data, …)` 写进去的东西 FSR 的 presenter 从来没读到（或读到 enabled=false）。

3. **999 与标记无关**：标记从 3 个/帧降到 2 个/帧、8 微秒的重复对清零，999 一点没变。
   `[Al2Marker]` 只能说明「我们喂给驱动的东西现在是规范的」，不能解释读数。

### 13.2 读数为什么不给：驱动把 meter 拒了

```
18:08:09  FSR asked mode 2, we asked 2, driver applied 0
18:08:47  FSR asked mode 2, we asked 2, driver applied 0
18:09:41  FSR asked mode 2, we asked 2, driver applied 2   ← 只有这一次被接受
18:09:53  FSR asked mode 2, we asked 2, driver applied 0
```

`AmdExtFlipMeterConfig` 是 in/out 参数，驱动拒绝时会把 `mode` 改回 0。头文件第 9 行写着条件：

> Only enabled while the window is exclusive fullscreen or covers its whole output (independent flip),
> otherwise SetConfig is called with mode Off.

以及 status 7 的注释：驱动要求窗口是「flipped to the display's main plane」的那个全屏应用（per-source
window state 2），被 DWM 合成的窗口不满足。**无边框窗口即使铺满屏幕也不满足**。

mode 被拒成 0 → 驱动不 pace → 它手里没有 flip 的节拍 → 监视器只能给哨兵值；同时 AMD 的叠加层也
就只剩一行（这一轮用户观察到的「只有一行了」正好和 applied 0 同时出现）。

### 13.3 本轮新增观测（不改行为）

1. **`Flip meter caps`**：第一次拿到 caps 时打一次 `supported modes / max generated frames / status`。
   这是驱动自己声明的能力位，能直接看出它支持哪些模式、以及有没有 `DoNotEnable`。
2. **窗口状态**：`AntiLag 2.0 window: fullscreen {}, client {}x{}, output {}x{}`。
   这是判断「窗口是否满足 meter 条件」的直接依据，无边框和独占全屏在这里会明显不同。
3. **SetConfig 日志改成三段**：`FSR asked / we asked / driver applied`，之前把「我们请求的」当成了
   「驱动实际应用的」，容易误读。
4. **`GenshinFlipMeterLiftWindow`（默认 false）**：往 caps 的 `supportedModes` 里或上 `0x10`。
   头文件说 `0x08` 和 `0x10` 都能解除「必须主平面全屏」的限制，而 `0x08` 是 `DoNotEnable`（FSR 会因此永不
   启用），所以 `0x10` 是唯一可能有用的一位。它是逆向出来的位，效果未验证，所以默认关，只当实验。

### 13.4 下一轮怎么跑（不用重编）

1. 先按默认跑一次，日志里看两行：
   - `AntiLag 2.0 window: fullscreen …` —— 是不是 `fullscreen 1`；
   - `Flip meter: … driver applied …` —— 是不是 2。
2. 如果 `fullscreen 0`（无边框/窗口），把游戏切到**独占全屏**（原神的「全屏」）再跑一次。
   这是头文件写明的唯一充分条件，也是本轮唯一还没试过的边界条件。
3. 若必须留在无边框：设 `GenshinFlipMeterLiftWindow = true`，看 `driver applied` 是否变成 2。
   变成 2 且 999 消失 → 这条路通了；仍是 0 → 驱动这项限制不是 caps 位能解的，meter 在窗口模式下无解。

### 13.5 部署

`dbghelp.dll` 28555744 字节 / 18:13 / `CN=zenless00` / 验签 Valid
（备份 `dbghelp.dll.bak-20261208-1813-before-deploy`）。ini 增 `GenshinFlipMeterLiftWindow = false`。

---

## 14. 全屏那轮无效：meter 是被 ini 关掉的，不是被驱动拒绝的

### 14.1 日志原文（18:17）

```
Flip meter: FSR asked mode 2, we asked 0 (FSRFG.DisableFlipMetering is on), driver applied 0, ...
Flip meter: FSR asked mode 2, we asked 2, driver applied 2, ...        ← 全轮唯一一次
```

Present 侧全部是同一组值：

```
statusIn=11 statusOut=10 result=80004005   ×101
```

`statusOut=10 = Retry`，头文件注释：「Present: metering isn't configured (mode Off)」。驱动不是在拒绝窗口，
它是在说「你自己把 meter 关了」。原因在 `[FSRFG] DisableFlipMetering = true`（ini 第 197 行），
即菜单里那个 `Disable HW Flip Metering` 勾选。我们的钩子里这一条优先于 `GenshinFlipMeterMode`：

```cpp
if (Config::Instance()->FSRFGDisableFlipMetering.value_or_default())
    config.mode = AmdExtFlipMeterMode_Off;   // 盖掉 GenshinFlipMeterMode = 2
```

所以这一轮「切全屏也一样」是必然的：meter 从头到尾没启用，切什么显示模式都不会变。
（前几轮能出现 `we asked 2`，是因为那几次勾选是取消状态。）

### 14.2 `fullscreen 0` 也不能当作「游戏不在独占全屏」

这一行读的是 `dxgiSwapchain->GetFullscreenState()`，而这个交换链是**我们自己在 DX11→DX12 port 里用
CreateSwapChainForHwnd 建出来的**，永远是窗口化的，所以它报 0 与游戏本身是窗口/全屏无关。
换句话说，「切全屏没效果」目前还缺一个能证明窗口状态真的变了的观测。

### 14.3 本轮改动（只加观测，不改行为）

1. **SetConfig 日志带原因**：`we asked 0 (FSRFG.DisableFlipMetering is on)` /
   `we asked 2 (pinned by Inputs.GenshinFlipMeterMode)` / `we asked N (as FSR asked)`。
   以后一眼就能分清「谁压的」。
2. **窗口几何换成真正相关的量**：

```
AntiLag 2.0 window 1234AB: swapchain fullscreen 0, desc windowed 1, client 3840x2160,
window 3840x2160 at 0,0 on a 3840x2160 output, covers output 1, style popup 1 caption 0 topmost 0
```

   - `covers output` = 客户区 ≥ 显示器且窗口左上角不在显示器外，对应头文件里「或覆盖整个输出」那个条件；
   - `style popup / caption / topmost` 用来区分真正的无边框全屏窗口和带标题栏的窗口；
   - `desc windowed` 说明这条交换链本身的创建方式（恒为 1）。

3. **驱动能力已经拿到过**：`supported modes 9C3`，按 `AmdExtFlipMeterCapsBits` 解码是
   bit0 Mode1、bit1 Adaptive、bit6、bit7 FlipTimer、bit8、bit11，**bit3 `DoNotEnable` 没有置位**。
   也就是驱动明确允许启用、且支持 FSR 要的 mode 2，`maxGeneratedFrames 1`（2 倍 FG 正好够）。

### 14.4 下一轮（唯一有效的基线）

- ini 已改为 `[FSRFG] DisableFlipMetering = false`，`GenshinFlipMeterMode = 2` 保持不变；
  菜单里那个勾选不要动（它会覆盖成 true）。
- 预期可能比平时**更不顺**——meter 真开时 FSR 会把节奏交给驱动，这是本轮必须付出的代价。
- 日志里看三行：

| 行 | 含义 |
| --- | --- |
| `we asked 2 (pinned by ...)`, `driver applied 2` | 这次真的问到了，驱动也接了 |
| `AntiLag 2.0 window ... covers output 1` | 窗口铺满输出，满足头文件第二个条件 |
| `statusOut=0` / `statusOut=7` | 0 = 驱动在 pace；7 = 窗口不合格（独立翻转没成立） |

三行合起来只有两种结论：

- `applied 2` + `statusOut 0` + FPS 仍 999 → 窗口这一层彻底排除，问题在「FG 一帧两张 present」本身；
- `applied 2` + `statusOut 7` → 窗口确实不是主平面独立翻转。此时唯一没试过的杠杆是在我们自己的
  DX12 交换链上调 `SetFullscreenState(TRUE)`（需要新增开关，默认关），可以下一步做。

### 14.5 部署

`dbghelp.dll` 28554720 字节 / 18:19 / `CN=zenless00,E=mxy475828150@gmail.com` / 验签 Valid
（备份 `dbghelp.dll.bak-20261208-1819-before-deploy`）。ini 只改 `DisableFlipMetering` 一处 true → false。

---

## 15. 这次 meter 真的开了，仍 999 —— 嫌疑转向我们自己的 fps 读数

### 15.1 本轮（18:25）是迄今最干净的一组

```
Flip meter: FSR asked mode 2, we asked 2 (as FSR asked),      driver applied 2, status 0, result 0
Flip meter: FSR asked mode 0, we asked 2 (pinned by ...),     driver applied 2, status 0, result 0
AntiLag 2.0 window 2616A4: client 3840x2160, window 3840x2160 at 0,0 on a 3840x2160 output,
                           covers output true, style popup true caption false topmost false
Present: statusIn=11 statusOut=0 result=0    ×101
```

三条同时成立：**驱动接受了 mode 2**、**窗口是铺满输出的无边框 popup**、**Present 逐张答 0/S_OK**。
`statusIn=11` 是 FSR 自己把 status 预置成 NotAvailable，不是驱动的回答。

也就是说，「窗口不合格」「驱动拒绝」「标记不规范」这三个方向都已经用数据排除掉了，而 999 完全没变。

### 15.2 999 的来源在 OSD，不在驱动

`menu/menu_common.cpp` 里 fps 的算法只有一句：

```cpp
frameTime = lastFrameTime;          // MenuCommon::Present() 两次调用之间的间隔
frameRate = 1000.0 / frameTime;
```

`999.0` 意味着 `frameTime ≈ 1.001 ms`。而实测输出是 `flips/s ≈ 195`（5.1 ms 一张）。两者差 5 倍，
不可能是同一个节拍。`PresentRateMeter`（真正按 output present 计数的那个类）**只在
`hooks/Vulkan_Hooks.cpp` 里被喂过**，DX12 路径上 `FGOutputPresent()` 从来没被调用，
所以 `ctx.fgOutputFrameTimeMs` 恒为 0，本该覆盖它的那条分支从来没进入过，屏幕上一直是
「overlay 调用间隔」倒数的结果。

这同时解释了为什么 FG 关时数字是准的：那时 `MenuCommon::Present()` 与真实 present 是 1:1。

### 15.3 新增 `[OsdDiag]`（默认开，两秒一行）

```cpp
overlayPresentCalls.fetch_add(1, ...);       // MenuCommon::Present() 里计数

LOG_INFO("[OsdDiag] frame rate {:.1f}, frame time {:.3f} ms, last frame time {:.3f} ms, overlay presents "
         "{} in {:.0f} ms, base {:.3f} ms, fg output {:.3f} ms, fg input {} output {}",
         ...);
```

判定方式很直接：

| 观测 | 结论 |
| --- | --- |
| `overlay presents` ≈ 1000/s 而 `flips/s` ≈ 195 | overlay 被调用了约 5 次/输出帧，fps 读数偏大是**我们自己的计数问题**，与 AL2 无关 |
| `overlay presents` ≈ 195/s 但 `last frame time` ≈ 1.0 ms | 时钟或时间单位有问题（`MillisecondsNow` 的调用点） |
| `fg output` 非 0 | 说明 DX12 也开始走 `PresentRateMeter`，那 999 另有来源 |

### 15.4 如果确认是 OSD 计数问题，修法

把 DX12 的输出节拍也接到 `PresentRateMeter` 上（与 Vulkan 同样做法）：在真正提交给 DWM 的那一次
Present 里调 `MenuCommon::FGOutputPresent()`，并在 FG 激活时 `FGOutputPresents(true)`；
fps 就会变成真实输出帧率（≈195），而不再是 overlay 调用次数的倒数。

### 15.5 部署

`dbghelp.dll` 28557280 字节 / 18:27 / `CN=zenless00,E=mxy475828150@gmail.com` / 验签 Valid
（备份 `dbghelp.dll.bak-20261208-1827-before-deploy`）。ini 未改（`DisableFlipMetering` 仍为 false）。

---

## 16. meter 全程 mode 2 + status 0，而 OSD 内部算出来的 fps 是 110（不是 999）

### 16.1 本轮（18:27~18:30）实测

```
Flip meter: driver applied 2, status 0, result 0        ×全程（含 FSR 自己要求 0 时被钉回 2）
Present:    statusIn=11 statusOut=0 result=0            ×101   ← 逐张被 pace
FgDiag:     flips/s=221 appFps=110 flipsPerFrame=2.00 stepMs=4.72 avgAheadMs=1.61 late=90~134
Al2Diag:    held 0.04 ms, 223 delayed / 0 no pacing, app 9.00 ms, present 0.95 ms
```

**meter 这一层现在是干净地工作的**：mode 2 被接受、每张 present 都被 pace、输出 221 fps（app 110 × 2）。
`held≈0.04` 依旧是「没有排队可压」。

### 16.2 `[OsdDiag]` 揭示的第一件事：OSD 量错了时钟

```
[OsdDiag] frame rate 110.9, frame time 9.015 ms, last frame time 0.000 ms,
          overlay presents 0 in 2003 ms, base 8.984 ms, fg output 0.000 ms, fg input 1 output 1
```

- `frame rate 110.9` = **app 帧率**，而真实输出是 221。OSD 少了整整一倍 —— 因为
  `ctx.fgOutputFrameTimeMs` 恒为 0（`PresentRateMeter` 只在 Vulkan 路径被喂过，DX12 从不调用
  `MenuCommon::FGOutputPresent()`），所以 FG 的输出节拍覆盖分支从不进入，读数退回 app 节拍。
- `overlay presents 0` + `last frame time 0.000` 说明 `MenuCommon::Present()` 在这个路径上一次都没被调用，
  即 `lastFrameTime` 从未被赋值。
- 所以：**OSD 里能算出来的 fps 只有 110 或 1000/0 两种结果，都不是 999。**

### 16.3 截图里的三个数

`999 / 200 / 1.50`，无标签、带描边、各自一个边框格。我们的 overlay 默认类型是 `FullGraph`，
每行都带 `FPS:` / `FT:` 之类的标签，且值用 `%.1f` / `%.2f ms`，**没有任何一处会输出不带单位的 `1.50`**。
`StrFmt("%.2f"`（无单位）在整个 `menu_common.cpp` 里一次都不存在。

`200` 与 `1.50` 恰好落在 FgDiag 的 `flips/s≈200~221` 与 `avgAheadMs≈1.5~1.6` 上，`999` 则对不上任何一项。
因此三种可能：**另一个程序画的 overlay**、**同一条 overlay 的另一条 ctx（frameTime 默认 1.0 → 1000/1.0）**、
或者**驱动/其它工具的读数量**。

### 16.4 本轮加的观测

overlay **画到屏幕上的原始字符串**，每 2 秒一次（`Inputs.GenshinOsdDiag`）：

```
[OsdDiag] row 0 'FPS: 110.9/110.0'
[OsdDiag] row 2 'FT 9.02 ms'
```

- 若日志里出现 `999`，就顺着那一行的构造点定位；
- 若日志里是 `110.9/110.0` 而屏幕仍是 999，则该数字**不是我们画的**，需要确认是哪个 overlay。

### 16.5 部署

`dbghelp.dll` 28558816 字节 / 18:32 / `CN=zenless00` / 验签 Valid
（备份 `dbghelp.dll.bak-20261208-1832-before-deploy`）。ini 未改。

---

## 17. 方向修正：999 是 AMD 自己的叠加层 —— 从提交节奏取证（18:41 构建 28564448）

### 17.1 结论先行

按 `Alt+Shift+L` 切出来的是 **AMD 的 Anti-Lag 显示**。也就是说 999 由 AMD 侧绘制，前几轮在自己
`menu_common.cpp` 的 `frameRate` 里找它，方向是错的：我们画的是 `FPS: 110.9/110.0`，那个 999 从来没经过我们。

于是问题变成：**我们交给 AMD 的节拍是什么样的**。答案在已有日志里。

### 17.2 不用新实验就能拿到的证据

```
[Al2Marker] real 5605 generated 5601 gap avg 6.525 ms min 0.260 max 3897.035 under 1 ms 4783
[Al2Marker] markers from this fork real 5605 generated 5601, from the frame generation real 0 generated 0
[Al2Diag]   held 0.04 ms ... app 9.06 ms/frame, present 0.71 ms, 221 presents
```

- 11206 个 frame type 标记里，**4783 个相邻间隔 < 1 ms（43%）**，最小值 **0.260 ms**；
- 每个 app 帧恰好两个标记（一个 generated、一个 real），它们相隔 0.26 ms，帧与帧之间约 8.9 ms；
- 这与 `app 9.06 ms/frame`、`present 0.71 ms` 完全对得上：**FSR 的一次 Present 里把两张 flip 一起发出去**。

所以同一时刻存在两套节拍：

| 层面 | 间隔 | 换算 |
| --- | --- | --- |
| CPU 侧 present / 标记 | 0.26 ms | 3846 fps |
| 显示侧 flip（驱动 hold 后） | 4.5 ms | 221 fps |

任何**按相邻事件间隔**算帧率的计数器，只要取到那 0.26 ms 就是几千 fps，凡有上限截断的都会显示 **999**。
这与用户观察完全一致：**只有开 FG 才 999，且恒定 999**（每帧都会产生一对）。

### 17.3 本轮改动（观测 + 一个可开关的修法）

1. `Inputs.GenshinFlipMeterPresentPace`（默认 `false`）
   每张 flip 的 meter Present 紧跟在真实 Present 之前，所以在那里等到**它自己的 `targetQpc` − 0.25 ms**，
   就等于把那张 present 推到它该出的时刻；提前 0.25 ms 停手，让驱动仍保留 hold 权。
   这样 present 与标记都落到 app 的节拍上，而不是 0.26 ms 一对。
2. `[FgDiag] FlipMeterSpacing`（每 2 秒，`GenshinFgDiag` 下）
   `calls / gap min-max / under 0.5 ms / under 2 ms / fastest fps / held N avg X ms max Y ms`
   —— `fastest fps` 就是"按最短间隔算，任何计数器会读到多少"。
3. `[AmdModule]`（一次）：进程内 `amd / ati / Radeon / overlay` 模块清单，用来确认那个叠加层是谁画的。

### 17.4 判据

- **轮 A（`false`，本轮部署即此状态）**：`gap min ≈ 0.26 ms`、`under 0.5 ms` 接近调用数的一半、
  `fastest fps` 3000~4000 ⇒ 17.2 的结论成立，999 的来源锁定为"成对提交"。
- **轮 B（`true`）**：`gap min → 约 4 ms`、`held avg ≈ 3~4 ms`；若 **999 消失且 `flips/s` 仍 ≈221**
  ⇒ 修好。若 `flips/s` 掉到 110 或出现卡顿 ⇒ 等待过量，改为只等半个 step。

### 17.5 部署

`dbghelp.dll` **28564448** 字节 / 18:41 / `CN=zenless00` / `signtool verify /pa` → **Successfully verified**
（备份 `dbghelp.dll.bak-20261208-1840-before-deploy`）。ini 未改，新键取默认 `false`。

---

## 18. 节奏修好了，999 没动 ⇒ 它不看 present 间隔；驱动缺的是「帧边界」（18:46 构建 28564448）

### 18.1 上一轮实测：提交节奏确实被改对了

`GenshinFlipMeterPresentPace = true` 后（18:43 日志）：

```
[FgDiag] FlipMeterSpacing 455 calls in 2001 ms, gap min 0.584 ms max 11.120 ms,
         under 0.5 ms 0, under 2 ms 13, fastest 1713 fps, held 253 avg 3.150 ms max 4.476 ms
[FgDiag] FlipMeterSummary flips/s=219 appFps=109 flipsPerFrame=2.00 stepMs=4.42 avgAheadMs=1.78
[Al2Marker] real 6345 generated 6338 gap avg 6.061 ms min 0.312 under 1 ms 325
```

- **455 次调用 / 2 秒 = 227 次每秒 ⇒ 平均间隔 4.4 ms**，和 `flips/s=219` 一致；
- `held 253`（55% 的 flip 被等到）`avg 3.15 ms`，正是把第二张 flip 推到它自己的 target；
- 成对现象基本消失：`under 0.5 ms` 由上一轮 `4783 次` 降到 **0**，`[Al2Marker] under 1 ms` 由 4783 降到 325；
- `flips/s` 仍 219（上一轮 221），**没有掉帧**。

也就是说：CPU 侧 present 与 frame type 标记现在都落在 app 的节拍上（4.4 ms 一张），
**而 999 一点没变**。17.2 的「按 present 间隔算帧率」这个假设，被这组数据推翻。

### 18.2 剩下唯一没有交给驱动的东西：帧边界

顺着 `UpdateAntiLagState` 的三类调用查，发现我们**从来没有发过第三类**：

```
[Al2Marker] updates N end of frame 0 enable 1 other 0 ...      ← end of frame 恒为 0
```

- 该调用的唯一调用点在 `with_dx12/dx11_with_dx12_sc.cpp:528`，那是 **DX11 + DX12 interop** 的交换链路径；
- 当前是 DX12 直连，`AntiLag2::end_of_frame()` **一次都没被调用过**；
- `Config.h` 里 `GenshinAntiLag2EndOfFrame` 默认 `false`，ini 里也是 `false`。

后果写在 `ll_antilag2.cpp:897` 的注释里：驱动**知道哪个 present 是生成的，但不知道 app 帧在哪里结束**，
而帧边界正是它计算帧时间的基准。没有基准的时候，显示器上出现一个固定值（999）是合理的表现，
`Al2Diag held 0.04 ms`（驱动几乎不插入延迟）也是同一个原因。

同时进程里确认了 AMD 侧的叠加层模块在游戏里：`[AmdModule]` 列出了 `amdxc64.dll / amdxx64.dll /
atidxx64.dll / amdcc.dll` 等，其中 **`amdcc.dll`（Catalyst Control / Radeon 叠加层）** 是可疑的绘制方；
它的导入表里没有 dxgi/d3d 静态依赖，符合"读驱动内部状态而不是自己数 present"。

### 18.3 本轮改动

1. `hkFlipMeterPresent` 里，当 `framesLeft == 0`（一个 app 帧的最后一张 flip，也就是游戏自己的帧）
   调用一次 `AntiLag2::end_of_frame()`（受 `GenshinAntiLag2EndOfFrame` 控制）。
   这正是 SDK 要求的顺序：`SetFrameGenFrameType(real)` → `MarkEndOfFrameRendering` → `Present(real)`。
2. ini：`GenshinAntiLag2EndOfFrame = true`（本轮唯一的行为改动）。
   `GenshinFlipMeterPresentPace` 保持 `true`（它没有坏处，且让 present 节奏变正确）。

### 18.4 判据

- `[Al2Marker] updates ... end of frame N`：N 从 **0** 变成每 2 秒约 **220**（每 app 帧一次）⇒ 调用链通了；
- `[Al2Diag] held`：若从 `0.04 ms` 抬起来 ⇒ 驱动开始用这个 timing 插延迟（AL2 真正生效）；
- 屏幕上 **999 是否消失**。若消失 ⇒ 18.2 成立，收工；
- 若 `end of frame` 已经在涨而 999 不变 ⇒ 驱动并不用这些标记算显示，下一步直接 hook
  `IDXGISwapChain::GetFrameStatistics`（带调用者模块归因），看 `amdcc.dll` 读到的 `SyncQPCTime` 是什么。

---

## 19. 999 消失 —— 缺的确实是帧边界；但出现两层限速叠加导致的卡顿（19:02）

### 19.1 屏幕上已经是 227 / 93 / 9.99，不再是 999

`GenshinAntiLag2EndOfFrame = true` 之后的第一轮（18:58~18:59 日志）：

```
[Al2Marker] updates 60130  end of frame 102939  enable 2  other 0        ← 从 0 涨起来，每 app 帧一次
[Al2Diag]   held 3.07 ms per frame, 138 frames, 138 delayed / 0 no pacing, app 14.58 ms/frame, present 3.04 ms
```

- `end of frame` 由 **0 → 102939**（约 110 次/秒，正好每 app 帧一次）⇒ 18.2 的调用链通了；
- `held` 由 **0.04 ms → 2.4~5.05 ms**，`delayed / no pacing` 全部为 delayed ⇒ **驱动终于开始用这个 timing 插入延迟，Anti-Lag 2 真正在工作了**；
- 显示器上的 999 变成 **227**。

结论：**999 不是"读错了什么"，而是驱动一直拿不到帧边界、没有时间基准时的固定值。**
把它补上之后，同一个读数立刻变成真实帧率。18.2 成立。

### 19.2 新问题：卡顿是两层限速叠加

同一段日志里三个数一起恶化：

| 指标 | 之前 | 现在 |
| --- | --- | --- |
| `app x ms/frame` | 8.9~9.2 | **14.58 / 18.54 / 11.77** |
| `present x ms` | 0.7~0.9 | **3.04 / 3.47** |
| `flips/s` | 219 | **109 ~ 180** |

`present` 3 ms 正是上上轮加的 `GenshinFlipMeterPresentPace` 在 present 里的等待
（`FlipMeterSpacing ... held avg 3.0~3.6 ms`），而 `held 2.4~5 ms` 是驱动 Anti-Lag 自己的延迟。
**两层分别在同一个线程上等一次**，于是 app 帧时间几乎翻倍，这就是"卡顿较多"。

而 999 的修复来自 **帧边界**（19.1），不是来自提交节奏 —— 18.1 已经证明节奏改了也没用。

### 19.3 本轮处理（只改 ini，不用换 DLL）

- `GenshinFlipMeterPresentPace = false` —— 撤掉我们自己那层等待；
- `GenshinAntiLag2EndOfFrame = true` —— 保留帧边界，这是 999 消失的原因；
- `DisableFlipMetering = false`（[FSRFGInputs] 段，197 行）—— 保持不勾，勾上时 meter 关闭，驱动没有数据可算，左上角数字会消失（用户观察一致）。

### 19.4 判据

- `[Al2Diag] app` 是否回到 **9~10 ms/frame**、`present` 是否回到 **0.7~0.9 ms**、`flips/s` 是否回到 **≈219**；
- 227 是否**保持**（若退回 999，说明驱动又只能用 CPU 侧间隔，需要换别的办法）；
- 若 `app` 仍高而 `present` 已降 ⇒ 剩下的限速只剩驱动的 `held`，那时再决定是让 AL2 少介入还是让 meter 少介入。

---

## 20. 441 = 2 × 220 —— 它数的不是帧，是数了两遍的 present（19:16 构建 28564448）

### 20.1 把 227 和 441 放在一起看

| 轮次 | `flips/s` | 屏幕显示 | 显示 / flips |
| --- | --- | --- | --- |
| 18:58（PresentPace=true + end-of-frame） | 109 ~ 180（平均 ≈130） | **227** | ≈1.75× |
| 19:11（PresentPace=false + end-of-frame） | **220**（`presentId` 3236 两张一组，分组正常） | **441** | **2.0×** |

441 ≈ 2 × 220。18:58 那轮的 227 ≈ 2 × 130 —— **并不是"修好了"，而是那一轮 flips 被 PresentPace 压到 130，翻倍后恰好落到 220 附近**。

所以从 17 节开始它一直是 **2 倍**：开 FG 时每个 app 帧 2 张 present，它把每一张再算成 2 帧。
用户判断"关掉 FG 正常"也吻合：关 FG 时每帧只有 1 张 present，翻倍没发生。

`presentId` 分组是对的（日志：`presentId=3236 framesLeft=1` 紧跟 `presentId=3236 framesLeft=0`，
`sameId=true`），`targetDelta` 3.2 ms 也正常，所以问题不在我们喂给 meter 的分组，而在**它自己怎么算**。

### 20.2 这轮做的事：找出它读什么

`amdcc.dll` 的导入表里没有 dxgi，说明它要么动态解析，要么根本不碰 DXGI。所以在 flip meter 那个真
swapchain 上加了两个**只读探针**（vtable 16 / 17）：

```
[FgDiag] GetFrameStatistics N calls in 2s, last from <模块名>, PresentCount X (+d),
         SyncQPCTime step Y ms, SyncRefreshCount R
[FgDiag] GetLastPresentCount call N from <模块名>, value X (previous Y)
```

- 带 `_ReturnAddress` 的模块归因，能直接看到是谁在读；
- `SyncQPCTime step` 是这个接口给出去的"帧间隔"，如果它是 0.16 ms 那种成对值，就说明读它的计数器
  必然算出几倍。

### 20.3 判据与两条后续

- 若日志出现 `GetFrameStatistics ... last from amdcc.dll`（或别的 AMD 模块）且调用频繁
  ⇒ 它读的是 DXGI 统计，**直接改返回值**即可：`PresentCount` 按 app 帧递增、`SyncQPCTime` 按 app
  帧时间步进，零性能代价。
- 若 2 秒内一次都没被调用 ⇒ 它读的是驱动内部（KMD/UMD），DXGI 这条路封死，只能回到"让提交节奏
  变慢"（PresentPace）或"减少喂给 meter 的 flip 数"这两条有代价的路。

---

## 21. 那个叠加层是 AMD 官方 Anti-Lag 2 延迟监视器；441 = 2 × 220 的来源已定位（19:26 构建 28567520）

### 21.1 三个数字是什么（AMD GPUOpen 官方文档，不是猜）

`Alt+Shift+L` 循环 5 档：无指标 / 仅 FPS / FPS+延迟(ms) / FPS+延迟(ms 与帧数) / 带图例。三行自上而下：

| 行 | 含义 | 颜色 |
| --- | --- | --- |
| 1 | FPS | 黄 |
| 2 | 延迟 [ms] | 白 |
| 3 | 延迟 [GPU 帧] | 绿 |

文档还写明：**深灰 = `Update()` 未被调用**（集成有问题）、**浅灰 = 尚未自校准**；AL2 生效时绿值应在
**1.0~2.0（或略高于 2.0）**，**高于 3 就是集成有问题**；按住右 Ctrl 旁路 AL2 时绿值显示原始延迟（通常 3/4/5）。

### 21.2 截图取色与换算

- `441` = (170,170,4) 黄 ⇒ FPS；
- `42` 与 `9.99` 颜色都是 **(135,135,135) 灰** ⇒ 延迟两行不是白/绿，即驱动没有给出可信延迟；
- `42 ÷ 9.99 = 4.20 ms` ⇒ 监视器内部按 **4.2 ms 一张 flip** 算（≈238 fps），与日志 `flips/s=220` 同一量级。

所以需要解释的只有 FPS 那一行：**441 ≈ 2 × 220.5**。

### 21.3 DXGI 统计这条线已经封死

上一轮在 meter 所在的真 swapchain 上挂了 vtable[16]/[17] 探针（带 `_ReturnAddress` 模块归因，2 秒窗口）：
整轮日志 **0 条 `GetFrameStatistics`、0 条 `GetLastPresentCount`**。叠加层根本不读 DXGI 统计，它的数字
在驱动内部算出来，从进程里改不到。

### 21.4 为什么正好是 2 倍：驱动把两张 flip 都当成游戏帧

关 FG 时数字正常（一张 flip/帧），开 FG 变 2 倍（两张 flip/帧），唯一变量就是"一个 app 帧里有几张 present"。
而 AL2 SDK 文档说得很明确：`SetFrameGenFrameType` 的作用就是**让 Anti-Lag 2 知道呈现的帧是否是插值的**。
我们的标记目前是从帧生成的输出路径发的（`[Al2Marker] marker age avg 4.29 ms`），不是紧贴那一张 present；
驱动无法把标记绑到具体 flip，于是两张都算成游戏帧：

- fps 变成 2 倍（441）；
- 延迟帧数也变成 2 倍（9.99 ≈ 2 × 5）；
- 延迟两行灰掉（驱动无法用它自己的节奏校准）。

### 21.5 本轮改动（构建 28567520）

1. `hkFlipMeterPresent` 里，在 meter Present 之前、`end_of_frame()` 之前，按 `framesLeft` 发
   `SetFrameGenFrameType(framesLeft != 0)`（1 = 生成帧，0 = 游戏帧）。这正是 FFX 自己的位置——它就在
   Present 之前调。
2. 新开关 `Inputs.GenshinAntiLag2MarkerAtPresent`（默认 false，本轮 ini 设 true），同时
   `GenshinAntiLag2OwnMarker = false`，保证**一张 flip 只有一个标记、且来自呈现线程**。
3. `[FgDiag] GetConfig call N from <模块>`：看有没有其他模块（amdcc / amdxx）在读 meter 配置。

### 21.6 判据

- 屏幕上 **441 → 220 左右**，延迟两行由灰变白/绿，绿值落到 1.0~2.0 ⇒ 21.4 成立，问题解决；
- 日志 `[Al2Marker] markers after 0/1/2/more` 分布应更集中（一 present 一标记），`Al2Diag held` 仍
  0.05~0.5 ms、`app 9.2 ms/frame` 不掉 ⇒ 没有副作用；
- 若 FPS 仍 441、绿仍 ~10 ⇒ 驱动不看这些标记，2 倍就是它按 FG 乘数算出来的，那就收工（延迟数值才是
  真正有效的指标），不再从进程侧纠缠；
- 若出现 `[FgDiag] GetConfig ... from amdcc.dll / amdxx64.dll` ⇒ 可以只对它的调用返回 `generatedFrames 0`
  （pacer 不用 GetConfig），零代价改掉这个显示。

---

## 22. 假设证伪：标记贴着 present 发也没用；在 amdxc64 里找到了 Delag（Anti-Lag）自己的 OSD 计算

### 22.1 这一轮的实测

```
[Al2Marker] real 18812 generated 18813 gap avg 4.916 ms min 0.254 max 521.061 under 1 ms 18221
[Al2Marker] markers from this fork real 0 generated 0, from the frame generation real 18812 generated 18813
[FgDiag] FlipMeterSummary flips/s=208 appFps=104 flipsPerFrame=2.00
[Al2Diag] held 0.05~0.49 ms, 208/208 delayed, app 9.2~9.7 ms/frame, present 0.35~0.64 ms
[FgDiag] GetConfig call ...      ← 一条都没有
```

- 标记现在确实是从 present 线程、贴着 flip 发的（`min 0.254 ms` 就是 FSR 两张背靠背 flip 的间隔），
  **叠加层的数字没有变化** ⇒ 21.4 的假设（标记绑不上 flip）不成立；
- 对比上一轮（自己路径发标记）：`under 1 ms 9788/9915` vs 现在 `18221/18394`，比例几乎一样
  （98.7% vs 97.9%）⇒ 两条路径产生的标记序列本来就等价，因为 FSR 一次 Present 里把两张 flip 一起发出去，
  标记自然成对。**这个改动没有信息量，只是把标记放到了 SDK 要求的位置。**
- `GetConfig` 探针零调用 ⇒ 也没有任何模块在读 meter 的配置（"对它撒谎"这条路也封死）。

### 22.2 关于"2 倍"的澄清

441 是 **2 × flip 率（220/s）**，也就是 **4 × 游戏帧率（104~110）**。按游戏帧率看是 4 倍，按交汇到屏幕的
flip 率看是 2 倍。这一轮 flips 掉到 208，若严格 ×2 应该看到约 416；用户反馈"数值没变化"⇒ 它也**不是**
对瞬时的 flip 率做严格 ×2，可能取的是长窗口平均，或者根本不是这个来源。

### 22.3 amdxc64.dll 里的发现（这是唯一能进到那个数字内部的路）

驱动把 Anti-Lag 实现称为 **Delag**，在 `amdxc64.dll` 里能看到它的整套 OSD 计算与调试变量：

```
FPS:%2.2f,  LAG:%2.2f,  FRAME_TIME:%2.2f,  GPU_FRAME_TIME:%2.2f,  DIRECT_FRAME_TIME:%2.2f,
1/FPS:%2.2f,  LAG_MARGIN_TIME:%2.2f,  FRAME_IDLE_TIME:%2.2f,  2x*GPU_FRAME_TIME:%2.2f,
CorrectionUS:%i,  g_fC:%2.2f,  DBG_FIRST/DBG_SECOND,  frames / ms / fps
AntiLag2 latency telemetry is not available for the DX12 version of this game.
C:/DELAG/DELAG.INI                      ← 驱动的调试配置入口
&DelagGlobals::g_fPIPELINE_FRAMES / g_fLATENCY_FRAMES_ADJUSTMENT / g_uiDEBUG_PRINT_TWICE / ...
&WO_QueryPerformanceCounter / WO_GetRawInputData / WO_XInputGetState / WO_SetCursorPos ...
```

也就是说：延迟与 FPS 都是 Delag 自己按 `FRAME_TIME / GPU_FRAME_TIME / PIPELINE_FRAMES /
LATENCY_FRAMES_ADJUSTMENT` 这些量算的，它甚至自己 detour 了输入采样（`WO_GetRawInputData` 等）。
`2x*GPU_FRAME_TIME` 这个调试项说明"×2"确实出现在它的公式里。

### 22.4 下一步（零改动的一次实验）

把游戏内帧率上限改成 60，三行数字会给出很干净的判据：

| 三行读数 | 结论 |
| --- | --- |
| FPS ≈ 240 | = 2 × flip 率（60 app → 120 flip）⇒ 模型成立，是驱动按 FG 乘数算的，进程内改不到 |
| FPS ≈ 120 | = flip 率 ⇒ 之前 441 另有来源 |
| FPS 仍 441/不动 | 与帧率无关的假值，直接忽略 |

同时切一档 `Alt+Shift+L` 到"仅 FPS"，按住右 Ctrl 看绿值：文档说旁路时绿值 ≈ 3~5、启用时 1~2。
我们现在是 9.99 —— 这个数比 FPS 更值得追。

---

## 23. 19:26 那版把 FG 的观感打回 60 —— 已回退到 19:16 版本（19:48）

### 23.1 回退动作

| 项 | 回退前（19:26 版） | 回退后 |
| --- | --- | --- |
| `dbghelp.dll` | 28567520 / 19:25 / md5 f4a9713e… | **28564448 / 19:16 版 / md5 e590c159… / 签名 Valid** |
| `GenshinAntiLag2OwnMarker` | false | **true** |
| `GenshinAntiLag2MarkerAtPresent` | true | **false** |
| `GenshinAntiLag2EndOfFrame` | true | true（保留，999 的修复靠它） |
| `GenshinFlipMeterPresentPace` | false | false（保留，不卡） |
| `[FSRFG] DisableFlipMetering` | auto | false（显式写死，auto 与 false 等价，排除变量） |

回退前的版本已留档：`dbghelp.dll.bak-20261208-1948-before-rollback`（28567520）。
回退目标是 19:16 那版（当时 2 倍的读数已经存在，但 **FG 观感正常、不掉帧**）。

### 23.2 这是版本问题，不是 ini 问题

`[FSRFG] DisableFlipMetering` 在 197 行被我们设过 `false`，之后被 OptiScaler 退出时重写成 `auto`；
但这一项 **auto 的语义就是 false**（`Config.cpp:169` + Config.h 里的注释 "Default (auto) is false"），
meter 一直是开的，日志也一直有 `flips/s`。所以它不可能是观感变化的原因。

真正的行为差分只有 19:26 那版里的两处：

1. `GenshinAntiLag2MarkerAtPresent = true`：在 meter Present 之前**再发一次** `SetFrameGenFrameType`；
2. `GenshinAntiLag2OwnMarker = false`：把我们自己 detour 上的标记关掉，但 **FSR 自己的标记仍然照发**
   （日志：`from the frame generation real 18812 generated 18813`，`from this fork 0 0`）。

结果是同一张 flip 上同时存在两套标记（FSR 一套 + 我们贴着 present 一套），位置与顺序都不一样。
`Delag` 用这些标记推 app 帧边界与帧时间（`amdxc64.dll` 里的 `FRAME_TIME / GPU_FRAME_TIME /
LATENCY_FRAMES_ADJUSTMENT`），拿到的边界被拉长一倍 ⇒ 帧时间翻倍 ⇒ 按 16.7 ms 节流 ⇒ **观感掉到 60**。

### 23.3 关于那个 2 倍：确认存在，但不在我们这边

用户确认"确实是两倍"。三条探针全部负结果（DXGI 统计 0 次、GetConfig 0 次、标记位置改动无影响），
所以 441 = 2 × flip 率是 **Delag 自己算的**，进程内改不到。既然 FG 开着屏幕上确实是 220 张/秒，
这个数只能当作"驱动的内部口径"，不再作为验收指标。

### 23.4 接下来只看这两个

1. 观感是否回到 220（`[FgDiag] FlipMeterSummary flips/s ≈ 219`、`[Al2Diag] app ≈ 9.2 ms`）；
2. `Alt+Shift+L` 的**延迟两行**：颜色是否还灰、第二行 ms、第三行 GPU 帧（AL2 正常应 1.0~2.0）。

源码侧的 19:26 改动全部保留但默认关闭（`MarkerAtPresent` 默认 false），所以下次重新构建出来的
二进制行为等同于 19:16 版，只是多了 `GetConfig` 探针。

---

## 24. 回退诊断：19:02 = PresentPace 打开；本轮把等待改成"只在第二张、且封顶半个 step"（20:15 构建 28567520）

### 24.1 20:05 那轮日志给出的两个事实

```
20:05:37  FSR asked mode 2  → we asked 2 (as FSR asked)        → applied 2
20:06:06  FSR asked mode 0  → we asked 2 (pinned by Mode=2)    → applied 2
20:06:49  FSR asked mode 2  → we asked 0 (DisableFlipMetering) → applied 0
20:06:53  FSR asked mode 2  → we asked 2 (as FSR asked)        → applied 2
```

1. **DHFM 确实生效**：勾上时驱动 applied **0**，meter 真关了；用户反馈左上角数字仍不消失
   ⇒ 那个数字**不是 meter 的翻牌数据**，是 Delag 用 AL2 的标记（frame type + end-of-frame）自己算的。
   19:02 那次"勾上就消失"是 AL2 还没 pace（`held 0.04`、`end of frame 0`）时的副作用，不是设计行为。
2. `20:06:06` 有一次 **FSR 自己 asked 0**，被 ini 的 `GenshinFlipMeterMode = 2` 强制改回 2
   ⇒ 这个 pin 是诊断用的，本轮改回 `auto`（= -1，尊重 FSR 的要求）。

### 24.2 本轮改动

| 项 | 之前 | 现在 |
| --- | --- | --- |
| `GenshinFlipMeterMode` | 2（强制 pin） | **auto**（-1，FSR 说几就是几） |
| `GenshinFlipMeterPresentPace` | true（两张 flip 都等、无上限） | true（**只等非首张、且 ≤ step/2**） |

`hkFlipMeterPresent` 的等待条件从"任何有 target 的 flip"收窄为 **`flipIndex > 0`**，
并且把目标钳到 `now + step/2`（step 为两张 flip 的目标间隔，约 8.2 ms，故上限约 4.1 ms）：

```cpp
const INT64 cap = stepQpc > 0 ? stepQpc / 2 : frequency / 240;
INT64 target = (INT64) paced.targetQpc - frequency / 4000;
if (target - spacingNow.QuadPart > cap)
    target = spacingNow.QuadPart + cap;
```

- 首张 flip 本来就在自己的槽位上，等它只是给帧时间加料 ⇒ 不再等；
- 迟到的 flip 只等到半个 step，落早一帧（与上一张共享 vblank，看起来少一次插帧），
  而不是把线程按在那里、把下一帧也拖晚 ⇒ 卡顿不累积；
- `PaceFlipMeterPresent` 增加两个输出参数（flipIndex、step）供上面判断，默认参数保持旧调用可用。

### 24.3 判据

- `[FgDiag] FlipMeterSpacing`：`held` 次数应约为调用数的**一半**（只有第二张等），
  `held max` **≤ 4.1 ms**（封顶生效），`under 2 ms` 仍应远低于 120（flip 依旧被分开）；
- `[Al2Diag] app`：应从 16.5 ms 明显回落（若有卡顿，`app` 会比 `flips/s` 掉得更早）；
- `[FgDiag] FlipMeterSummary flips/s`：仍约 120（app 60）或 219（app 110），不该掉；
- 观感：插帧仍有效，但不再掉帧。

### 24.4 部署

`dbghelp.dll` **28567520** / 20:14 / `CN=zenless00` / **Valid**（上一版备份 `dbghelp.dll.bak-20261208-2015-before-deploy`）。
ini：`GenshinFlipMeterMode = auto`、`GenshinFlipMeterPresentPace = true`，其余与 19:02 一致。

---

## 25. 版本留档：源码快照 + 部署包（20:25）

| 产物 | 路径 | 内容 |
| --- | --- | --- |
| 源码快照 | `SNAPSHOT_20261208-2025/` | `OptiScaler/` 全量源码（排除 `x64/` 构建产物与 `.obj/.pdb`，926 个文件 / 130 MB）、`OptiScaler_20261208_2014.dll`、`OptiScaler.ini` |
| 部署包目录 | `dist/OptiScaler_GenshinFG_20261208_2014/` | `dbghelp.dll`(28567520) + `OptiScaler.ini` + `OptiScaler/`(D3D12Core + amd_fidelityfx_{framegeneration,upscaler,loader}_dx12) + `README.txt` |
| 部署包压缩 | `dist/OptiScaler_GenshinFG_20261208_2014.zip` | 60.0 MB，7 个文件，解压 113.8 MB，SHA256 `BC673D2E…55FFB` |

- 部署包只含 DX12 运行所需的 FFX 三件套与 D3D12Core，不含 vk 版、xess、dlssg_to_fsr3（游戏目录里原样保留即可）；
- `config.ini` 是游戏自己的文件，未纳入；
- 打包的 `dbghelp.dll` 即 20:14 那版，`Get-AuthenticodeSignature` → **Valid** / `CN=zenless00`；
- `README.txt` 里写了三件事的来龙去脉、安装步骤、关键 ini 与验收参考值。

---

## 26. 开地图瞬间的卡顿：FG 被拆掉又重建（20:29 构建 28570080）

### 26.1 日志里的完整因果链

20:23 那轮的日志，卡顿窗口（`[FgDiag] FlipMeterSpacing ... gap max 1087.593 ms`）前后是这样的：

```
20:23:03.898  SetFlipMeterConfig: FSR asked mode 0 ... driver applied 0     ← FG 关
20:23:03.898  FSRFG_Dx12::Deactivate  Configure Enabled: false
20:23:04.107  NextDispatch _frameCount=41265 lastDisp=41265 diff=0          ← 游戏不再派发新帧数据
20:23:04.226  NextDispatch diff=0
20:23:04.299  FGPresent  (...810 ms 没有 present...)
20:23:04.648  SetFlipMeterConfig: FSR asked mode 2 ... applied 2            ← FG 又开
20:23:04.648  FSRFG_Dx12::Activate    Configure Enabled: true
20:23:04.658  StartNewFrame Frame count jumped too much! _lastDispatchedFrame: 0
```

即：**开地图 → 游戏停止派发 3D 帧数据 → 我们主动把 FG 关掉 → 世界恢复 → 重新打开**。

### 26.2 触发点是上游那条"4 帧没新数据就暂停"的规则

```cpp
// framegen/ffx/FSRFG_Dx12.cpp:2142（改前）
if ((_fgFramePresentId - _lastFGFramePresentId) > 3 && IsActive() && !_waitingNewFrameData)
{
    Deactivate();                 // ← ffxConfigureDescFrameGeneration(enabled=false)
    _waitingNewFrameData = true;
    return false;
}
```

而恢复走 `IFGFeature_Dx12::NewFrame()`：

```cpp
if (_waitingNewFrameData) { UpdateTarget(); Activate(); _waitingNewFrameData = false; }  // Configure(true)
```

`_lastFGFramePresentId` 在 `NewFrame()` 里才被刷新，所以"连续 4 次 present 没有新帧数据"就触发一次 —— 菜单、地图、
加载画面全都会命中。这一轮 7 分钟里 `Deactivate` 出现 **24 次 / Activate 22 次**，每次都是一对完整
`Configure(false) → Configure(true)`，而 FFX FG 的这两次 Configure 内部要重建生成侧的状态与资源。

同时在卡顿窗口里 `[Al2Diag] held` 从 0.13 抬到 **3.88 ms**、`app` 从 8.35 涨到 **12.88 ms**、`flips/s` 从 241 掉到 185，
即恢复后还有一段被拖慢的余波。

### 26.3 本轮改动

| 项 | 内容 |
| --- | --- |
| 新配置 `Inputs.GenshinFgPauseDelayMs` | 默认 **500 ms**；`0` = 上游行为（4 帧即暂停） |
| 暂停条件 | 从"4 次 present"改为"连续无新帧数据且已持续 ≥ delay" |
| 计时诊断 | `[FgDiag] FG pause: Deactivate took X ms` / `[FgDiag] FG resume: Configure(true) took Y ms`（`GenshinFgDiag` 下） |

目的有两个：
1. 短促的 UI 转场（开图/开菜单的瞬间）**根本不再拆 FG**，省掉一对 Configure；
2. 真的要暂停时（地图停留久了），拆的动作从"转场动画期间"挪到"静态画面期间"，代价看得见但不刺眼。

### 26.4 判据

- 开地图时卡顿是否明显减轻；
- 日志新增两行耗时，决定下一步：
  - `Deactivate took` 大（几百 ms）⇒ 拆的代价确实高，把 `GenshinFgPauseDelayMs` 加到 1500~2000，
    让一整个开/关地图周期都不触发拆；
  - `Configure(true) took` 大 ⇒ 恢复代价高，那就得改成"逻辑暂停"（不 Configure，只跳过派发）；
  - 两者都只有 1~2 ms ⇒ 卡顿是游戏自己加载地图的开销，FG 只是被背锅，到此为止。

---

## 27. 计时结果：拆/建 FG 只要 2.5 ms，开图卡顿是游戏自己把地图压到 5 Hz（20:35 实测）

### 27.1 上一轮假设被直接否掉

```
[FgDiag] FG pause: Deactivate took 0.55 / 0.57 / 0.59 / 0.61 / 0.64 / 0.65 / 0.72 ms
[FgDiag] FG resume: Configure(true) took 1.65 / 1.67 / 1.72 / 1.79 / 1.82 / 1.91 / 1.96 ms
```

一轮二十几次，**Deactivate 0.55~0.72 ms、Configure(true) 1.65~1.96 ms**（只有一个 25.49 ms 的离群），
合计不到 3 ms。26.4 里"拆的代价可能几百 ms"的猜测不成立 —— FFX 的这对 Configure 在这个版本上很便宜。

### 27.2 卡顿真实身份：地图层按 5 Hz 出图

开图瞬间的三条独立证据指向同一个数：

```
[20:31:48.540] [OsdDiag] frame rate 5.0, frame time 200.600 ms, base 200.157 ms
[20:31:48.538] [Al2Diag] held 14.34 ms ... app 27.87 ms/frame
[20:31:47.538/47.740/47.939/48.139] Dispatched with the same frame id! frameID: 4154   ← 间隔 200/199/200 ms
```

- `base 200.157 ms` 是游戏自己的帧时间，**200 ms = 5 fps**；
- 同一 3D 帧（frameID 4154）被反复派发，间隔精确到 **200.3 ms**，成串 5~6 次后停 3 秒；
- 代码里没有任何 200 ms 的等待（全仓库搜过），所以这不是我们的超时，是游戏把地图层的重绘压在 5 Hz。

我们这层在同一时刻的总开销：`Deactivate 0.55 ms` + 我们的 pacing 等待（封顶 step/2 ≈ 4 ms）= 约 4.5 ms，
占 200 ms 的 **2%**。所以开图那次顿是游戏的，进程内没有可优化空间。

### 27.3 拖拽变顺是真的：暂停现在"停得住"

这一轮 `[FgDiag] FlipMeterSpacing` 里出现了以前没有的窗口：

```
2 calls in 2402 ms    gap min 199.764 max 2202.957
2 calls in 5498 ms    gap min 200.069 max 5298.807
91 calls in 30290 ms  gap min 2.381  max 28579.807
```

即地图停留期间 present 几乎停了，FG 保持暂停、不再每来一帧就 `Activate` 一次。上游规则是"4 次 present 就
Deactivate，下一帧 `NewFrame()` 立刻 Activate"，拖拽时每个 200 ms 帧都会触发一对开关，观感就是抖；
`GenshinFgPauseDelayMs = 500` 把这个来回拉长到 700 ms 量级，抖动消失。用户确认"拖拽卡顿没了"，与此一致。

另外恢复后的 FLIP 分布也正常了：`gap min 3.909 / 4.411 ms`、`held 119~121 avg 4.03~4.12 ms`、`fastest 251 fps`
（= 两张 flip 分开落 vblank，插帧在正常工作）。

### 27.4 结论与保留项

1. **开图卡顿：游戏自身 5 Hz 地图层，非本 port 问题**，不再动；
2. **拖拽卡顿：已修**，来源是 FG 在高频重复帧上反复 开关，`GenshinFgPauseDelayMs=500` 即解决；
3. `GenshinFgPauseDelayMs` 保持 **500**（`0` 会退回上游的 4 帧规则，拖拽抖动会回来）；
4. 计时日志（`[FgDiag] FG pause/resume ...`）保留，以后判断 FG 侧开销可直接读。

---

## 28. 拖拽卡顿的真凶：封顶是"半个 step"，而 step 会跟着 5 Hz 涨到 100 ms（20:42 构建 28570080）

### 28.1 这一轮（delay=50）日志里的那一行

```
[20:40:23] [FgDiag] FlipMeterSpacing 115 calls in 2012 ms, gap min 0.357 max 203.763,
           under 2 ms 1, fastest 2801 fps, held 57 avg 13.564 ms max 51.005 ms
```

`held max 51.005 ms` —— 设计上限本来是"半个 step ≈ 4 ms"，实际等到了 **51 ms**。拖拽就在这一段里。

### 28.2 为什么封顶失效

```cpp
// 改前
const INT64 cap = stepQpc > 0 ? stepQpc / 2 : frequency / 240;
```

`step = averageFrameQpc / frames`，也就是**跟着 app 帧时间一起变**：

- 正常 110 fps：`averageFrameQpc ≈ 9 ms`，`step ≈ 4.4 ms`，`cap ≈ 2.2 ms`；
- 地图里 5 Hz：app 帧时间 200 ms，`step ≈ 100 ms`，**`cap ≈ 50 ms`**。

而 `averageFrameQpc` 的防抖保护只挡"一次突变"：`appDelta * 4 < average * 9`，等价于允许每次最多
涨到 **2.25 倍**。5 Hz 连续来时它按 9 → 18 → 36 → 72 → 144 → 200 逐级爬上去（每一级都刚好通过），
平均帧时间就这么被 5 Hz 拉满，`step` 与 `cap` 随之膨胀 —— **恰恰在最不该等的时候，允许等最久。**

后果是链式的：present 线程里等 50 ms → 游戏下一帧被推后 → 帧时间更长 → `step` 更大 → 等更久。

### 28.3 改动

```cpp
INT64 cap = stepQpc > 0 ? stepQpc / 2 : frequency / 240;
const INT64 absoluteCap = frequency / 240;      // ~4.17 ms @240 Hz

if (cap > absoluteCap)                          // 封顶取两者的较小值
    cap = absoluteCap;
```

- 正常帧率：`step/2 ≈ 2.2 ms` 本来就小于 4.17，**行为与之前完全一致**（两张 flip 仍被分开）；
- 5 Hz 地图：`step/2 = 50 ms` 被压到 **4.17 ms**，两张 flip 直接共享同一个 vblank（静态画面本来不需要
  插帧），但 present 线程最多只被按 4 ms，拖拽不再被自己的等待拖慢。

### 28.4 ini

`GenshinFgPauseDelayMs = 0` —— 按用户要求退回上游规则（第 4 次无新帧数据的 present 即暂停）。
`GenshinFlipMeterPresentPace` 保持 `true`。

### 28.5 判据

- 拖拽时 `[FgDiag] FlipMeterSpacing` 的 `held max` **必须 ≤ ~4.2 ms**（之前是 51 ms）；
- `held avg` 在正常场景仍 4 ms 左右、`gap min ≈ 4 ms`、`under 2 ms` 仍接近 0 ⇒ 插帧没被牺牲；
- 拖拽是否变顺；`[FgDiag] FG pause/resume` 对数（delay=0 会比 500 时多，属预期）。

### 28.6 部署

`dbghelp.dll` **28570080** / 20:42 / md5 `76E9C5DC…` / `CN=zenless00` / **Valid**
（上一版备份 `dbghelp.dll.bak-20261208-2042-before-deploy`）。

---

## 29. 地图 5 fps 的真凶：驱动在 `Update` 里等一张永远不来的生成帧（20:48 构建 28570592）

### 29.1 先确认上一轮的修改生效了，而且不是它

```
[20:44:26] FlipMeterSpacing 211 calls, gap max 201.319, held 105 avg 4.147 ms max 4.467 ms
[20:44:53] FlipMeterSpacing 235 calls, gap max 194.041, held 116 avg 4.114 ms max 4.449 ms
```

`held max` 从 **51 ms → 4.4~4.6 ms**，封顶生效（预期 ≈4.17 ms）。所以拖拽已经不是我们在等。

### 29.2 同一窗口里，时间去哪了

```
[20:43:50.867] Al2Diag  held 6.76 ms ... app 21.27 ms/frame              ← 暂停前：47 fps
[20:43:50.869] FG pause: Deactivate took 0.57 ms
[20:43:53.066] Al2Diag  held 197.66 ms ... app 199.91 ms/frame, present 0.50 ms   ← 暂停后
[20:43:55.264] Al2Diag  held 197.48 ms ... app 199.82 ms/frame, present 0.56 ms
   ... 连续十几次，全部 197~198 ms / 199.8~200.6 ms / present 0.5 ms ...
[20:44:21.866] FG resume: Configure(true) took 1.88 ms
[20:44:25.853] Al2Diag  held 5.08 ms ... app 23.13 ms/frame              ← 恢复后立刻回去
```

- **`held` 是 `UpdateAntiLagState` 调用本身的耗时**（`ll_antilag2.cpp:1244` 用 QPC 夹住这次调用），
  197 ms 意味着整帧的时间都花在**驱动内部的这次调用**上；
- `present` 只有 **0.5 ms** —— 游戏自己的提交并不慢；
- 5 fps 恰好**从 `Deactivate` 那一刻开始**，`Activate` 之后立刻回到 20~23 ms；
- 200 ms 这个数在 27 节被记成"游戏把地图压到 5 Hz"，现在有了更合理的解释：**它是驱动放弃等待的超时**，
  27 节那个结论作废。

### 29.3 驱动在等什么

`MarkEndOfFrameRendering` 的语义是"这一帧的工作提交完了，**后面跟着的是生成的帧**"。我们原来在
`framesLeft == 0`（每张 app 帧的最后一张 flip）无条件发它 —— 而帧生成**暂停**时，app 帧里根本没有生成帧，
每张 present 都是 `framesLeft == 0`。于是每秒 5 次告诉驱动"生成帧马上来"，驱动就等那张不存在的 flip，
一直等到超时。等的地方正是 `UpdateAntiLagState`，而它在渲染线程上。

### 29.4 本轮改动

1. `hkFlipMeterPresent`：只有当这个 app 帧**确实带过生成帧**时才发 `end_of_frame()`。
   判据来自 meter 自己的 `generatedThisFrame`（`PaceFlipMeterPresent` 新增 `outGenerated` 输出，避免跨线程读）。
2. 新增 `AntiLag2::set_fg_generating(bool)`：把"这一帧是否在生成"告诉 AL2，`Frame()` 在生成暂停期间
   **直接跳过 `UpdateAntiLagState`**，驱动连等的机会都没有；恢复时第一帧照常更新。
   附一次性日志：`AntiLag 2.0 DX12 skipping Update, the frame generation is paused` / `updating again ... resumed`。

### 29.5 判据

- 地图里 `[OsdDiag] frame rate` 是否从 **5.0** 回到 **60 以上**、`base` 从 200 ms 掉到 16 ms 左右；
- `[Al2Diag] held` 在地图窗口内是否不再出现 197 ms；
- 恢复后 `flips/s` 是否仍 ≈220、`held` 是否仍几毫秒 ⇒ 生成没被跳过影响；
- 有没有 `skipping Update` / `updating again` 成对出现（成对 = 状态切换正确）。

### 29.6 部署

`dbghelp.dll` **28570592** / 20:48 / md5 `A87230FE…` / `CN=zenless00` / **Valid**
（上一版备份 `dbghelp.dll.bak-20261208-2048-before-deploy`）。

---

## 30. 结论验证：地图 60 fps、开图卡顿减轻（20:53 实测，构建 28570592）

### 30.1 地图窗口

```
[20:52:43] OsdDiag frame rate 58.1, frame time 17.197 ms, base 17.042 ms
[20:52:45] OsdDiag frame rate 59.5, frame time 16.805 ms, base 16.713 ms
[20:52:47] OsdDiag frame rate 56.1, frame time 17.828 ms, base 16.697 ms
[20:52:49] OsdDiag frame rate 61.4, frame time 16.292 ms, base 16.681 ms
[20:52:51] OsdDiag frame rate 61.1, frame time 16.375 ms, base 16.586 ms
[20:52:53] OsdDiag frame rate 62.2, frame time 16.080 ms, base 16.567 ms
[20:52:57] OsdDiag frame rate 58.0, frame time 17.231 ms, base 16.556 ms
```

`base 200.157 ms → 16.5~17.0 ms`，**5 fps → 58~62 fps**。60 是游戏自己的菜单上限，不是我们的节流。

```
[20:52:51] Al2Diag held 0.05 ms ... 121 delayed / 0 no pacing, app 16.56 ms/frame, present 0.56 ms
[20:52:51] FgDiag  flips/s=120 appFps=60 flipsPerFrame=2.00 stepMs=8.21 avgAheadMs=3.59
```

- 全轮日志里 **`held` 190 ms 以上的行数 = 0**（上一轮是连续十几次 197 ms）；
- 地图里 `flipsPerFrame=2.00`、`generated=1` —— 帧生成在跑，没有退化成单 flip；
- `held 0.05 ms` 表示驱动没有可压的排队（60 fps + 余量充足），这是正常状态；
- 我们的 pacing 仍是 `gap min 4.44 ms`、`held 121 avg 4.12 ms max 4.5 ms`，两张 flip 照常分开落 vblank。

### 30.2 因果链复盘

上一轮的 5 fps 是**自锁**的：驱动等一张生成帧 → 渲染线程被阻塞 → 游戏交不出新帧 → 帧生成保持暂停 →
我们又发一次"生成帧来了" → 驱动再等。拆掉其中一环（不再谎报帧边界）之后，游戏正常提交，
帧生成自然恢复，`flipsPerFrame` 回到 2.00，整个循环不再成立。

本轮 `FG pause / resume` 共 14 / 13 对，属于开关地图、切菜单的正常次数，不再出现"暂停后一直 5 fps"。

### 30.3 有效改动清单（这一版是当前基线）

| 项 | 位置 | 作用 |
| --- | --- | --- |
| `end_of_frame()` 只在 app 帧含生成帧时发 | `hkFlipMeterPresent` | 拆掉 5 fps 自锁（本轮主因） |
| 生成暂停时跳过 `UpdateAntiLagState` | `AntiLag2::Frame` | 保险：驱动没有机会进入等待 |
| pacing 上限取 `min(step/2, 4.17 ms)` | `hkFlipMeterPresent` | 拖拽不再被自己的等待拖慢 |
| `GenshinFgPauseDelayMs`（ini=0） | `FSRFG_Dx12::Present` | 暂停时机，0 = 上游规则 |

## 31. 留档：20261208_2048 版本（快照 + 部署包，替换掉 20:14 那份）

20:48 版验证通过后成为基线，之前 20:14 的留档与部署包已删除（20:14 的二进制仍可在游戏目录
`dbghelp.dll.bak-20261208-2015-before-deploy` 找回）。

- `SNAPSHOT_20261208-2056/`：`OptiScaler/` 源码全量（排除 `x64/`、`obj/`、`.vs/`、`*.pdb`，
  924 文件 / 100.4 MB）+ `OptiScaler_20261208_2048.dll`（28570592）+ `OptiScaler.ini`（70684）。
- `dist/OptiScaler_GenshinFG_20261208_2048/`：7 文件，解压 114 MB —
  `dbghelp.dll` + `OptiScaler.ini` + `OptiScaler/`（`amd_fidelityfx_framegeneration_dx12.dll`、
  `amd_fidelityfx_loader_dx12.dll`、`amd_fidelityfx_upscaler_dx12.dll`、`D3D12_OptiScaler/D3D12Core.dll`）+ `README.txt`。
- `dist/OptiScaler_GenshinFG_20261208_2048.zip`：62,959,820 字节，
  SHA256 `5CFDCF7525CB870D37D1FFF268F1C7D2B58B7F0F3F04C29D44980D89B2A280F2`。

回读校验：解压后 `dbghelp.dll` md5 `A87230FED2FBBE1219060E16A5E25E48` 与游戏目录现行文件一致、
Authenticode `Valid`（CN=zenless00）、`OptiScaler.ini` 与游戏目录 md5 一致。

README 与 20:14 那版的差异：新增"地图 5 fps 自锁"一条、pacing 封顶写成 `min(step/2, 1/240 s)`、
补 `GenshinFgPauseDelayMs` 与 `GenshinAntiLag2MarkerAtPresent` 说明、把 ini 里实际值（`FpsUnlock=false`、
`DisableFlipMetering=auto`）如实写上，验收参考值换成 20:52 实测（`app 8~17 ms`、`base 16.5 ms`、
`held max ≤4.5 ms`、不再出现 `held ≥190 ms`）。

## 32. 185 ms 卡顿收尾：app present 那处 end_of_frame 被删掉（01:28 版）

用户验收：01:20/01:23 版"基本不卡了"。01:21 运行日志（15572 行）量化：

- `Al2Hold] UpdateAntiLagState held` **0 条**（>8 ms 的 Update 一次都没有）；
- 游戏段 `>120 ms` 的 present 间隔只剩 1 条（01:24:15.94 的 241 ms，在关图转场、Deactivate 之前），
  其余全部集中在登录/加载屏（01:21:30~33、01:21:41~47）；
- 稳态 `flipsPerFrame=2.00`、`appFps 114~121`、`flips/s 228~242`、`base 8.2~8.7 ms`；
  `Al2Diag` 显示 `held 0.10~0.11 ms/frame, 233 delayed / 0 no pacing`。
- 对比上一轮：开图必现的 192+199 两连 → 现在单次、且只在加载期。

同时发现一个副作用：`[Al2Hold] end of frame dropped` 打了个 **7289 条 / 4 分钟**（约 appFps 次/秒，
即每个 app 帧都被判成"帧生成没在产出"）。这说明 `dx11_with_dx12_sc.cpp` 里那处 `end_of_frame` 实际上
**已经一帧都没发出去**——185 ms 消失的原因不是"条件判断救了它"，而是这个入口被彻底关掉了；真正在发的
只有 flip meter 里"第二张 flip（framesLeft==0）"那一处。

据此定稿（01:28 版）：

1. **删除** `dx11_with_dx12_sc.cpp` 里的 `AntiLag2::end_of_frame()` 调用（含 drop 日志）。它发在 app 帧
   present 的起点，此时该帧的 flip 还没 present，驱动只能把边界配到错的一对上；游戏随后停止产 3D 帧时，
   驱动就带着一个已宣告的边界去等不存在的 flip，等满 ~185 ms。flip meter 那处才是"本帧最后一张 flip"的真位置。
2. **加计数**：`static std::atomic<uint64_t> eofSent`，在 flip meter 的 `end_of_frame()` 处自增，
   每两秒的 `FlipMeterSummary` 输出 `eof=N`。这是下一次的判据：`eof ≈ appFps` 说明边界每帧都发，
   `eof=0` 说明 flip meter 那处也没在执行（那 185 ms 的修复其实等于"完全不发"）。
3. 删掉热路径日志（每秒 120 条 `end of frame dropped`），日志体积回到正常。

部署：`dbghelp.dll` 28583392 / 01:28 / md5 `AA7FEA34A296040715C69FBDF3540482` / 签名 Valid
（备份 `dbghelp.dll.bak-20261209-0128-before-deploy`）。

## 33. 留档：20261209_0128 版（快照 + 部署包，替换掉 20:48 那份）

用户验收 01:28 版："没问题"。01:29 运行日志（6639 行 / 1.2 MB，体积是上一版的 52%）：

- `FlipMeterSummary` 新增的 `eof` 落在 176~243 / 两秒窗口，`appFps` 112~121 ⇒ **边界约每 app 帧一次，
  驱动的配对信息是完整的**（不是"靠完全不发换来的不卡"）；
- `[Al2Hold] UpdateAntiLagState held` **0 条**、`end of frame dropped` **0 条**（热路径日志已删）；
- 稳态 `flipsPerFrame=2.00`、`flips/s 225~243`、`stepMs 4.0~4.4`、`avgAheadMs 1.5~2.3`；
- 大停顿只在登录/加载屏（01:30:05~31 的一串 160~400 ms，及 01:30:26~31），跑图段没有；
- 01:32:23~24 有 1.6 秒的 200 ms 连帧（app 5 fps，`Al2Diag held 96.72 ms/frame`）—— 那是切场景/加载，
  之后自行回到 `flips/s=137`，属于 AL2 在 5 Hz 下的固有行为（延迟按半个 app 帧算），不是自锁。

- `SNAPSHOT_20261209-0135/`：`OptiScaler/` 源码全量（robocopy /XD x64 obj .vs ipch /XF *.pdb，924 文件
  100.4 MB）+ `OptiScaler_20261209_0128.dll`（28583392）+ `OptiScaler.ini`（70684）。
- `dist/OptiScaler_GenshinFG_20261209_0128/`：7 文件（dbghelp.dll、OptiScaler.ini、README.txt、
  OptiScaler/{framegen, loader, upscaler}.dll、OptiScaler/D3D12_OptiScaler/D3D12Core.dll）+ 同名 zip
  62,959,670 字节，SHA256 `94C8E7F6D1F5E02F44AA5264F04D7D8CDE4B775BB1FE9F0ED1BFF20FB22A0837`。
- 回读校验：解压后 dll md5 `AA7FEA34A296040715C69FBDF3540482` = 游戏目录现行文件，
  Authenticode `Valid`，ini md5 一致。
- 旧 `dist/OptiScaler_GenshinFG_20261208_2048/`、同名 zip、`SNAPSHOT_20261208-2056/` 已删；
  20:48 的二进制仍可从 `dbghelp.dll.bak-20261208-2106-before-deploy`（28570592）找回。
- README 新增第 4 条（开关地图 190~200 ms 的两处修复）、`eof` 字段说明、`[Al2Hold]` 判据，
  验收参考改为 01:29~01:33 实测。

## 34. 帧率解锁 + FG 同时开的间歇卡顿：pacing 在高帧率下反而制造抖动（12:56 版）

用户反馈：01:28/12:38 版在 **FG + FpsUnlock(120) 同时开** 时有间歇性卡顿；关 FG 时延迟两行变白/绿。

### 34.1 数据（12:51 运行，6479 行）

解锁生效后 `12:53:46~12:54:00` 稳态：

| 时间 | flips/s | appFps | stepMs | avgAheadMs | late |
| --- | --- | --- | --- | --- | --- |
| 12:53:46 | 223 | 111 | 4.30 | +1.87 | 165 |
| 12:53:48 | 227 | 113 | 4.37 | +1.70 | 203 |
| 12:53:52 | 224 | 111 | 4.33 | **−0.16** | 297 |
| 12:53:54 | 221 | 110 | 4.39 | **−0.13** | 290 |
| 12:53:56 | 228 | 114 | 4.35 | **−0.16** | 341 |
| 12:53:58 | 224 | 112 | 4.44 | **−0.22** | 363 |

`OsdDiag base` 8.2~9.0 ms ⇒ 游戏实际 111~122 fps，不是 120。flip 周期 4.3 ms，vblank 4.167 ms（240 Hz）。

### 34.2 机理

pacing 的 target 是 `anchor + flipIndex × step`，step 取 app 帧长的一半。60 fps 时 step ≈ 8.2 ms = 2 × 4.167，
正好两个 vblank，所以 01:28 版很稳（`avgAhead +1.5~1.9`）。解锁后 app 110~114 fps，step 4.3 ms **不是 vblank 的
整数倍**，且比 vblank 略长：每帧欠 0.13 ms，累积后 target 落到过去（`avgAhead` 转负、`late` 到 341/363），
驱动于是立刻 flip，两张 flip 的间隔在 1 个 vblank 与 2 个 vblank 之间混排（4.17 / 8.33 ms）——这就是间歇卡顿。
**低帧率时必需的 hold，在高帧率下变成了抖动源**。

### 34.3 改动

新增 `StepNeedsPacing(stepQpc, frequency)`：`step × refresh × 2 >= frequency × 3`（即 step ≥ 1.5 个 vblank）才 hold。
刷新率用 `Util::GetActiveRefreshRate(GetForegroundWindow())`，**每 5 秒最多读一次**（EnumDisplaySettings 不能进 present 路径）。
不满足时跳过 `WaitUntilQpc`，pacing 仍有 target 信息交给驱动。切换时打一行
`[FgDiag] flip spacing on/off, step X ms`。

- 60 fps：step 8.2 ms ≥ 6.25 ms → hold 照旧（120 输出仍然正确落两个 vblank）。
- 110 fps：step 4.3 ms < 6.25 ms → 不再 hold，交给驱动。
- 刷新率读不到时保守返回 true（保持 60→120 已验证的行为）。

部署 28584416 / 12:56 / md5 `0ED0DC7BDBEDADC5CA809D5555B4C5BE` / 签名 Valid
（bak-20261209-1256-before-deploy）。

### 34.4 物理上限（代码解决不了的部分）

240 Hz 面板要每张 flip 都落 vblank，flip 率必须是 240 的约数或 240 本身。220 fps 做不到，每秒必有约 20 个
vblank 空过（每次 4.17 ms）。三条真正平滑的路：① 开 VRR/FreeSync 让面板跟随 220 Hz；② 让游戏稳定跑满
120 fps（flip 240 = 满刷）；③ 退回 60 fps 锁（flip 120 = 每 2 vblank）。

### 34.5 延迟两行灰：线索更新

关 FG 时两行**变白/绿** ⇒ Anti-Lag 2 本身工作、延迟可测；灰只出现在 FG 开的时候 ⇒ 是"app 帧 / 生成帧"的
配对（frame type 标记）没落到正确的 present 上。现有三个标记开关里：

- `GenshinAntiLag2FgTagging=true`：把 context 塞给 FSR 的 swapchain，由 FSR 的 presenter 线程自己发标记；
- `GenshinAntiLag2MarkerAtPresent=false`：我们不在 meter present 前补发；
- `GenshinAntiLag2OwnMarker` / `SingleMarker`：只在 `AntiLag2::set_fg_type` 里生效，framework 路径不走那里。

19:26 那版试过 `MarkerAtPresent=true + OwnMarker=false` 导致帧率砍半，但当时 `FgTagging` 仍是 true ⇒ **双套标记**。
没试过的组合是 `FgTagging=false + MarkerAtPresent=true + SingleMarker=true`（一套标记、位置在 meter present 之前）。

## 35. pacing 门槛定稿 + 标记实验结论（12:56 版验收，13:12 运行）

### 35.1 验收数据（13:12:05 启动，13579 行，12:56 版 28584416）

解锁 120 + FG 同开，用户："卡顿消失了"。稳态 `13:17:21~13:17:47`：

| flips/s | appFps | flipsPerFrame | stepMs | avgAheadMs | late | eof |
| --- | --- | --- | --- | --- | --- | --- |
| 210~220 | 105~110 | 2.00 | 4.4~4.8 | **+1.71~+1.88** | 158~195 | 208~221 |

对比 12:51 那次（改前）：`avgAhead −0.16~−0.22`、`late 341~363`。改后 target 全部落在未来，
`late` 降到 40% 左右且不再引发混排。`Al2Hold UpdateAntiLagState held` 0 条、`promise dropped` 3 条、
`FG pause/resume` 各 2 次；>120 ms 的 present 间隔 21 条全部落在 `13:12:13~13:15:31`（登录/加载/着色器预热），
`13:15:32` 之后**一条都没有**。

`flip spacing` 日志确认门槛在跑：`on` 192 次、`left to the driver` 193 次，两态都出现过，
说明按 `step ≥ 1.5 vblank` 分流的逻辑确实在两种帧率间切换。

### 35.2 标记实验（失败，已回退）

按 34.5 的推论试了 `FgTagging=false + MarkerAtPresent=true + SingleMarker=true`：

- FG 仍然生效、帧率正常；
- **左上角两行仍是灰的**（数值没变化）；
- **操作延迟主观变高** ⇒ 驱动确实收到了"某个"标记，但配错了一对：它把 app 帧的真实 present 当成需要压帧的那一张，
  于是多 hold 一段。这解释了为什么"灰"没变而手感变差。

结论：**FSR 自己（presenter 线程）发的标记位置是对的，不要换**。改回 `FgTagging=true`、`MarkerAtPresent=false`。

回退时 ini 里写成了 `GenshinAntiLag2FgTagging = ture`（拼写错误）。`Config::readBool` 只认字面
`true`/`false`，其余返回 `nullopt`，于是回落到默认值 `true` —— 功能上等于没坏，但值本身无效，
已改回 `true`。当前 ini 与 `OptiScaler.ini.bak-20261208-2105-before-pausedelay` 的实质差异只剩
`GenshinFpsUnlock=true`（有意）与这个错字（已修）。

### 35.3 灰色延迟两行：定为已知限制

关 FG 白/绿、开 FG 灰、换标记无效且更慢 ⇒ 三层证据都指向同一结论：这套"外部驱动 AL2"的集成里，
`UpdateAntiLagState` 的位置在 app 帧 present 之后，驱动拿不到"渲染开始 → 这一对 flip 上屏"的完整区间，
延迟配对无法自洽（叠加层浅灰 = 未完成自校准）。FPS 行只需数 flip，所以一直正确。

进程内没有合法位置能补上这一环（游戏自己在渲染开始处调 Update 才有）。写进 README 当已知限制。

## 36. 回退到 01:28：高帧下"不 hold"可能就是插帧不上屏

用户指出一个我漏掉的解释：12:56 版在解锁 120 时把 hold 关掉，两张 flip 又会靠在一起提交，
高帧下插帧可能根本没上屏——"卡顿消失"其实是插帧没生效带来的平滑。这个怀疑成立，而且我手里的日志
**无法反驳**：

- `FlipMeterSummary` 的 `flips/s` 只统计**我们调用 meter present 的次数**，不是真正上屏的 vblank 数；
  所以 `flips/s=210~220 / flipsPerFrame=2.00` 不能证明两张各占一个 vblank。
- 同一份日志里 `late` 158~195（每 2 秒约 430 张 flip），即约 40% 的 flip 目标时刻已在过去、**没有等**
  就提交了。这些帧的插帧是否上屏，从进程内看不出来。
- 更关键的对照：12:51（恒定 hold）时 `late` 是 341~363（约 75~80%），说明解锁 110 fps 后
  `step 4.5 ms` 本来就压不住 `vblank 4.167 ms`——两种策略都不能让 220 稳定落在 240 Hz 网格上。

物理层面：110 fps app → 220 fps flip，240 ÷ 220 = 1.09，面板每帧要显示 1 或 2 个 vblank，
**不管谁来排队都会有 1-2 的交替**。三条真正能同时保住"平滑 + 插帧"的路：① 锁 60（flip 120 = 每 2 vblank，
01:28 的原始验证状态）；② 游戏稳跑 120（flip 240 = 满刷，step 恰为 1 个 vblank，hold 成立）；
③ 开 VRR 让面板跟随 220。

处置：

- `dbghelp.dll` 回退为 01:28 版（28583392 / md5 `AA7FEA34A296040715C69FBDF3540482` / 签名 Valid），
  回退前的 12:56 二进制存为 `dbghelp.dll.bak-20261209-1336_1256`；
- 源码里 `hooks/Amdxc64_Hooks.cpp`、`low_latency/low_latency_tech/ll_antilag2.{cpp,h}` 一并回到 01:28 状态，
  保证"源码 = 部署的二进制"；12:56 的源码与二进制完整存于 `SNAPSHOT_20261209-1340/`，可随时取回；
- ini 未改（`GenshinFpsUnlock` 仍为 `true`）。

后续若要重做，正确的方向不是"step 门槛"，而是**把 hold 的目标改成 vblank 网格**（上一张 flip + 1 个 vblank），
而不是 `anchor + n × step`；这样 220 fps 也能每张各占一格，代价是 app 帧与 flip 的相位每帧漂一点。

### 36.1 用户选择

回退后选择**保留解锁 120**（`GenshinFpsUnlock=true` 不动）。即接受"插帧生效 + 220 fps 在 240 Hz 上
1-2 vblank 交替"的组合；VRR 与锁 60 作为备选留在案上。
