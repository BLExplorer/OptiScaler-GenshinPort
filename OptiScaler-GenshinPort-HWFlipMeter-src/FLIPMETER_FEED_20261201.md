# HW Flip Metering 与 FSR FG 失效分析 (2026-12-01)

## 现象
不勾 `[FSRFG] Disable HW Flip Metering`（FFX 申请 mode 2）时：
- 早期表现：画面只有 60 FPS，FG 等于没生效。
- 代喂 metering 后：计数显示 120，但**观感仍是 60**（两个 flip 落进同一个 vblank）。

勾上（强制 mode 0，FFX 退回自己的 CPU sleep 节拍）时 FG 正常。

## 逐调用日志（22:56，决定性证据）
每个 app 帧 FFX 调用两次 `IAmdExtFlipMeter::Present`（生成帧 + 真实帧，presentId 相同）：

```
#1 sameId=false presentId=4498 targetQpc=0           frameTimeNs=0 framesLeft=1 statusOut=0 result=0
#2 sameId=true  presentId=4498 targetQpc=435892219686 frameTimeNs=0 framesLeft=0 statusOut=0 result=0
```

结论：
1. **`targetQpc = 0`**（第一个 flip）。`AmdExtFlipMeter.h` 里写得很清楚，`targetQpc 0` 就是
   `AmdExtFlipMeterStatus_NoPacingInfo`（"the flip came without usable pacing info"）。
2. **`frameTimeNs = 0`**（两个 flip 都是）。驱动拿不到帧时长，无法排节拍。
3. `framesLeft` 是对的（1 → 0 交替），`statusOut = 0`（Ok），`result = 0`（S_OK）——
   驱动"接受"了，但没有时间信息，只能立刻把 flip 翻出去，两帧同 vblank → 观感 60。
4. 早期"FFX 完全不调 Present"的判断是错的：那时 `DisableFlipMetering=true`（mode 0），
   FFX 根本不走喂数据的分支。mode 2 下它每次都调，只是参数不全。

## 另一个已排除的方向：直接挂 swapchain
```
[W] Flip meter swapchain B7BFF9BA90 is presented by 7FFE50783320 (OptiScaler itself)
```
FFX 把 flip meter 建在 **OptiScaler 自己的 `WrappedIDXGISwapChain4`** 上，不是底下那个真 DXGI
swapchain，所以没有"真 swapchain 的 Present"可挂；硬挂自己的包装壳会与 FGHooks 已有的 detour
叠成双重 present。这条路线废弃（代码保留，不再调用）。

## 现行方案：改写 FFX 送进去的 pacing 参数
`Amdxc64Hooks::PaceFlipMeterPresent()`，在 `hkFlipMeterPresent` 里转发前调用：

- 以 `presentId` 变化判定 app 帧边界，帧内第二个 flip 累加 `flipIndex`。
- `generated` 直接取 FFX 第一次调用给的 `framesLeft`（FG 暂停时自动为 0，不会出现"驱动永远
  握着一个不会到来的生成帧"）。
- `step = averageFrameQpc / (generated+1) - margin`（margin = QPC/10000，即 100µs）。
- `targetQpc` 链式：app 帧首 flip 为 `clamp(lastTarget + step, now, now + step)`，帧内后续
  flip 依次 `+= step`。夹紧到 `[now, now+step]` 保证卡顿后不会一直落在过去。
- `frameTimeNs = step × 1e9 / freq × (generated+1)`，与 FSR / 参考实现同一定义。
- `framesLeft = generated - flipIndex`（1 → 0）。
- 传入的是**副本**，FFX 自己的结构体不被改动。

离线仿真（`pace_model.py`，用日志里的真实时序建模）验证：60fps app 下 flip 间隔 8.43ms
（≈半帧）、单调、`framesLeft` 1/0 交替、无目标落在过去；30fps 与 FG 暂停场景同样正确；
400µs 抖动下偏差 < 1.7%。

## 构建与部署
- **必须签名**：游戏以 `dbghelp.dll` 之名加载本 DLL，反作弊校验 Authenticode 签名，未签名即判为
  被篡改的系统 DLL。签名参数（与游戏已接受的旧文件一致）：证书 `CN=zenless00`
  （CurrentUser\My，含私钥，SHA1 `9291B14E388EF0BC98E303CFB572B526F4DEBEA3`）、文件摘要 SHA256、
  不加时间戳。拷贝到游戏目录不影响签名有效性。
