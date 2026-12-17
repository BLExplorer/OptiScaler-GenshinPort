#include "pch.h"
#include "TransparentJitterHook.h"

#include "Logger.h"

#include <atomic>
#include <cstring>

namespace GenshinTransparentJitter
{
namespace
{
// 16-byte absolute jump (48 B8 <stub> FF E0) + 0x90 padding.
constexpr std::size_t k_patch_len = 16;
constexpr std::size_t k_stub_len = 96;

// Anchor: FFX_FSR2.ConfigureJitteredProjectionMatrix prologue (14 bytes).
//   push r15; push r14; push rsi; push rdi; push rbx; sub rsp,0x140
constexpr std::size_t k_camera_head_len = 14;
constexpr std::uint8_t k_camera_head[k_camera_head_len] = {
    0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53,
    0x48, 0x81, 0xEC, 0x40, 0x01, 0x00, 0x00,
};

// Callee prologue signatures. Both share the first 10 bytes, diverge at byte 10:
//   Matrix4x4 setter: 48 8B FA = mov rdi,rdx
//   bool setter:      0F B6 FA = movzx edi,dl   (the one we want)
constexpr std::size_t k_matrix_head_len = 16;
constexpr std::uint8_t k_matrix_setter_head[k_matrix_head_len] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xEC, 0x20, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0xD9,
};
constexpr std::size_t k_bool_head_len = 19;
constexpr std::uint8_t k_bool_setter_head[k_bool_head_len] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20,
    0x0F, 0xB6, 0xFA, 0x48, 0x8B, 0xD9, 0x48, 0x85, 0xC9,
};

constexpr std::uint32_t k_scan_window = 0x1000;

std::uint8_t* g_target = nullptr;
std::uint8_t g_saved[k_patch_len]{};
std::uint8_t* g_stub = nullptr;
std::atomic_bool g_active {false};
std::atomic_uint64_t g_calls {0};
std::atomic_bool g_saw_false {false};
std::atomic_bool g_saw_true {false};
std::atomic_uint64_t g_overridden {0};
std::atomic<std::uint8_t> g_force {0};

void write_u64(std::uint8_t* dst, std::uint64_t value)
{
    std::memcpy(dst, &value, 8);
}

void build_jmp_patch(std::uint8_t* patch, std::size_t len, const std::uint8_t* stub)
{
    std::memset(patch, 0x90, len);
    patch[0] = 0x48;
    patch[1] = 0xB8;
    write_u64(patch + 2, reinterpret_cast<std::uint64_t>(stub));
    patch[10] = 0xFF;
    patch[11] = 0xE0;
}

