#pragma once

// TransparentJitterHook — ported from genshin_fsr_bridge (Dx11FsrBridge/TransparentJitterHook.cpp).
//
// Forces Unity's Camera.useJitteredProjectionMatrixForTransparentRendering = true
// by rewriting the bool argument passed to that IL2CPP setter (false -> true).
// This makes transparent-queue objects (hair, wings, crystal wings, moon rings)
// participate in jittered projection so FSR4 temporal reconstruction gets a fresh
// sub-pixel phase for them → fixes hard stair-step edges / shimmer.
//
// Mechanism (CORE, unchanged from Bridge):
//   1. Anchor = FFX_FSR2.ConfigureJitteredProjectionMatrix (RVA from
//      Il2CppFsr2Locator::DetectMethodRvas().camera).
//   2. Scan the anchor body for `E8 call rel32`; classify callee prologue:
//      16-byte Matrix4x4 setter vs 19-byte bool setter (movzx edi,dl; mov rbx,rcx;
//      test rcx,rcx). Pick the unique bool setter (or the one following a matrix
//      setter with a constant bool arg).
//   3. VirtualProtect + 16-byte absolute jmp (48 B8 <stub> FF E0) at the setter
//      prologue. Stub saves rcx, calls observer (which returns forwarded rdx),
//      restores rcx, sets rdx = forwarded, replays original 16 bytes, jumps back.
//   Only the bool argument changes; the Camera pointer is never dereferenced.
//
// NOTE: This DOES patch YuanShen.exe's .text (the anti-cheat trigger we previously
// removed). It is gated by config GenshinTransparentJitter and off by default.
// A code-signing certificate must be applied to dbghelp.dll or miHoYo may flag it.

#include <cstdint>

namespace GenshinTransparentJitter
{
    struct Config
    {
        bool force = false;          // true = rewrite false -> true (the fix)
        std::uint32_t cameraRva = 0; // anchor RVA (ConfigureJitteredProjectionMatrix)
        std::uint64_t imageSize = 0; // module SizeOfImage for bounds check
    };

    // Returns false with reason in outReason if fingerprint/prologue/locate fails.
    bool Install(std::uint64_t exeBase, const Config& cfg, const char** outReason = nullptr);
    void Shutdown();
    bool IsActive();
    std::uint64_t ObservedCount();
    std::uint64_t OverriddenCount();
    bool SawFalse();
    bool SawTrue();
} // namespace GenshinTransparentJitter
