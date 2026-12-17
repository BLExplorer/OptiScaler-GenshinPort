#include "pch.h"
#include "Il2CppFsr2Locator.h"

#include "Logger.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

// Bridge Il2CppCallSiteHook.cpp constants (prologue bytes for prologue check)
namespace
{
    constexpr std::size_t k_patch_len = 12;
    constexpr std::uint8_t k_render_head[12] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                                0x41, 0x54, 0x56, 0x57, 0x55, 0x53};
    constexpr std::uint8_t k_ucb_head[8] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28};

    std::atomic_bool g_installed {false};
    std::atomic_uint64_t g_render_calls {0};
    std::atomic_uint64_t g_generation {0};

    std::mutex g_params_mutex;
    Il2CppFsr2Locator::CapturedParams g_params {};

    std::uint8_t* g_render = nullptr;
    std::uint8_t g_saved[k_patch_len] {};
    std::uint8_t* g_stub = nullptr;

    void write_u64(std::uint8_t* dst, std::uint64_t value)
    {
        std::memcpy(dst, &value, 8);
    }

    // mov rax, <addr>; jmp rax  (12 bytes)
    void build_jmp_patch(std::uint8_t* patch, std::size_t len, const std::uint64_t target)
    {
        std::memset(patch, 0x90, len);
        patch[0] = 0x48;
        patch[1] = 0xB8;
        write_u64(patch + 2, target);
        patch[10] = 0xFF;
        patch[11] = 0xE0;
    }

    // Called from the trampoline. rcx=this, rdx=context (Win64 ABI), we forward
    // to the original Render (stub appends jmp render+12) AFTER observing.
    __declspec(noinline) void on_render_enter(void* this_ptr, void* context_ptr)
    {
        g_render_calls.fetch_add(1, std::memory_order_relaxed);

        if (this_ptr == nullptr)
            return;

        const auto* p = static_cast<const std::uint8_t*>(this_ptr);
        Il2CppFsr2Locator::CapturedParams cp {};
        cp.instance = reinterpret_cast<std::uint64_t>(this_ptr);
        cp.context = reinterpret_cast<std::uint64_t>(context_ptr);

        // Same fixed offsets as Bridge: this+0x58/0x5C render, +0x68/0x6C display,
        // +0x50 frame index, +0x24/0x28 jitter.
        std::memcpy(&cp.render_w, p + 0x58, 4);
        std::memcpy(&cp.render_h, p + 0x5C, 4);
        std::memcpy(&cp.display_w, p + 0x68, 4);
        std::memcpy(&cp.display_h, p + 0x6C, 4);
        std::memcpy(&cp.frame_index, p + 0x50, 4);
        std::memcpy(&cp.jitter_x, p + 0x24, 4);
        std::memcpy(&cp.jitter_y, p + 0x28, 4);

        {
            std::lock_guard lock(g_params_mutex);
            cp.generation = g_generation.fetch_add(1, std::memory_order_relaxed) + 1;
            g_params = cp;
        }
    }

    // Observe stub (ported verbatim from Bridge's build_stub):
    //   sub rsp,0x38; save rcx/rdx; call on_render_enter; restore rcx/rdx;
    //   add rsp,0x38; <original prologue>; jmp render+12
    // rcx/rdx MUST be saved: they are volatile under Win64 ABI and the C++
    // observe callback (with its own logging / locks) will clobber them.
    void build_stub(std::uint8_t* stub, const std::uint8_t* render, const std::uint8_t* saved)
    {
        std::size_t p = 0;
        // sub rsp, 0x38
        stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xEC; stub[p++] = 0x38;
        // mov [rsp+0x20], rcx
        stub[p++] = 0x48; stub[p++] = 0x89; stub[p++] = 0x4C; stub[p++] = 0x24; stub[p++] = 0x20;
        // mov [rsp+0x28], rdx
        stub[p++] = 0x48; stub[p++] = 0x89; stub[p++] = 0x54; stub[p++] = 0x24; stub[p++] = 0x28;
        // mov rax, on_render_enter; call rax
        stub[p++] = 0x48; stub[p++] = 0xB8;
        write_u64(stub + p, reinterpret_cast<std::uint64_t>(&on_render_enter));
        p += 8;
        stub[p++] = 0xFF; stub[p++] = 0xD0;
        // mov rcx, [rsp+0x20]; mov rdx, [rsp+0x28]
        stub[p++] = 0x48; stub[p++] = 0x8B; stub[p++] = 0x4C; stub[p++] = 0x24; stub[p++] = 0x20;
        stub[p++] = 0x48; stub[p++] = 0x8B; stub[p++] = 0x54; stub[p++] = 0x24; stub[p++] = 0x28;
        // add rsp, 0x38
        stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xC4; stub[p++] = 0x38;
        // original 12-byte prologue
        std::memcpy(stub + p, saved, k_patch_len);
        p += k_patch_len;
        // mov rax, render+12; jmp rax
        stub[p++] = 0x48; stub[p++] = 0xB8;
        write_u64(stub + p, reinterpret_cast<std::uint64_t>(render) + k_patch_len);
        p += 8;
        stub[p++] = 0xFF; stub[p++] = 0xE0;
    }
} // namespace

