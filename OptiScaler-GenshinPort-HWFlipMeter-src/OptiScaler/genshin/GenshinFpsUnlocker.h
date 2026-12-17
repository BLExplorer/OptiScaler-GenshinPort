#pragma once

// In-process Genshin FPS cap unlocker.
//
// Mechanism (ported from AizawaHikaru233/genshin-fps-unlock UnlockerStub,
// which Bridge ships as unlockfps_nc.exe):
//   1. Scan the game's `il2cpp` PE section for `B9 3C 00 00 00 E8`
//      (mov ecx, 60 ; call <setFramerate>). The 0x3C is the default 60 cap.
//   2. Follow the E8/E9 jump chain to the instruction that RIP-references the
//      framerate storage, and compute the address of the int32_t framerate cell.
//   3. A background thread writes the configured FPS value to that cell every
//      62 ms (the game rewrites it periodically, so it must be refreshed).
//
// This is a PURE DATA WRITE to a writable .data cell — it does NOT patch any
// game code bytes, so unlike the transparency jitter hook it does not raise
// miHoYo's code-integrity check. It runs inside the already-injected OptiScaler
// DLL, so no external unlocker process / IPC / WriteProcessMemory is needed.
//
// Runtime toggling is supported: the in-game Framerate menu can enable/disable
// and change the target FPS without a restart or reload.

#include <atomic>
#include <cstdint>

namespace GenshinFpsUnlocker
{
    // Starts the resolver + writer thread. Idempotent. Reads its enabled state
    // and target from Config each iteration, so menu changes take effect live.
    void Initialize();

    // Signals the writer thread to stop and joins it. Safe to call repeatedly.
    void Shutdown();

    // Diagnostics
    bool         IsRunning();
    bool         IsLocated();
    std::uint32_t LocatedRva();   // RVA of pFramerate cell, 0 if not found
    int          LastWrittenFps();
} // namespace GenshinFpsUnlocker