// SEH-guarded compare: candidate RVA may land on an uncommitted page if the
// game version doesn't match. No C++ objects needing unwinding in this function.
bool safe_head_match(const std::uint8_t* p, const std::uint8_t* expected, std::size_t n)
{
    __try
    {
        return std::memcmp(p, expected, n) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Parse the constant bool argument in the call's prefix (diagnostic only).
int parse_callsite_imm(const std::uint8_t* code, std::size_t call_offset)
{
    if (call_offset >= 2 && (code[call_offset - 2] == 0x31 || code[call_offset - 2] == 0x33) &&
        code[call_offset - 1] == 0xD2)
        return 0;
    if (call_offset >= 2 && code[call_offset - 2] == 0xB2)
        return static_cast<int>(code[call_offset - 1]);
    if (call_offset >= 5 && code[call_offset - 5] == 0xBA)
    {
        std::int32_t imm = 0;
        std::memcpy(&imm, code + call_offset - 4, 4);
        return static_cast<int>(imm);
    }
    return -1;
}

// Called by stub (rcx = Camera*, rdx = original bool raw). Read-only w.r.t camera.
// Return value = what the stub forwards in rdx: original (force=0) or 1 (force=1).
// MUST NOT log: invoked at least once per frame.
__declspec(noinline) std::uint64_t on_flag_setter_enter(void* camera_ptr, std::uint64_t value_raw)
{
    (void) camera_ptr;
    const std::uint8_t value = static_cast<std::uint8_t>(value_raw & 0xFFu);
    const bool force = g_force.load(std::memory_order_relaxed) != 0;
    const std::uint64_t forwarded = force ? 1ull : value_raw;

    if (force && value == 0)
        g_overridden.fetch_add(1, std::memory_order_relaxed);
    g_calls.fetch_add(1, std::memory_order_relaxed);
    if (value != 0)
        g_saw_true.store(true, std::memory_order_relaxed);
    else
        g_saw_false.store(true, std::memory_order_relaxed);
    return forwarded;
}

// Locate the bool setter inside the anchor function body.
bool locate_flag_setter(const std::uint8_t* image, std::uint64_t image_size,
                        std::uint32_t camera_rva, std::uint32_t scan_window,
                        std::uint32_t* out_setter_rva, int* out_callsite_imm)
{
    if (out_setter_rva != nullptr)
        *out_setter_rva = 0;
    if (out_callsite_imm != nullptr)
        *out_callsite_imm = -1;

    if (image == nullptr || camera_rva == 0 || image_size == 0 || camera_rva >= image_size || scan_window == 0)
        return false;

    const std::uint64_t available = image_size - camera_rva;
    const std::uint64_t window = scan_window < available ? scan_window : available;
    if (window < 8)
        return false;

    const std::uint8_t* code = image + camera_rva;
    const std::size_t limit = static_cast<std::size_t>(window);

    struct CallSite
    {
        std::size_t offset = 0;
        std::uint32_t target = 0;
        int imm = -1;
        bool matrix = false;
        bool boolean = false;
    };
    constexpr std::size_t k_max_calls = 64;
    CallSite sites[k_max_calls]{};
    std::size_t site_count = 0;

    for (std::size_t i = 0; i + 5 <= limit && site_count < k_max_calls; ++i)
    {
        if (code[i] != 0xE8)
            continue;
        std::int32_t rel = 0;
        std::memcpy(&rel, code + i + 1, 4);
        const std::int64_t target =
            static_cast<std::int64_t>(camera_rva) + static_cast<std::int64_t>(i) + 5 + rel;
        if (target < 0 || static_cast<std::uint64_t>(target) + k_bool_head_len > image_size)
            continue;
        const auto* p = image + static_cast<std::uint64_t>(target);
        CallSite& site = sites[site_count];
        site.offset = i;
        site.target = static_cast<std::uint32_t>(target);
        site.imm = parse_callsite_imm(code, i);
        if (safe_head_match(p, k_bool_setter_head, k_bool_head_len))
            site.boolean = true;
        else if (safe_head_match(p, k_matrix_setter_head, k_matrix_head_len))
            site.matrix = true;
        else
            continue;
        ++site_count;
    }

    // Tier 1: exactly one bool-shaped call site.
    std::size_t bool_count = 0;
    const CallSite* only_bool = nullptr;
    for (std::size_t i = 0; i < site_count; ++i)
    {
        if (!sites[i].boolean)
            continue;
        ++bool_count;
        only_bool = &sites[i];
    }
    if (bool_count == 1)
    {
        *out_setter_rva = only_bool->target;
        *out_callsite_imm = only_bool->imm;
        return true;
    }
    if (bool_count == 0)
        return false;

    // Tier 2: multiple candidates -> keep the one right after a Matrix4x4 setter
    // with a compile-time constant bool argument (the `= false` source line).
    const CallSite* picked = nullptr;
    std::size_t picked_count = 0;
    for (std::size_t i = 0; i < site_count; ++i)
    {
        const CallSite& candidate = sites[i];
        if (!candidate.boolean || (candidate.imm != 0 && candidate.imm != 1))
            continue;
        bool follows_matrix = false;
        for (std::size_t j = 0; j < site_count; ++j)
        {
            if (!sites[j].matrix)
                continue;
            if (candidate.offset > sites[j].offset && candidate.offset - sites[j].offset <= 24)
            {
                follows_matrix = true;
                break;
            }
        }
        if (!follows_matrix)
            continue;
        ++picked_count;
        picked = &candidate;
    }
    if (picked_count != 1)
        return false;

    *out_setter_rva = picked->target;
    *out_callsite_imm = picked->imm;
    return true;
}

// Build stub: save rcx -> call observer -> restore rcx, rdx = observer result ->
// replay original 16 bytes -> jump to target+16.
// Save slot at [rsp+0x20] (after shadow space; +0x18 would be overwritten by callee).
void build_flag_stub(std::uint8_t* stub)
{
    constexpr std::size_t k_needed = 4 + 5 + 10 + 2 + 5 + 3 + 4 + k_patch_len + 10 + 2;
    static_assert(k_needed <= k_stub_len, "stub too large");
    const std::uint64_t observer = reinterpret_cast<std::uint64_t>(&on_flag_setter_enter);
    const std::uint64_t target = reinterpret_cast<std::uint64_t>(g_target);
    std::size_t p = 0;

    // sub rsp, 0x38
    stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xEC; stub[p++] = 0x38;
    // mov [rsp+0x20], rcx
    stub[p++] = 0x48; stub[p++] = 0x89; stub[p++] = 0x4C; stub[p++] = 0x24; stub[p++] = 0x20;
    // mov rax, observer ; call rax
    stub[p++] = 0x48; stub[p++] = 0xB8; write_u64(stub + p, observer); p += 8;
    stub[p++] = 0xFF; stub[p++] = 0xD0;
    // mov rcx, [rsp+0x20]
    stub[p++] = 0x48; stub[p++] = 0x8B; stub[p++] = 0x4C; stub[p++] = 0x24; stub[p++] = 0x20;
    // mov rdx, rax
    stub[p++] = 0x48; stub[p++] = 0x89; stub[p++] = 0xC2;
    // add rsp, 0x38
    stub[p++] = 0x48; stub[p++] = 0x83; stub[p++] = 0xC4; stub[p++] = 0x38;
    // original 16-byte prologue
    std::memcpy(stub + p, g_saved, k_patch_len);
    p += k_patch_len;
    // mov rax, target+16 ; jmp rax
    stub[p++] = 0x48; stub[p++] = 0xB8;
    write_u64(stub + p, target + k_patch_len);
    p += 8;
    stub[p++] = 0xFF; stub[p++] = 0xE0;
    while (p < k_stub_len)
        stub[p++] = 0x90;
}

} // namespace

bool Install(std::uint64_t exeBase, const Config& cfg, const char** outReason)
{
    const auto fail = [outReason](const char* r) {
        if (outReason != nullptr)
            *outReason = r;
        return false;
    };
    if (outReason != nullptr)
        *outReason = nullptr;

    if (!cfg.force)
        return fail("disabled");
    if (g_active.load(std::memory_order_relaxed))
        return true;
    if (exeBase == 0 || cfg.cameraRva == 0)
        return fail("bad_rva");
    if (cfg.imageSize == 0 || cfg.cameraRva >= cfg.imageSize)
        return fail("bad_image_size");

    const auto* base = reinterpret_cast<const std::uint8_t*>(exeBase);
    // Anchor prologue check (SEH-guarded: RVA may be on an uncommitted page).
    if (!safe_head_match(base + cfg.cameraRva, k_camera_head, k_camera_head_len))
        return fail("camera_prologue_mismatch");

    std::uint32_t setterRva = 0;
    int callsiteImm = -1;
    if (!locate_flag_setter(base, cfg.imageSize, cfg.cameraRva, k_scan_window, &setterRva, &callsiteImm))
        return fail("flag_setter_not_found");

    auto* target = const_cast<std::uint8_t*>(base) + setterRva;
    // Re-check right before patching.
    if (!safe_head_match(target, k_bool_setter_head, k_patch_len))
        return fail("flag_setter_prologue_mismatch");

    DWORD oldProtect = 0;
    if (!VirtualProtect(target, k_patch_len, PAGE_EXECUTE_READWRITE, &oldProtect))
        return fail("protect_failed");
    std::memcpy(g_saved, target, k_patch_len);

    g_stub = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, k_stub_len, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (g_stub == nullptr)
    {
        DWORD ignored = 0;
        VirtualProtect(target, k_patch_len, oldProtect, &ignored);
        return fail("alloc_failed");
    }

    g_target = target;
    build_flag_stub(g_stub);

    std::uint8_t patch[k_patch_len]{};
    build_jmp_patch(patch, k_patch_len, g_stub);
    std::memcpy(target, patch, k_patch_len);
    VirtualProtect(target, k_patch_len, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), target, k_patch_len);

    g_force.store(1, std::memory_order_relaxed);
    g_active.store(true, std::memory_order_release);

    LOG_INFO("[GenshinTJ] installed setter_rva=0x{:x} callsite_imm={} camera_rva=0x{:x} force=1",
             static_cast<unsigned>(setterRva), callsiteImm, static_cast<unsigned>(cfg.cameraRva));
    return true;
}

