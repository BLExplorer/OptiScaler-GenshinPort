#include "pch.h"
#include "GenshinFpsUnlocker.h"

#include "Config.h"
#include "Logger.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

namespace
{
    std::atomic_bool g_running  { false };
    std::atomic_bool g_stop     { false };
    std::atomic_bool g_located  { false };
    std::atomic_uint g_rva      { 0 };
    std::atomic_int  g_lastFps  { 0 };
    std::thread      g_thread;

    std::int32_t*    g_pFramerate = nullptr;

    // ---- minimal PE helpers (operate on the in-memory main module) --------

    struct SectionView
    {
        std::uint8_t* base = nullptr;
        std::size_t   size = 0;
    };

    SectionView FindSection(std::uint8_t* moduleBase, const char* name)
    {
        SectionView view {};
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return view;

        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return view;

        const auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec)
        {
            char secName[9] {};
            std::memcpy(secName, sec->Name, 8);
            if (std::strcmp(secName, name) == 0)
            {
                view.base = moduleBase + sec->VirtualAddress;
                view.size = sec->Misc.VirtualSize;
                return view;
            }
        }
        return view;
    }

    bool IsReadable(const void* address, std::size_t len)
    {
        MEMORY_BASIC_INFORMATION mbi {};
        if (VirtualQuery(address, &mbi, sizeof(mbi)) != sizeof(mbi))
            return false;
        if (mbi.State != MEM_COMMIT)
            return false;
        const auto protect = mbi.Protect;
        const bool readable = protect == PAGE_READWRITE || protect == PAGE_WRITECOPY ||
                              protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
                              protect == PAGE_EXECUTE_WRITECOPY || protect == PAGE_READONLY;
        if (!readable)
            return false;
        const auto* start = static_cast<const std::uint8_t*>(address);
        const auto* regionEnd = static_cast<const std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
        return (start + len) <= regionEnd;
    }

    bool IsWritable(const void* address)
    {
        MEMORY_BASIC_INFORMATION mbi {};
        if (VirtualQuery(address, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT)
            return false;
        return mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY ||
               mbi.Protect == PAGE_EXECUTE_READWRITE || mbi.Protect == PAGE_EXECUTE_WRITECOPY;
    }

    // Scan for every occurrence of `B9 3C 00 00 00 E8` in [view).
    std::size_t ScanPattern(const SectionView& view, std::uint8_t** out, std::size_t maxOut)
    {
        static constexpr std::uint8_t k_pattern[6] = { 0xB9, 0x3C, 0x00, 0x00, 0x00, 0xE8 };
        std::size_t count = 0;
        if (view.base == nullptr || view.size < sizeof(k_pattern))
            return 0;

        for (std::size_t i = 0; i + sizeof(k_pattern) <= view.size; ++i)
        {
            if (std::memcmp(view.base + i, k_pattern, sizeof(k_pattern)) == 0)
            {
                if (count >= maxOut)
                    break;
                out[count++] = view.base + i;
            }
        }
        return count;
    }

    // Port of UnlockerStub::SetupData(): pick the match whose call target starts
    // with 0xE9, follow the E8/E9 chain, then resolve the RIP-relative cell.
    bool ResolveFramerateCell(std::int32_t** outCell, std::uint32_t* outRva)
    {
        const auto moduleBase = reinterpret_cast<std::uint8_t*>(GetModuleHandleA(nullptr));
        if (moduleBase == nullptr)
            return false;

        const auto il2cpp = FindSection(moduleBase, "il2cpp");
        if (il2cpp.base == nullptr)
        {
            LOG_WARN("[GenshinFps] il2cpp section not found");
            return false;
        }

        std::uint8_t* matches[64] {};
        const std::size_t matchCount = ScanPattern(il2cpp, matches, 64);
        if (matchCount == 0)
        {
            LOG_WARN("[GenshinFps] pattern B9 3C 00 00 00 E8 not found");
            return false;
        }

        std::uint8_t* entry = nullptr;
        for (std::size_t m = 0; m < matchCount; ++m)
        {
            auto* result = matches[m];
            // result -> B9, result+5 -> E8, disp at result+6
            const auto* rip = result + 5;
            if (!IsReadable(rip + 1, 4))
                continue;
            const std::int32_t disp = *reinterpret_cast<const std::int32_t*>(rip + 1);
            const auto* dest = rip + disp + 5;
            if (IsReadable(dest, 1) && *dest == 0xE9)
            {
                entry = result;
                break;
            }
        }

        if (entry == nullptr)
        {
            LOG_WARN("[GenshinFps] no pattern match with E9 call target (outdated pattern)");
            return false;
        }

        auto* rip = entry + 5; // E8
        for (int hop = 0; hop < 32; ++hop)
        {
            if (!IsReadable(rip, 6))
                return false;
            const std::uint8_t op = rip[0];
            if (op != 0xE8 && op != 0xE9)
                break;
            const std::int32_t disp = *reinterpret_cast<const std::int32_t*>(rip + 1);
            rip += disp + 5;
            if (hop == 31)
                return false;
        }

        if (!IsReadable(rip + 2, 4))
            return false;
        const std::int32_t disp = *reinterpret_cast<const std::int32_t*>(rip + 2);
        auto* cell = reinterpret_cast<std::int32_t*>(rip + disp + 6);

        if (!IsWritable(cell))
        {
            LOG_WARN("[GenshinFps] framerate cell at {:X} is not writable", (std::uint64_t) cell);
            return false;
        }

        *outCell = cell;
        *outRva = static_cast<std::uint32_t>(reinterpret_cast<std::uint8_t*>(cell) - moduleBase);
        return true;
    }

    void WriterThread()
    {
        // Give the game a moment to finish mapping/relocating before scanning.
        std::this_thread::sleep_for(std::chrono::milliseconds(600));

        // A few retries make this robust if the game rewrites the il2cpp image
        // during early startup.
        for (int attempt = 0; attempt < 5 && !g_stop.load(); ++attempt)
        {
            std::int32_t* cell = nullptr;
            std::uint32_t rva = 0;
            if (ResolveFramerateCell(&cell, &rva))
            {
                g_pFramerate = cell;
                g_rva.store(rva);
                g_located.store(true);
                LOG_INFO("[GenshinFps] located framerate cell at RVA 0x{:X} (VA {:X})",
                         rva, (std::uint64_t) cell);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }

        if (!g_located.load())
            LOG_ERROR("[GenshinFps] could not locate framerate cell; unlocker inactive");

        bool wasEnabled = false;

        while (!g_stop.load())
        {
            if (g_pFramerate != nullptr && IsWritable(g_pFramerate))
            {
                const bool enabled = Config::Instance()->GenshinFpsUnlock.value_or_default();
                const int target = Config::Instance()->GenshinFpsUnlockTarget.value_or_default();
                const int clamped = target < 10 ? 10 : (target > 1000 ? 1000 : target);

                if (enabled)
                {
                    *g_pFramerate = clamped;
                    g_lastFps.store(clamped);
                    wasEnabled = true;
                }
                else if (wasEnabled)
                {
                    // Restore the game's original 60 cap once on disable.
                    *g_pFramerate = 60;
                    g_lastFps.store(60);
                    wasEnabled = false;
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(62));
        }

        g_running.store(false);
    }
} // namespace

namespace GenshinFpsUnlocker
{
    void Initialize()
    {
        if (g_running.load() || g_thread.joinable())
            return;

        g_stop.store(false);
        g_running.store(true);
        try
        {
            g_thread = std::thread(WriterThread);
        }
        catch (...)
        {
            g_running.store(false);
            LOG_ERROR("[GenshinFps] failed to start writer thread");
        }
    }

    void Shutdown()
    {
        if (!g_thread.joinable())
            return;
        g_stop.store(true);
        try
        {
            g_thread.join();
        }
        catch (...)
        {
        }
        g_located.store(false);
        g_pFramerate = nullptr;
    }

    bool IsRunning()       { return g_running.load(); }
    bool IsLocated()       { return g_located.load(); }
    std::uint32_t LocatedRva() { return g_rva.load(); }
    int  LastWrittenFps()  { return g_lastFps.load(); }
} // namespace GenshinFpsUnlocker