namespace Il2CppFsr2Locator
{
    bool DetectMethodRvas(std::uint64_t exeBase, Rvas& out)
    {
        out = {};
        if (exeBase == 0)
            return false;

        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(exeBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return false;

        const auto* base = reinterpret_cast<const std::uint8_t*>(exeBase);

        // 1) Locate the il2cpp code section and readable data sections.
        const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        std::uint64_t il2Va = 0, il2End = 0;
        struct DataSec
        {
            std::uint64_t va, size;
        };
        std::vector<DataSec> dataSecs;
        for (std::uint16_t i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            const IMAGE_SECTION_HEADER& s = sec[i];
            char name[9] {};
            std::memcpy(name, s.Name, 8);
            const std::uint64_t va = s.VirtualAddress;
            if (std::strcmp(name, "il2cpp") == 0)
            {
                il2Va = va;
                il2End = va + s.Misc.VirtualSize;
            }
            else if ((s.Characteristics & IMAGE_SCN_MEM_READ) &&
                     !(s.Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
                     (std::strcmp(name, ".rdata") == 0 || std::strcmp(name, ".data") == 0))
            {
                dataSecs.push_back({va, s.Misc.VirtualSize});
            }
        }
        if (il2Va == 0 || dataSecs.empty())
            return false;

        // 2) Collect all u64 in data sections pointing into the il2cpp section.
        std::vector<std::uint32_t> rvas;
        for (const DataSec& ds : dataSecs)
        {
            const std::size_t cnt = static_cast<std::size_t>(ds.size / 8);
            for (std::size_t i = 0; i < cnt; ++i)
            {
                const std::uint64_t v = *reinterpret_cast<const std::uint64_t*>(base + ds.va + i * 8);
                if (v >= exeBase + il2Va && v < exeBase + il2End)
                    rvas.push_back(static_cast<std::uint32_t>(v - exeBase));
            }
        }
        if (rvas.size() < 64)
            return false;
        std::sort(rvas.begin(), rvas.end());
        rvas.erase(std::unique(rvas.begin(), rvas.end()), rvas.end());

        // 3) 30-method size sequence gap matching (method order/sizes are the
        //    FFX_FSR2 class fingerprint, not hardcoded RVAs).
        static constexpr std::uint32_t k_seq[30] = {
            0x10,  0x10,  0x10,  0x10,  0x10,  0x10,  0x10,  0x10,  0x10,  0xD0,
            0x10,  0x170, 0x30,  0x20,  0x10,  0x130, 0x20,  0xB0,  0x70,  0x3E0,
            0x1D0, 0x1CE0, 0x18C0, 0x120, 0x70,  0xFA0, 0x280, 0x260, 0x110, 0xA0};

        const auto tolFor = [](std::uint32_t s) -> std::int32_t {
            if (s == 0xFA0)
                return 0x400;
            if (s <= 0x20)
                return 0x10;
            if (s <= 0x100)
                return 0x40;
            return 0x100;
        };

        int bestIdx = -1, bestExact = -1;
        std::int64_t bestDrift = 0;
        for (std::size_t i = 0; i + 30 < rvas.size(); ++i)
        {
            int exact = 0;
            std::int64_t drift = 0;
            bool ok = true;
            for (int k = 0; k < 29; ++k)
            {
                const std::int64_t gap = static_cast<std::int64_t>(rvas[i + k + 1]) - rvas[i + k];
                const std::int64_t dev = gap - k_seq[k];
                if (dev > tolFor(k_seq[k]) || dev < -tolFor(k_seq[k]))
                {
                    ok = false;
                    break;
                }
                if (dev == 0)
                    ++exact;
                drift += dev;
            }
            if (ok && drift >= -0x1000 && drift <= 0x1000 && exact > bestExact)
            {
                bestIdx = static_cast<int>(i);
                bestExact = exact;
                bestDrift = drift;
            }
        }
        if (bestIdx < 0 || bestExact < 20)
        {
            LOG_INFO("[GenshinFsr2] DetectMethodRvas: no match (bestExact={})", bestExact);
            return false;
        }

        // 4) idx19=ConfigureJitteredProjectionMatrix, idx24=UpdateCommandBuffer,
        //    idx25=Render.
        out.render = rvas[bestIdx + 25];
        out.update_cmd_buffer = rvas[bestIdx + 24];
        out.camera = rvas[bestIdx + 19];

        LOG_INFO("[GenshinFsr2] DetectMethodRvas: render=0x{:X} ucb=0x{:X} camera=0x{:X} exact={} drift={}",
                 out.render, out.update_cmd_buffer, out.camera, bestExact, bestDrift);
        return true;
    }

    bool VerifyPrologues(std::uint64_t exeBase, const Rvas& rvas)
    {
        if (exeBase == 0 || rvas.render == 0)
            return false;
        const auto* render = reinterpret_cast<const std::uint8_t*>(exeBase + rvas.render);
        const auto* ucb = reinterpret_cast<const std::uint8_t*>(exeBase + rvas.update_cmd_buffer);
        if (std::memcmp(render, k_render_head, sizeof(k_render_head)) != 0)
            return false;
        if (ucb >= render || render - ucb != static_cast<std::ptrdiff_t>(rvas.render - rvas.update_cmd_buffer))
            return false;
        if (std::memcmp(ucb, k_ucb_head, sizeof(k_ucb_head)) != 0)
            return false;
        return true;
    }

    bool Install(std::uint64_t exeBase, const Rvas& rvas, const char** outReason)
    {
        if (outReason)
            *outReason = nullptr;
        if (g_installed.load(std::memory_order_relaxed))
            return true;
        if (exeBase == 0 || rvas.render == 0)
        {
            if (outReason)
                *outReason = "bad_rva";
            return false;
        }

        g_render = reinterpret_cast<std::uint8_t*>(exeBase + rvas.render);

        if (std::memcmp(g_render, k_render_head, sizeof(k_render_head)) != 0)
        {
            g_render = nullptr;
            if (outReason)
                *outReason = "render_prologue_mismatch";
            return false;
        }

        // Stub: 10 bytes (mov rax,call) + 12 original + 12 (mov rax,jmp) = 34 bytes
        g_stub = reinterpret_cast<std::uint8_t*>(VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (g_stub == nullptr)
        {
            g_render = nullptr;
            if (outReason)
                *outReason = "alloc_failed";
            return false;
        }

        // Save original prologue BEFORE building the stub (stub embeds it).
        std::memcpy(g_saved, g_render, k_patch_len);
        build_stub(g_stub, g_render, g_saved);

        DWORD oldProtect = 0;
        if (!VirtualProtect(g_render, k_patch_len, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            VirtualFree(g_stub, 0, MEM_RELEASE);
            g_stub = nullptr;
            g_render = nullptr;
            if (outReason)
                *outReason = "virtualprotect_failed";
            return false;
        }

        build_jmp_patch(g_render, k_patch_len, reinterpret_cast<std::uint64_t>(g_stub));
        VirtualProtect(g_render, k_patch_len, oldProtect, &oldProtect);
        FlushInstructionCache(GetCurrentProcess(), g_render, k_patch_len);

        {
            std::lock_guard lock(g_params_mutex);
            g_params = {};
        }
        g_render_calls.store(0, std::memory_order_relaxed);
        g_generation.store(0, std::memory_order_relaxed);
        g_installed.store(true, std::memory_order_release);

        LOG_INFO("[GenshinFsr2] IL2CPP observe hook installed at 0x{:X}", (std::uint64_t) g_render);
        return true;
    }

    void Uninstall()
    {
        if (!g_installed.load(std::memory_order_relaxed))
            return;
        if (g_render != nullptr)
        {
            DWORD oldProtect = 0;
            if (VirtualProtect(g_render, k_patch_len, PAGE_EXECUTE_READWRITE, &oldProtect))
            {
                std::memcpy(g_render, g_saved, k_patch_len);
                VirtualProtect(g_render, k_patch_len, oldProtect, &oldProtect);
                FlushInstructionCache(GetCurrentProcess(), g_render, k_patch_len);
            }
        }
        if (g_stub != nullptr)
        {
            VirtualFree(g_stub, 0, MEM_RELEASE);
            g_stub = nullptr;
        }
        g_render = nullptr;
        g_installed.store(false, std::memory_order_release);
        LOG_INFO("[GenshinFsr2] IL2CPP observe hook uninstalled");
    }

    bool IsInstalled()
    {
        return g_installed.load(std::memory_order_relaxed);
    }

    CapturedParams LastParams()
    {
        std::lock_guard lock(g_params_mutex);
        return g_params;
    }

    std::uint64_t RenderCallCount()
    {
        return g_render_calls.load(std::memory_order_relaxed);
    }
} // namespace Il2CppFsr2Locator