void Shutdown()
{
    if (!g_active.exchange(false, std::memory_order_acq_rel))
        return;
    if (g_target == nullptr || g_stub == nullptr)
        return;

    // Restore only if the bytes are still OUR jmp (don't clobber another plugin).
    std::uint8_t expected[k_patch_len]{};
    build_jmp_patch(expected, k_patch_len, g_stub);
    if (std::memcmp(g_target, expected, k_patch_len) == 0)
    {
        DWORD oldProtect = 0;
        if (VirtualProtect(g_target, k_patch_len, PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            std::memcpy(g_target, g_saved, k_patch_len);
            VirtualProtect(g_target, k_patch_len, oldProtect, &oldProtect);
            FlushInstructionCache(GetCurrentProcess(), g_target, k_patch_len);
        }
    }
    // Stub intentionally leaked: a thread could still be executing inside it.
    g_target = nullptr;
    g_stub = nullptr;

    LOG_INFO("[GenshinTJ] stats calls={} overridden={} saw_false={} saw_true={}",
             static_cast<unsigned long long>(g_calls.load(std::memory_order_relaxed)),
             static_cast<unsigned long long>(g_overridden.load(std::memory_order_relaxed)),
             g_saw_false.load(std::memory_order_relaxed) ? 1 : 0,
             g_saw_true.load(std::memory_order_relaxed) ? 1 : 0);
    g_force.store(0, std::memory_order_relaxed);
}

bool IsActive()
{
    return g_active.load(std::memory_order_relaxed);
}

std::uint64_t ObservedCount()
{
    return g_calls.load(std::memory_order_relaxed);
}

std::uint64_t OverriddenCount()
{
    return g_overridden.load(std::memory_order_relaxed);
}

bool SawFalse()
{
    return g_saw_false.load(std::memory_order_relaxed);
}

bool SawTrue()
{
    return g_saw_true.load(std::memory_order_relaxed);
}

} // namespace GenshinTransparentJitter
