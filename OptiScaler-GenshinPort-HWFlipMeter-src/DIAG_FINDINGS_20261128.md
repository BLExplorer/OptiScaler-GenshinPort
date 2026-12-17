# DIAG 日志分析结论 (2026-11-28 19:40)

## 数据来源
部署诊断版 DLL (MD5 4d37c70581d25c4f1f984a1a5d71ec6d, 20261128_193738) 后重启游戏采集。
仅加 3 处 LOG_INFO，无逻辑改动。备份: OptiScaler/DIAG_BACKUP_20261128-1930/。

## 硬数据 (OptiScaler.log, 16406 条 DIAG)
```
1  NVSDK_NGX_D3D12_CreateFeature [DIAG] caller:DeltaForceClient-Win64-Shipping.exe
1  NVSDK_NGX_D3D12_CreateFeature [DIAG] caller:dxgi.dll
5471 ffxDispatch_Dx12 [DIAG] setInputApiName=FFX ctx:1EE8 caller:_nvngx.dll
5470 TryEvaluateOptiFeature [DIAG] caller:dxgi.dll  setInputApiName:8 currentInputApiName:8    (8=FFX_DX12)
5461 TryEvaluateOptiFeature [DIAG] caller:_nvngx.dll setInputApiName:-1 currentInputApiName:1   (1=DLSS_DX12)
```
枚举 (OptiTypes.h:95): DLSS_DX12=1, FFX_DX12=8。State::Instance() 是进程级单例,只有 1 个实例 (日志仅 1 个 loaded)。

## 结论: 每帧固定两次 NGX Evaluate, 两条链并存
时序 (稳态, 每帧重复):
```
A. TryEvaluate caller:_nvngx.dll  setInput:-1  current:1  ← 游戏原生 DLSS 输入 (NGX) ,标签正确
B. ffxDispatch ctx:1EE8 caller:_nvngx.dll                ← OptiScaler FFX 输入路径的 upscale dispatch
   → 源码 FfxApi_Dx12.cpp:700 写 setInputApiName=FFX
   → :702 自己调 NVSDK_NGX_D3D12_EvaluateFeature
C. TryEvaluate caller:dxgi.dll  setInput:8  current:8    ← B 触发的 Evaluate, 读 FFX 标签, current 变 FFX
```
- ctx:1EE8 是 OptiScaler 自己 InitFFX 创建的 context (41359 FFXFeatureDx12::InitFFX _createContext!/41378 context created:1EE8)。
- 但 caller:_nvngx.dll 说明这条 ffxDispatch 不是输出的 passthrough,而是被 hook 的 FFX 输入 dispatch。
- 两条路径 handle 不同、各跑各的: A 对应游戏 NGX handle (current=DLSS), C 对应 FFX→NGX 转换的 handle (current=FFX)。
- 菜单 menu_common.cpp:9902 读 state.currentInputApiName, 被 B/C 每帧覆盖成 FFX(8) → 显示 Input=FFX。

## 推翻的旧假设
- ❌ "输出 FFX dispatch 重入污染 DLSS 标签" — caller 证明两条是独立 handle 链,不是重入。
- ❌ "0 次 DLSS dispatch" — grep 关键词错误; 实际 NGX Evaluate 约 10036 次。
- ⚠ "NVAPI 补丁治本" — 补丁生效 (NvAPI_Initialize:OK), 但 Input 无变化, 非根因。

## 下一步待验证方向
1. 为什么游戏同时下发 DLSS(NGX) 和 FFX 两条 upscale? 检查游戏 CVar 运行时实际选择 (r.GlobalSuperResolutionMethod)。
2. 关注 B 链的 caller:_nvngx.dll — 需确认 _nvngx.dll 里谁调用了 ffxDispatch (可能 Streamline interposer 或游戏 FFX 插件)。
3. 修复候选: 让 ffxDispatch (B) 只在真正 FFX 输入游戏时写 setInputApiName; DLSS 输入场景下跳过, 避免覆盖 current。
   需先确认 A 链 handle 是否为游戏真实 DLSS 输入 — 已由 CreateFeature caller=exe 佐证。