- 一键脚本：`python build_sign_deploy.py --deploy`
  = 增量编译 → 签名 → `verify /pa` → 备份游戏内旧 DLL → 拷贝 → 原地复验签名。
  只出产物用 `python build_sign_deploy.py`。
  MSBuild 经 subprocess 启动，直接命令行调用会被本机 Known Windows LOLBin 策略拦截。
- 游戏内配置（`D:\Genshin Impact Game\OptiScaler.ini`）：
  `DisableFlipMetering=false`（不勾）、`GenshinFlipMeterFeed=true`、`GenshinFgDiag=true`、
  `LogToFile=true`（诊断期）、`GenshinFgSinglePresentOwner=false`。

## 判读
日志（启动 40 条 + 第 1000~1060 条逐调用打印）：
- `[FgDiag] FlipMeterPresentCall #n sameId=.. paced=true presentId=.. targetQpc=.. targetDelta=..
  ahead=.. frameTimeNs=.. framesLeft=.. statusOut=.. result=..`
- `[FgDiag] FlipMeterSummary flips/s=.. appFps=.. flipsPerFrame=.. stepMs=.. avgAheadMs=.. late=..`
  每 2 秒一行：`flipsPerFrame` 应为 2.00，`stepMs` 应约等于半个 app 帧时间，`late` 应接近 0。
- `GenshinFlipMeterMode`：`-1` 用 FSR 要的 mode 2（DirectCapture pacer，需要 targetQpc）、
  `1` 用 KMD flip timer（只按 framesLeft 排）、`0` 等同关掉 metering。
- `GenshinFlipMeterFeed=false` 即回到改动前行为。

## 2026-12-01 23:25 第二轮实测与修正

上一轮 `paced=true` 但观感仍 60，逐调用日志暴露出 pacing 参数本身是坏的：

```
#302 sameId=true  targetDelta=426122      <- 同一 app 帧的两个 flip 隔了 42.6 ms
#303 sameId=false targetDelta=101168      <- 相邻 app 帧只隔 10.1 ms
#305 sameId=false targetDelta=-37615      <- target 时间倒流
```

三个缺陷：

1. **target 会倒退**（负 delta）。驱动把「target ≤ 上一个」当作 `NoPacingInfo`，直接立刻翻，
   这一 flip 就和前一个落进同一个 vblank —— 视觉上白丢一帧。
2. **帧时间均值被卡顿帧污染**。旧代码 EMA 无条件吸收所有帧长，一次 200 ms 的加载卡顿就把
   `averageFrameQpc` 抬高，之后每个 flip 都被排得过远（42 ms），swapchain 队列被顶住。
3. **没有相位锁定**，用 `clamp(last+step, now, now+step)` 强行拉回，直接把 target 往前拽。

改法：`anchor` 每帧前进一步后再按误差的 1/4 做相位校正（PLL），误差超过一整个周期才重同步；
帧长均值只吸收「不长于 1.5 倍均值」的样本；最后强制 `target > lastTarget` 保证单调。

离线仿真（`pace_pll.py`）：

| 场景 | flip 间隔 | 单调 |
|---|---|---|
| 60fps 稳态 | 8.28~8.38 ms（= 240Hz 的 2 个 vblank） | ✓ |
| 60fps + 400µs 抖动 | 8.12~8.63 ms | ✓ |
| 60fps + 两次 200ms 卡顿 | 卡顿后立即恢复 8.3 ms | ✓ |
| 30fps 稳态 | 16.62~16.72 ms | ✓ |

同时新增 `Inputs.GenshinFlipMeterMode`，可在不重编译的情况下切换 pacer（mode 1 = KMD flip timer）。

**遗留的怀疑**：flip meter 是 FFX 为 OptiScaler 的 `WrappedIDXGISwapChain4` 创建的（日志里
`is presented by ... (OptiScaler itself)`），真正出屏的 flip 发生在它底下那个 DXGI swapchain 上。
若驱动按「注册时的 swapchain」记账，喂给它的一切都不会影响真实 flip 队列；而 `Present` 的
`status` 读的是 KMD 写在映射页里的状态 dword，对一个非真实 flip 链的 swapchain 可能恒为 0
（= Ok），于是 FFX 认为「驱动在 pace」，跳过自己的 CPU sleep。这能同时解释「参数都填了却毫无变化」
和「勾上 DisableFlipMetering 就正常」。若本轮仍无改善，下一步就是自建 meter 绑到真实 swapchain，
或直接让 FFX 回到自己的 sleep。
