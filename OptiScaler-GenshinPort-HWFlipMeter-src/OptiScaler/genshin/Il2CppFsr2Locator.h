#pragma once

// ---------------------------------------------------------------------------
// Il2CppFsr2Locator
//
// Ported from genshin_fsr_bridge (Dx11FsrBridge/Il2CppCallSiteHook.cpp).
//
// Locates FFX_FSR2 methods inside an IL2CPP game exe that has NO exported
// ffxFsr2* symbols (e.g. Genshin Impact / YuanShen.exe, DX11), by matching the
// 30-method size sequence of g_MethodPointers.  Then installs a lightweight
// "observe" hook on FFX_FSR2::Render to capture render/display resolution,
// frame index and jitter directly from the IL2CPP `this` object.
//
// Zero dependency on OptiScaler internals: pure PE parsing + a trampoline.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <vector>

namespace Il2CppFsr2Locator
{
    struct CapturedParams
    {
        std::uint64_t instance = 0;
        std::uint64_t context = 0;
        std::uint32_t render_w = 0;
        std::uint32_t render_h = 0;
        std::uint32_t display_w = 0;
        std::uint32_t display_h = 0;
        std::uint32_t frame_index = 0;
        float jitter_x = 0.0f;
        float jitter_y = 0.0f;
        std::uint64_t generation = 0; // increments on every capture
    };

    struct Rvas
    {
        std::uint32_t render = 0;
        std::uint32_t update_cmd_buffer = 0;
        std::uint32_t camera = 0;
    };

    // Pure PE scan: find the three method RVAs via the 30-method size sequence.
    // Returns false if the fingerprint does not match (game version changed).
    bool DetectMethodRvas(std::uint64_t exeBase, Rvas& out);

    // Verify prologue bytes at detected RVAs (render / ucb). Cheap sanity check.
    bool VerifyPrologues(std::uint64_t exeBase, const Rvas& rvas);

    // Install the observe trampoline on FFX_FSR2::Render.
    // outReason receives a short failure reason string on failure.
    bool Install(std::uint64_t exeBase, const Rvas& rvas, const char** outReason = nullptr);

    // Restore original bytes. Safe to call multiple times.
    void Uninstall();

    bool IsInstalled();

    // Latest captured params (thread-safe snapshot). generation==0 => none.
    CapturedParams LastParams();

    std::uint64_t RenderCallCount();
} // namespace Il2CppFsr2Locator
