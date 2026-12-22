#include "pch.h"
#include "Amdxc64_Hooks.h"

#include <fsr4/FSR4DriverProviderDx12.h>
#include <ffx_antilag2_dx12.h>
#include <framegen/IFGFeature.h>
#include <proxies/KernelBase_Proxy.h>
#include <proxies/Ntdll_Proxy.h>
#include <low_latency/input/input_antilag2.h>
#include <low_latency/low_latency_tech/ll_antilag2.h>
#include <mutex>
#include <misc/IdentifyGpu.h>
#include <wrapped/wrapped_swapchain.h>

#include <algorithm>
#include <iterator>
#include <psapi.h>
#include <dxgi.h>

#pragma intrinsic(_ReturnAddress)

#pragma endregion

// The module a function belongs to, to tell a real DXGI swapchain from a library's own swapchain class
static HMODULE ModuleOfCode(const void* address)
{
    HMODULE module = nullptr;

    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR) address, &module))
        return module;

    return nullptr;
}

// The module that owns an address, as a short name for the log
static const char* ModuleNameOfAddress(void* address)
{
    static thread_local char buffer[MAX_PATH] {};

    HMODULE module = ModuleOfCode(address);

    if (module == nullptr)
        return "?";

    wchar_t path[MAX_PATH] {};

    if (GetModuleFileNameW(module, path, MAX_PATH) == 0)
        return "?";

    const wchar_t* name = wcsrchr(path, L'\\');
    name = name != nullptr ? name + 1 : path;

    WideCharToMultiByte(CP_UTF8, 0, name, -1, buffer, MAX_PATH, nullptr, nullptr);

    return buffer;
}

// The hooked amdxc64 is the first one loaded, with two GPUs of a vendor it can belong to the other driver package.
// A device only works with the extension of its own driver, which is loaded by d3d12 from its driver package
static PFN_AmdExtD3DCreateInterface CreateInterfaceOf(IUnknown* pOuter)
{
    ID3D12Device* device = nullptr;
    if (pOuter == nullptr || FAILED(pOuter->QueryInterface(IID_PPV_ARGS(&device))))
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    auto luid = device->GetAdapterLuid();
    device->Release();

    std::filesystem::path store;
    for (const auto& gpu : IdentifyGpu::getAllGpus())
    {
        if (IsEqualLUID(gpu.luid, luid))
            store = gpu.driverStore;
    }

    // A silent fallback is the exact failure this whole function exists for: the hooked module answers S_OK
    // to everything and never holds a microsecond, which looks like a working setup in every log line that
    // follows. Say it out loud instead.
    auto warnFallback = [](const char* reason) {
        static std::once_flag warned;
        std::call_once(warned, [&] {
            LOG_WARN("amdxc64 of the device's driver package not used ({}), falling back to the hooked module. "
                     "Its extensions answer S_OK without doing anything",
                     reason);
        });
    };

    if (store.empty())
    {
        warnFallback("no driver package known for this device");
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;
    }

    auto module = KernelBaseProxy::GetModuleHandleW_()((store / L"amdxc64.dll").c_str());

    if (module == nullptr)
    {
        warnFallback("the driver package's amdxc64.dll is not loaded");
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;
    }

    // The export of the hooked module would call the hook again. Not a problem, it is the right file then
    if (module == Amdxc64Hooks::moduleAmdxc64)
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;

    auto createInterface = reinterpret_cast<PFN_AmdExtD3DCreateInterface>(
        KernelBaseProxy::GetProcAddress_()(module, "AmdExtD3DCreateInterface"));

    if (createInterface == nullptr)
    {
        warnFallback("the driver package has no AmdExtD3DCreateInterface export");
        return Amdxc64Hooks::o_AmdExtD3DCreateInterface;
    }

    static std::once_flag logOnce;
    std::call_once(logOnce, [&] { LOG_INFO(L"Using amdxc64 of the device's driver: {}", store.wstring()); });

    return createInterface;
}

PFN_AmdExtD3DCreateInterface Amdxc64Hooks::CreateInterfaceForDevice(IUnknown* pOuter) { return CreateInterfaceOf(pOuter); }

HRESULT Amdxc64Hooks::CreateFlipMeter(ID3D12Device* device, IUnknown* swapChain, IAmdExtFlipMeter** flipMeter)
{
    *flipMeter = nullptr;

    auto createInterface = CreateInterfaceOf(device);
    if (createInterface == nullptr)
        return E_NOINTERFACE;

    IAmdExtD3DFactory* factory = nullptr;
    auto result = createInterface(device, __uuidof(IAmdExtD3DFactory), (void**) &factory);
    if (FAILED(result))
        return result;

    result = factory->CreateInterface(swapChain, __uuidof(IAmdExtFlipMeter), (void**) flipMeter);
    factory->Release();

    return result;
}

struct AmdExtD3DFactory : public IAmdExtD3DFactory
{
    IAmdExtD3DFactory* real = nullptr;
    std::atomic<ULONG> refCount = 1;

    bool linux = false;
    FSR4Support fsr4Support {};
    FSR4Support realFsr4Support {};
    bool fsr4ForcedSupport = false;

    HRESULT STDMETHODCALLTYPE CreateInterface(IUnknown* pOuter, REFIID riid, void** ppvObject) override
    {
        if (riid == __uuidof(IAmdExtD3DShaderIntrinsics))
        {
            // The driver makes a new object for each request, the caller owns it and releases it
            if (!linux && real != nullptr && SUCCEEDED(real->CreateInterface(pOuter, riid, ppvObject)) &&
                *ppvObject != nullptr)
            {
                LOG_INFO("IAmdExtD3DShaderIntrinsics queried, returning the one from the driver");
                return S_OK;
            }

            if (Amdxc64Hooks::amdExtD3DShaderIntrinsics == nullptr)
                Amdxc64Hooks::amdExtD3DShaderIntrinsics = new AmdExtD3DShaderIntrinsics();

            *ppvObject = Amdxc64Hooks::amdExtD3DShaderIntrinsics;

            LOG_INFO("Custom IAmdExtD3DShaderIntrinsics queried, returning custom AmdExtD3DShaderIntrinsics");

            return S_OK;
        }
        // TODO: Implementation too incomplete to always enable it
        else if (riid == __uuidof(IAmdExtD3DDevice8) && (linux || fsr4ForcedSupport))
        {
            if (Amdxc64Hooks::amdExtD3DDevice8 == nullptr)
            {
                Amdxc64Hooks::amdExtD3DDevice8 = new AmdExtD3DDevice8();
                Amdxc64Hooks::amdExtD3DDevice8->fsr4Support = fsr4Support;
                Amdxc64Hooks::amdExtD3DDevice8->realFsr4Support = realFsr4Support;
            }

            *ppvObject = Amdxc64Hooks::amdExtD3DDevice8;

            LOG_INFO("Custom IAmdExtD3DDevice8 queried, returning custom AmdExtD3DDevice8");

            return S_OK;
        }
        else if (real != nullptr)
        {
            return real->CreateInterface(pOuter, riid, ppvObject);
        }

        return E_NOINTERFACE;
    }

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppvObject) override
    {
        if (ppvObject == nullptr)
            return E_POINTER;

        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAmdExtD3DFactory))
        {
            AddRef();
            *ppvObject = this;
            return S_OK;
        }

        if (real != nullptr)
            return real->QueryInterface(riid, ppvObject);

        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG __stdcall AddRef(void) override { return ++refCount; }
    ULONG __stdcall Release(void) override
    {
        auto result = --refCount;

        if (result == 0)
        {
            if (real != nullptr)
                real->Release();

            delete this;
        }

        return result;
    }
};

void Amdxc64Hooks::Init()
{
    if (o_AmdExtD3DCreateInterface != nullptr)
        return;

    LOG_DEBUG("");

    moduleAmdxc64 = KernelBaseProxy::GetModuleHandleW_()(L"amdxc64.dll");

    if (moduleAmdxc64 == nullptr && !Config::Instance()->Fsr4DoNotLoadAmdxc64.value_or_default())
        moduleAmdxc64 = NtdllProxy::LoadLibraryExW_Ldr(L"amdxc64.dll", NULL, 0);

    if (moduleAmdxc64 != nullptr)
    {
        // Pin the dll so that our hooks stay valid, mainly for Linux
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"amdxc64.dll", &moduleAmdxc64);

        wchar_t amdxc64Path[MAX_PATH] {};
        GetModuleFileNameW(moduleAmdxc64, amdxc64Path, MAX_PATH);
        LOG_INFO(L"amdxc64.dll loaded from {}", amdxc64Path);

        static std::mutex initMutex;
        std::scoped_lock lock(initMutex);

        if (o_AmdExtD3DCreateInterface != nullptr)
            return;

        o_AmdExtD3DCreateInterface = (PFN_AmdExtD3DCreateInterface) KernelBaseProxy::GetProcAddress_()(
            moduleAmdxc64, "AmdExtD3DCreateInterface");

        if (o_AmdExtD3DCreateInterface != nullptr)
        {
            LOG_DEBUG("Hooking AmdExtD3DCreateInterface");
            DetourTransactionBegin();
            DetourUpdateThread(GetCurrentThread());
            DetourAttach(&(PVOID&) o_AmdExtD3DCreateInterface, hkAmdExtD3DCreateInterface);

            auto detourResult = DetourTransactionCommit();
            if (detourResult != NO_ERROR)
            {
                LOG_ERROR("Failed to attach detour: {:X}", detourResult);
                o_AmdExtD3DCreateInterface = nullptr;
            }
        }
    }
    else
    {
        LOG_INFO("Failed to load amdxc64.dll");
    }
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkAmdExtD3DCreateInterface(IUnknown* pOuter, REFIID riid, void** ppvObject)
{
    // We need to know D3D12 capabilities by now, one of them being FSR 4
    IdentifyGpu::updateD3d12Capabilities();

    const auto primaryGpu = IdentifyGpu::getPrimaryGpu();
    const bool runFsr4Upgrade = primaryGpu.fsr4Support != FSR4Support::None;

    // Proton bleeding edge ships amdxc64 that is missing some required functions
    if (runFsr4Upgrade && riid == __uuidof(IAmdExtD3DFactory))
    {
        // Required for the custom AmdExtFfxApi, lack of it triggers visual glitches
        auto factory = new AmdExtD3DFactory();
        factory->linux = State::Instance().isRunningOnLinux;
        factory->fsr4Support = primaryGpu.fsr4Support;
        factory->realFsr4Support = primaryGpu.realFsr4Support;
        factory->fsr4ForcedSupport = primaryGpu.fsr4ForcedSupport;

        if (o_AmdExtD3DCreateInterface != nullptr &&
            FAILED(CreateInterfaceOf(pOuter)(pOuter, riid, (void**) &factory->real)))
        {
            factory->real = nullptr;
        }

        if (factory->real != nullptr)
            HookFactory(factory->real);

        LOG_INFO("IAmdExtD3DFactory queried, returning custom AmdExtD3DFactory: {:X}, real: {:X}", (size_t) factory,
                 (size_t) factory->real);

        *ppvObject = factory;

        return S_OK;
    }

    else if (runFsr4Upgrade && riid == __uuidof(IAmdExtFfxApi))
    {
        if (amdExtFfxApi == nullptr)
        {
            amdExtFfxApi = new AmdExtFfxApi();
            amdExtFfxApi->realFsr4Support = primaryGpu.realFsr4Support;
        }

        // Return custom one
        *ppvObject = amdExtFfxApi;

        LOG_INFO("IAmdExtFfxApi queried, returning custom AmdExtFfxApi");

        return S_OK;
    }

    else if (riid == IID_IAmdExtAntiLagApi && giveGameAl2Proxy)
    {
        if (amdExtAntiLagApi == nullptr)
            amdExtAntiLagApi = new AmdExtAntiLagApi();

        // The game's device, AL2 is initialized before the swapchain sets currentD3D12Device
        if (pOuter != nullptr)
        {
            ID3D12Device* device = nullptr;
            if (SUCCEEDED(pOuter->QueryInterface(IID_PPV_ARGS(&device))) && device != nullptr)
            {
                amdExtAntiLagApi->device = device;
                device->Release();
            }
        }

        // Return custom one
        *ppvObject = amdExtAntiLagApi;

        LOG_INFO("Providing the game with AL2 proxy, AL2 inputs should be avaliable");

        return S_OK;
    }

    else if (o_AmdExtD3DCreateInterface != nullptr)
    {
        auto result = CreateInterfaceOf(pOuter)(pOuter, riid, ppvObject);

        // The FSR 4 support checks of the FFX SDK and the driver rely on these
        if (FAILED(result))
        {
            wchar_t iid[40] {};
            StringFromGUID2(riid, iid, 40);
            LOG_WARN(L"AmdExtD3DCreateInterface {} failed: {:X}", iid, (UINT) result);
        }

        if (SUCCEEDED(result) && riid == __uuidof(IAmdExtD3DFactory) && *ppvObject != nullptr)
            HookFactory((IAmdExtD3DFactory*) *ppvObject);

        return result;
    }

    return E_NOINTERFACE;
}

void Amdxc64Hooks::HookFactory(IAmdExtD3DFactory* factory)
{
    static std::mutex installMutex;
    std::scoped_lock lock(installMutex);

    if (o_FactoryCreateInterface != nullptr)
        return;

    auto vtable = *(void***) factory;
    o_FactoryCreateInterface = (PFN_AmdExtD3DFactory_CreateInterface) vtable[3];

    LOG_DEBUG("Hooking IAmdExtD3DFactory::CreateInterface");
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&(PVOID&) o_FactoryCreateInterface, hkFactoryCreateInterface);

    auto detourResult = DetourTransactionCommit();
    if (detourResult != NO_ERROR)
    {
        LOG_ERROR("Failed to attach detour: {:X}", detourResult);
        o_FactoryCreateInterface = nullptr;
    }
}

void Amdxc64Hooks::HookFlipMeter(IAmdExtFlipMeter* flipMeter)
{
    static std::mutex installMutex;
    std::scoped_lock lock(installMutex);

    if (o_FlipMeterSetConfig != nullptr)
        return;

    auto vtable = *(void***) flipMeter;
    o_FlipMeterRelease = (PFN_AmdExtFlipMeter_Release) vtable[2];
    o_FlipMeterGetCaps = (PFN_AmdExtFlipMeter_Caps) vtable[3];
    o_FlipMeterSetConfig = (PFN_AmdExtFlipMeter_Config) vtable[4];
    o_FlipMeterGetConfig = (PFN_AmdExtFlipMeter_Config) vtable[5];
    o_FlipMeterPresent = (PFN_AmdExtFlipMeter_Present) vtable[6];

    LOG_DEBUG("Hooking IAmdExtFlipMeter");
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&(PVOID&) o_FlipMeterRelease, hkFlipMeterRelease);
    DetourAttach(&(PVOID&) o_FlipMeterGetCaps, hkFlipMeterGetCaps);
    DetourAttach(&(PVOID&) o_FlipMeterSetConfig, hkFlipMeterSetConfig);
    DetourAttach(&(PVOID&) o_FlipMeterGetConfig, hkFlipMeterGetConfig);
    DetourAttach(&(PVOID&) o_FlipMeterPresent, hkFlipMeterPresent);

    auto detourResult = DetourTransactionCommit();
    if (detourResult != NO_ERROR)
    {
        LOG_ERROR("Failed to attach detour: {:X}", detourResult);
        o_FlipMeterRelease = nullptr;
        o_FlipMeterSetConfig = nullptr;
        o_FlipMeterGetConfig = nullptr;
        o_FlipMeterPresent = nullptr;
    }
}

// The caps are what the driver says it can do, and FSR reads them before it asks for a mode. Two bits of
// the supported modes lift the requirement that the window has to be the fullscreen app flipped to the
// display's main plane - which a windowed or borderless game never is, and which is why the driver answers
// every SetConfig with mode Off there. 0x08 is AmdExtFlipMeterCaps_DoNotEnable (FSR then never enables),
// 0x10 only lifts the requirement, so 0x10 is the one worth adding when the mode is pinned from the ini.
HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterGetCaps(IAmdExtFlipMeter* This, uint32_t index,
                                                          AmdExtFlipMeterCaps* caps, uint32_t capsSize)
{
    const auto result = o_FlipMeterGetCaps(This, index, caps, capsSize);

    if (SUCCEEDED(result) && caps != nullptr && capsSize >= sizeof(AmdExtFlipMeterCaps))
    {
        static std::atomic<uint32_t> logged { 0xFFFFFFFF };

        if (logged.exchange(caps->supportedModes) != caps->supportedModes)
            LOG_INFO("Flip meter caps: supported modes {:X}, max generated frames {}, status {}", caps->supportedModes,
                     caps->maxGeneratedFrames, caps->status);

        if (Config::Instance()->GenshinFlipMeterLiftWindow.value_or_default())
            caps->supportedModes |= 0x10;
    }

    return result;
}

HRESULT Amdxc64Hooks::SetFlipMeterConfig(IAmdExtFlipMeter* flipMeter, const AmdExtFlipMeterConfig& requested,
                                         AmdExtFlipMeterConfig* applied)
{
    // Modify a copy so FSR keeps its requested state and doesn't try to re-apply it
    auto config = requested;
    std::string_view reason = "as FSR asked";
    if (Config::Instance()->FSRFGDisableFlipMetering.value_or_default())
    {
        config.mode = AmdExtFlipMeterMode_Off;
        reason = "FSRFG.DisableFlipMetering is on";
    }
    else
    {
        // What the driver is asked for can be pinned from the ini to compare the pacers without a
        // rebuild. Mode 2 is the DirectCapture pacer and needs the target QPC, mode 1 the KMD flip
        // timer, which spaces the generated frames by framesLeft alone
        const auto forced = Config::Instance()->GenshinFlipMeterMode.value_or_default();

        if (forced >= AmdExtFlipMeterMode_Off && forced <= AmdExtFlipMeterMode_FixedRate && (uint32_t) forced != requested.mode)
        {
            config.mode = (uint32_t) forced;
            reason = "pinned by Inputs.GenshinFlipMeterMode";
        }
    }

    const auto askedMode = config.mode;
    auto result = o_FlipMeterSetConfig(flipMeter, &config);

    // config is an in/out parameter: what is in it now is what the driver applied, not what was asked.
    // They differ whenever the driver refuses, which is exactly what happens on a windowed game - the mode
    // it applies then is Off whatever FSR or this hook asks for.
    LOG_INFO("Flip meter: FSR asked mode {}, we asked {} ({}), driver applied {}, generated frames {}, flags {:X}, "
             "pacer {}, status {}, result {:X}",
             requested.mode, askedMode, reason, config.mode, config.generatedFrames, config.flags, config.pacerType,
             config.status, (UINT) result);

    if (applied != nullptr)
        *applied = config;

    if (SUCCEEDED(result))
        State::Instance().amdFlipMeterMode = config.mode;

    // A new config starts a new pacing sequence, what was measured for the old one doesn't apply
    {
        std::scoped_lock lock(flipMeterFeedMutex);

        auto& feed = flipMeterFeed;
        feed.enabled = SUCCEEDED(result) && config.mode != AmdExtFlipMeterMode_Off;
        feed.generated = config.mode != AmdExtFlipMeterMode_Off ? std::max(config.generatedFrames, 1u) : 1u;
        feed.flipIndex = 0;
        feed.currentFlips = 0;
        feed.plannedFlips = config.mode != AmdExtFlipMeterMode_Off ? feed.generated + 1 : 1;
        feed.lastAppFrameFlips = 0;
        feed.presentCount = 0;
        feed.lastPresentQpc = 0;
        feed.lastAppFrameQpc = 0;
        feed.averageFrameQpc = 0;
        feed.lastTargetQpc = 0;
        feed.badPresents = 0;
        flipMeterAppFramePending = false;

        // The rhythm and the samples start over with the new config
        feed.lastPresentId = 0;
        feed.hasPresentId = false;
        feed.generatedThisFrame = 0;
        feed.anchorQpc = 0;
        feed.statWindowStart = 0;
        feed.statFlips = 0;
        feed.statAppFrames = 0;
        feed.statAheadSum = 0;
        feed.statLate = 0;
    }

    return result;
}

void Amdxc64Hooks::HookFlipMeterSwapChain(IUnknown* swapChain)
{
    if (swapChain == nullptr)
        return;

    // FSR made a meter for another swapchain than the one hooked before, only the object changes, the
    // presents are detoured once on their shared implementation
    if (o_FlipMeterSCPresent != nullptr)
    {
        if ((IUnknown*) flipMeterSwapChain == swapChain)
            return;

        IDXGISwapChain* previous = flipMeterSwapChain;
        flipMeterSwapChain = nullptr;

        if (previous != nullptr)
            previous->Release();

        std::scoped_lock feedLock(flipMeterFeedMutex);
        flipMeterFeed.enabled = false;
        flipMeterAppFramePending = false;
    }

    // The swapchain FSR hands the game is wrapped by FGHooks, presenting it from here would double up
    if (swapChain == State::Instance().currentFGSwapchain || swapChain == State::Instance().currentSwapchain ||
        swapChain == State::Instance().currentRealSwapchain)
    {
        LOG_WARN("Flip meter swapchain {:X} is one OptiScaler presents itself, not feeding the meter",
                 (size_t) swapChain);
        return;
    }

    IDXGISwapChain* sc = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc))) || sc == nullptr)
    {
        LOG_WARN("Flip meter swapchain {:X} isn't an IDXGISwapChain", (size_t) swapChain);
        return;
    }

    auto vtable = *(void***) sc;
    auto present = (PFN_FlipMeterSC_Present) vtable[8];
    auto present1 = (PFN_FlipMeterSC_Present1) vtable[22];

    if (present == nullptr)
    {
        sc->Release();
        return;
    }

    // Only a swapchain of dxgi itself may be hooked. A swapchain class of the FG library or of OptiScaler
    // is presented by hooks that already exist and feeding it here would present its frames twice.
    auto presentModule = ModuleOfCode((const void*) present);

    const bool ownOrFgSwapchain =
        presentModule == nullptr || presentModule == ModuleOfCode((const void*) &Amdxc64Hooks::Init) ||
        presentModule == KernelBaseProxy::GetModuleHandleW_()(L"amd_fidelityfx_framegeneration_dx12.dll");

    if (ownOrFgSwapchain)
    {
        // Which module that is decides what the meter got attached to: a wrapped swapchain of ours
        // cannot be flip metered by the driver, the flips happen on the real swapchain underneath
        const char* owner = "other module";
        if (presentModule == nullptr)
            owner = "unknown module";
        else if (presentModule == ModuleOfCode((const void*) &Amdxc64Hooks::Init))
            owner = "OptiScaler itself";
        else if (presentModule == KernelBaseProxy::GetModuleHandleW_()(L"amd_fidelityfx_framegeneration_dx12.dll"))
            owner = "the FG library";

        LOG_WARN("Flip meter swapchain {:X} is presented by {:X} ({}), not a dxgi swapchain, not feeding it",
                 (size_t) sc, (size_t) present, owner);
        sc->Release();
        return;
    }

    LOG_INFO("Hooking flip meter swapchain {:X} to feed the driver's flip metering, present: {:X}", (size_t) sc,
             (size_t) present);

    // Kept for the lifetime of the process, the swapchain outlives the FG swapchain that presents on it
    flipMeterSwapChain = sc;

    if (o_FlipMeterSCPresent != nullptr)
        return;

    o_FlipMeterSCPresent = present;
    o_FlipMeterSCPresent1 = present1;

    auto getFrameStatistics = (PFN_FlipMeterSC_GetFrameStatistics) vtable[16];
    auto getLastPresentCount = (PFN_FlipMeterSC_GetLastPresentCount) vtable[17];

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&(PVOID&) o_FlipMeterSCPresent, hkFlipMeterSCPresent);

    if (o_FlipMeterSCPresent1 != nullptr)
        DetourAttach(&(PVOID&) o_FlipMeterSCPresent1, hkFlipMeterSCPresent1);

    // Diagnostic, once: they are shared with every swapchain of the same implementation
    if (o_SCGetFrameStatistics == nullptr && getFrameStatistics != nullptr)
    {
        o_SCGetFrameStatistics = getFrameStatistics;
        DetourAttach(&(PVOID&) o_SCGetFrameStatistics, hkSCGetFrameStatistics);
    }

    if (o_SCGetLastPresentCount == nullptr && getLastPresentCount != nullptr)
    {
        o_SCGetLastPresentCount = getLastPresentCount;
        DetourAttach(&(PVOID&) o_SCGetLastPresentCount, hkSCGetLastPresentCount);
    }

    auto detourResult = DetourTransactionCommit();
    if (detourResult != NO_ERROR)
    {
        LOG_ERROR("Failed to hook the flip meter swapchain's presents: {:X}", detourResult);
        flipMeterSwapChain = nullptr;
        o_FlipMeterSCPresent = nullptr;
        o_FlipMeterSCPresent1 = nullptr;
        sc->Release();
    }
}

// Called right before every present of the swapchain FSR's FG swapchain presents on. FSR 3.1.6's ML
// swapchain enables the driver's metering and then never sends the pacing info the driver needs, so
// flips that come without it are flipped right away: both frames of an app frame land in the same
// composition pass and only the game's frame is ever seen. Sending what FSR would send gives the
// driver what it needs to hold and pace the generated flip. The values are the ones FSR's swapchain
// uses, the same as framegen/flipmeter/FlipMeterSwapChain.cpp.
void Amdxc64Hooks::FeedFlipMeter(IDXGISwapChain* swapChain)
{
    auto meter = flipMeter;

    if (meter == nullptr || o_FlipMeterPresent == nullptr || State::Instance().amdFlipMeterMode == 0)
        return;

    std::unique_lock<std::mutex> lock(flipMeterFeedMutex);

    auto& feed = flipMeterFeed;
    if (!feed.enabled)
        return;

    if (feed.qpcFrequency == 0)
    {
        LARGE_INTEGER frequency {};
        QueryPerformanceFrequency(&frequency);
        feed.qpcFrequency = frequency.QuadPart;

        if (feed.qpcFrequency == 0)
            return;
    }

    IDXGISwapChain3* sc3 = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc3))) || sc3 == nullptr)
        return;

    ID3D12Resource* backBuffer = nullptr;
    auto bufferResult = sc3->GetBuffer(sc3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backBuffer));
    sc3->Release();

    if (FAILED(bufferResult) || backBuffer == nullptr)
        return;

    LARGE_INTEGER now {};
    QueryPerformanceCounter(&now);

    // What the feature is generating right now, menus and pauses present without generated frames
    UINT generated = 0;
    if (auto fg = State::Instance().currentFG; fg != nullptr && fg->IsActive() && !fg->IsPaused())
        generated = std::max<UINT>(fg->GetInterpolatedFrameCount(), 1u);

    const INT64 delta = feed.lastPresentQpc != 0 ? now.QuadPart - feed.lastPresentQpc : 0;

    // The flips of one app frame are presented inside one present of the FG swapchain, FGHooks marks
    // those. A flip that comes much later than the one before it starts a new app frame as well, that
    // catches presents which didn't go through the marker.
    const bool marked = flipMeterAppFramePending.exchange(false);
    const bool lateFlip =
        feed.lastPresentQpc != 0 && feed.averageFrameQpc > 0 && delta * 3 > feed.averageFrameQpc * 2;

    if (marked || lateFlip || feed.lastPresentQpc == 0)
    {
        if (feed.lastAppFrameQpc != 0)
        {
            const auto appDelta = now.QuadPart - feed.lastAppFrameQpc;
            feed.averageFrameQpc =
                feed.averageFrameQpc == 0 ? appDelta : feed.averageFrameQpc + (appDelta - feed.averageFrameQpc) / 8;
        }

        // How many flips an app frame presents is learned from the one before, it drops to one while
        // frame generation is paused and goes back up with it
        feed.lastAppFrameFlips = feed.currentFlips;

        if (feed.currentFlips != 0)
            feed.plannedFlips = feed.currentFlips;

        feed.lastAppFrameQpc = now.QuadPart;
        feed.presentCount++;
        feed.flipIndex = 0;
        feed.currentFlips = 1;
    }
    else
    {
        feed.flipIndex++;
        feed.currentFlips++;
    }

    const UINT frames = generated + 1;

    // Each frame an even share of the game's frame time after the frame before it, minus a margin that keeps
    // the last one from running into the next game frame. frameTimeNs as FSR sets it: that share times the
    // frames.
    const INT64 margin = feed.qpcFrequency / 10000;
    const INT64 step = feed.averageFrameQpc > 0 ? std::max<INT64>(feed.averageFrameQpc / frames - margin, 0) : 0;
    const INT64 targetQpc = std::clamp(feed.lastTargetQpc + step, now.QuadPart, now.QuadPart + step);

    feed.lastTargetQpc = targetQpc;
    feed.lastPresentQpc = now.QuadPart;

    AmdExtFlipMeterPresentInfo info {};
    info.presentId = feed.presentCount;
    info.targetQpc = (UINT64) targetQpc;
    info.frameTimeNs = (UINT32) (step * 1'000'000'000 / feed.qpcFrequency * frames);

    // Presents of the app frame still to come after this one, generated frames first and the game's frame
    // last. More than what an app frame actually presents would leave a flip the driver holds for good.
    const UINT plannedFlips = std::clamp<UINT>(feed.plannedFlips, 1, generated + 1);
    info.framesLeft = plannedFlips > feed.flipIndex + 1 ? plannedFlips - 1 - feed.flipIndex : 0;
    info.flags = 0;

    uint32_t status = AmdExtFlipMeterStatus_NotAvailable;
    auto result = o_FlipMeterPresent(meter, backBuffer, &info, &status);
    backBuffer->Release();

    if (Config::Instance()->GenshinFgDiag.value_or_default())
    {
        static UINT64 diagTick = 0;
        if ((++diagTick % 30) == 0)
        {
            LOG_ERROR("[FgDiag] FlipMeterFeed presentId={} generated={} planned={} framesLeft={} delta={} avg={} "
                      "targetQpc={} status={} result={:X}",
                      info.presentId, generated, plannedFlips, info.framesLeft, delta, feed.averageFrameQpc, targetQpc,
                      status, (UINT) result);
        }
    }

    // The driver can't pace this window (composed by DWM, not covering the output) or the pacing info
    // doesn't fit what it wants. Metering off makes FSR pace with its own sleeps again instead of the
    // present going out unpaced, which is what looks like "frame generation does nothing".
    if (SUCCEEDED(result) && status == AmdExtFlipMeterStatus_Ok)
    {
        feed.badPresents = 0;
        return;
    }

    if (++feed.badPresents < 90)
        return;

    LOG_WARN("Flip meter present: result {:X}, status {} - the driver isn't pacing this swapchain", (UINT) result,
             status);

    feed.badPresents = 0;

    // StopFeedingFlipMeter takes the meter's mutex, the other order is used by hkFlipMeterSetConfig
    lock.unlock();
    StopFeedingFlipMeter(true);
}

void Amdxc64Hooks::StopFeedingFlipMeter(bool disableMetering)
{
    {
        std::scoped_lock feedLock(flipMeterFeedMutex);
        flipMeterFeed.enabled = false;
    }

    if (!disableMetering)
        return;

    std::scoped_lock lock(flipMeterMutex);

    if (flipMeter == nullptr || !flipMeterRequested.has_value())
        return;

    auto config = flipMeterRequested.value();
    config.mode = AmdExtFlipMeterMode_Off;

    SetFlipMeterConfig(flipMeter, config);

    LOG_WARN("Flip metering turned off, FSR paces with its own sleeps again");
}

void Amdxc64Hooks::MarkFlipMeterAppFrame()
{
    if (flipMeterSwapChain == nullptr || !flipMeterFeed.enabled)
        return;

    flipMeterAppFramePending = true;
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterSCPresent(IDXGISwapChain* This, UINT SyncInterval, UINT Flags)
{
    if (This == flipMeterSwapChain && (Flags & DXGI_PRESENT_TEST) == 0)
        FeedFlipMeter(This);

    return o_FlipMeterSCPresent(This, SyncInterval, Flags);
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterSCPresent1(IDXGISwapChain1* This, UINT SyncInterval, UINT Flags,
                                                             const DXGI_PRESENT_PARAMETERS* pPresentParameters)
{
    if ((IUnknown*) This == (IUnknown*) flipMeterSwapChain && (Flags & DXGI_PRESENT_TEST) == 0)
        FeedFlipMeter((IDXGISwapChain*) This);

    return o_FlipMeterSCPresent1(This, SyncInterval, Flags, pPresentParameters);
}

// Who reads the swapchain's frame statistics and what it gets back. A display that reports a rate
// twice the flips is not derived from presents - it is derived from a counter that counts them twice.
// This is the only way to see whether the overlay reads these at all.
HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkSCGetFrameStatistics(IDXGISwapChain* This, DXGI_FRAME_STATISTICS* pStats)
{
    const auto result =
        o_SCGetFrameStatistics != nullptr ? o_SCGetFrameStatistics(This, pStats) : DXGI_ERROR_INVALID_CALL;

    if (pStats == nullptr || !Config::Instance()->GenshinFgDiag.value_or_default())
        return result;

    struct ReadDiag
    {
        INT64 windowStart = 0;
        UINT64 calls = 0;
        UINT64 lastSyncQpc = 0;
        UINT lastPresentCount = 0;
        bool hasLast = false;
        const char* lastCaller = "?";
    };

    static ReadDiag diag {};

    LARGE_INTEGER frequency {};
    LARGE_INTEGER now {};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);

    diag.calls++;
    diag.lastCaller = ModuleNameOfAddress(_ReturnAddress());

    if (frequency.QuadPart == 0)
        return result;

    if (diag.windowStart == 0)
    {
        diag.windowStart = now.QuadPart;
        diag.lastSyncQpc = pStats->SyncQPCTime.QuadPart;
        diag.lastPresentCount = pStats->PresentCount;
        diag.hasLast = true;
        return result;
    }

    if (now.QuadPart - diag.windowStart < frequency.QuadPart * 2)
        return result;

    const auto syncDelta = diag.hasLast ? (INT64) (pStats->SyncQPCTime.QuadPart - diag.lastSyncQpc) : 0;
    const auto presentDelta = diag.hasLast ? pStats->PresentCount - diag.lastPresentCount : 0;

    LOG_INFO("[FgDiag] GetFrameStatistics {} calls in 2s, last from {}, PresentCount {} (+{}), "
             "SyncQPCTime step {:.3f} ms, SyncRefreshCount {}",
             diag.calls, diag.lastCaller, pStats->PresentCount, presentDelta,
             (double) syncDelta * 1000.0 / (double) frequency.QuadPart, pStats->SyncRefreshCount);

    diag.windowStart = now.QuadPart;
    diag.calls = 0;
    diag.lastSyncQpc = pStats->SyncQPCTime.QuadPart;
    diag.lastPresentCount = pStats->PresentCount;

    return result;
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkSCGetLastPresentCount(IDXGISwapChain* This, UINT* pLastPresentCount)
{
    const auto result =
        o_SCGetLastPresentCount != nullptr ? o_SCGetLastPresentCount(This, pLastPresentCount) : DXGI_ERROR_INVALID_CALL;

    if (pLastPresentCount == nullptr || !Config::Instance()->GenshinFgDiag.value_or_default())
        return result;

    static std::atomic_uint64_t calls { 0 };
    static UINT previous = 0;

    const auto count = ++calls;

    if ((count % 600) == 1)
        LOG_INFO("[FgDiag] GetLastPresentCount call {} from {}, value {} (previous {})", count,
                 ModuleNameOfAddress(_ReturnAddress()), *pLastPresentCount, previous);

    previous = *pLastPresentCount;

    return result;
}

void Amdxc64Hooks::ApplyFlipMeterOverride()
{
    std::scoped_lock lock(flipMeterMutex);

    if (flipMeter != nullptr && flipMeterRequested.has_value() && o_FlipMeterSetConfig != nullptr)
        SetFlipMeterConfig(flipMeter, flipMeterRequested.value());
}

ULONG STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterRelease(IAmdExtFlipMeter* This)
{
    std::scoped_lock lock(flipMeterMutex);

    auto refCount = o_FlipMeterRelease(This);
    LOG_DEBUG("IAmdExtFlipMeter {:X} refs left: {}, caller: {}", (size_t) This, refCount,
              Util::WhoIsTheCaller(_ReturnAddress()));

    if (refCount == 0 && This == flipMeter)
    {
        LOG_DEBUG("IAmdExtFlipMeter released");
        flipMeter = nullptr;
        flipMeterRequested.reset();
        State::Instance().amdFlipMeterCreated = false;
        State::Instance().amdFlipMeterMode = 0;

        {
            std::scoped_lock feedLock(flipMeterFeedMutex);
            flipMeterFeed.enabled = false;
        }
    }

    return refCount;
}

// A flip meter only paces the swapchain whose flips the driver sees. The one FSR asks for is made for
// the swapchain OptiScaler hands it, a wrapper of ours, and the flips that reach the display happen on
// the DXGI swapchain underneath, so there is nothing for the driver to hold. It still answers Ok to
// every Present, FSR takes that as "the driver paces this" and skips its own sleep, and both frames of
// an app frame go out in the same vblank: the counter shows the doubled rate, the eye does not.
static bool MeterIsOnOwnSwapChain(IUnknown* swapChain)
{
    IDXGISwapChain* sc = nullptr;

    if (swapChain == nullptr || FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc))) || sc == nullptr)
        return false;

    auto vtable = *(void***) sc;
    auto present = vtable != nullptr ? vtable[8] : nullptr;
    sc->Release();

    if (present == nullptr)
        return false;

    auto presentModule = ModuleOfCode(present);

    return presentModule != nullptr &&
           (presentModule == ModuleOfCode((const void*) &Amdxc64Hooks::Init) ||
            presentModule == KernelBaseProxy::GetModuleHandleW_()(L"amd_fidelityfx_framegeneration_dx12.dll"));
}

// FSR asks for the meter on the swapchain it was handed, a wrapper of ours. What the driver paces
// are the flips it sees, and it sees none of a wrapper: it answers Ok to every Present, advances a
// target at the present rate and holds nothing, which is exactly the doubled rate and the empty
// latency the monitor shows. The dxgi swapchain under the wrapper is the one that flips, so the
// meter is made again for that one and the wrapper's presents are fed into it
static bool MoveFlipMeterToRealSwapchain(IUnknown* proxy, void** ppvObject)
{
    if (!Config::Instance()->GenshinFlipMeterRealSwapchain.value_or_default())
        return false;

    auto real = WrappedIDXGISwapChain4::RealOf(proxy);

    if (real == nullptr)
        return false;

    ID3D12Device* device = nullptr;
    if (FAILED(real->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr)
    {
        LOG_WARN("Flip meter left on the wrapper {:X}: its swapchain {:X} has no D3D12 device", (size_t) proxy,
                 (size_t) real);
        return false;
    }

    IAmdExtFlipMeter* moved = nullptr;
    auto movedResult = Amdxc64Hooks::CreateFlipMeter(device, real, &moved);
    device->Release();

    if (FAILED(movedResult) || moved == nullptr)
    {
        LOG_WARN("Flip meter on the real swapchain {:X} was refused: {:X}, keeping the one on the wrapper {:X}",
                 (size_t) real, (UINT) movedResult, (size_t) proxy);
        return false;
    }

    // The old meter goes away only once the new one exists, a refused attempt leaves FSR with what it had
    ((IUnknown*) *ppvObject)->Release();
    *ppvObject = moved;

    LOG_INFO("Flip meter moved from the wrapper {:X} to the swapchain {:X} it presents on", (size_t) proxy,
             (size_t) real);

    return true;
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFactoryCreateInterface(IAmdExtD3DFactory* This, IUnknown* pOuter, REFIID riid,
                                                                 void** ppvObject)
{
    auto result = o_FactoryCreateInterface(This, pOuter, riid, ppvObject);

    if (riid == __uuidof(IAmdExtFlipMeter))
    {
        LOG_INFO("IAmdExtFlipMeter created for swapchain: {:X}, result: {:X}, caller: {}", (size_t) pOuter,
                 (UINT) result, Util::WhoIsTheCaller(_ReturnAddress()));

        if (SUCCEEDED(result) && *ppvObject != nullptr)
        {
            const bool movedToReal = MoveFlipMeterToRealSwapchain(pOuter, ppvObject);

            HookFlipMeter((IAmdExtFlipMeter*) *ppvObject);
            {
                std::scoped_lock lock(flipMeterMutex);
                flipMeter = (IAmdExtFlipMeter*) *ppvObject;
                flipMeterRequested.reset();
                State::Instance().amdFlipMeterCreated = true;
            }

            {
                std::scoped_lock lock(flipMeterFeedMutex);

                // After the move the meter sits on a dxgi swapchain the driver does see, so nothing is
                // inert about it any more and its answer is the one to believe
                flipMeterFeed.meterOnOwnSwapChain = !movedToReal && MeterIsOnOwnSwapChain(pOuter);
                flipMeterFeed.reportedInert = 0;
            }

            // The meter is made for the swapchain OptiScaler hands FSR, a wrapped swapchain of ours, not
            // for the dxgi swapchain underneath it, so there is no present of it to hook and feed. The
            // pacing is put into what FSR sends instead, see PaceFlipMeterPresent. HookFlipMeterSwapChain
            // is kept for the case FSR ever asks for a meter on a real dxgi swapchain.
            if (Config::Instance()->GenshinFlipMeterFeed.value_or_default())
                LOG_INFO("Flip meter swapchain {:X} is left to the present pacing, not hooked", (size_t) pOuter);
        }
    }

    return result;
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterSetConfig(IAmdExtFlipMeter* This, AmdExtFlipMeterConfig* config)
{
    std::scoped_lock lock(flipMeterMutex);

    if (This == flipMeter)
        flipMeterRequested = *config;

    // What the driver writes back
    AmdExtFlipMeterConfig applied {};
    auto result = SetFlipMeterConfig(This, *config, &applied);
    config->pacerType = applied.pacerType;
    config->status = applied.status;

    return result;
}

// FSR reads the config back when SetConfig fails
HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterGetConfig(IAmdExtFlipMeter* This, AmdExtFlipMeterConfig* config)
{
    std::scoped_lock lock(flipMeterMutex);

    auto result = o_FlipMeterGetConfig(This, config);

    LOG_DEBUG("Flip meter mode: {}, result: {:X}", config->mode, (UINT) result);

    if (SUCCEEDED(result) && This == flipMeter)
        State::Instance().amdFlipMeterMode = config->mode;

    // Who asks the meter for its config, if anybody: the driver's latency monitor is the one thing in the
    // process that could read the meter without going through DXGI, and the caller names it. Rate limited,
    // FSR asks once per swapchain change and anything polling it would show up as a steady count
    if (SUCCEEDED(result) && config != nullptr && Config::Instance()->GenshinFgDiag.value_or_default())
    {
        static std::atomic_uint64_t configCalls { 0 };
        const auto call = ++configCalls;

        if (call == 1 || (call % 120) == 0)
            LOG_INFO("[FgDiag] GetConfig call {} from {}, mode {} generated {} flags {:X} pacer {} status {}", call,
                     ModuleNameOfAddress(_ReturnAddress()), config->mode, config->generatedFrames, config->flags,
                     config->pacerType, config->status);
    }

    return result;
}

// End of frame markers the flip meter sent in the current two second window. It lives outside the feed
// because the send happens in the present hook and the report in the pacing code
static std::atomic<uint64_t> eofSent { 0 };

// Spins the last fraction of a millisecond, a waitable timer is too coarse to land on a QPC target
static void WaitUntilQpc(INT64 target, INT64 frequency){
    if (frequency <= 0)
        return;

    // Sleep() rounds up to the system timer tick, and the tick is only as fine as whoever in the
    // process asked for it: without a high resolution timer a 2 ms hold for a flip can come back at
    // 4+ ms, past the flip's own slot. The waitable timer is exact to a fraction of a millisecond and
    // is the same thing the other pacers in this port already use
    static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    const INT64 spin = frequency / 4000; // 0.25 ms

    LARGE_INTEGER now {};
    QueryPerformanceCounter(&now);

    for (INT64 left = target - now.QuadPart; left > 0; left = target - now.QuadPart)
    {
        if (left > spin && timer != nullptr)
        {
            LARGE_INTEGER due {};
            due.QuadPart = -((left - spin) * 10'000'000 / frequency);

            if (due.QuadPart >= 0 || !SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) ||
                WaitForSingleObject(timer, 100) != WAIT_OBJECT_0)
                YieldProcessor();
        }
        else if (left > spin)
        {
            const auto ms = (DWORD) ((left - spin) * 1000 / frequency);

            if (ms != 0)
                Sleep(ms);
            else
                YieldProcessor();
        }
        else
        {
            YieldProcessor();
        }

        QueryPerformanceCounter(&now);
    }
}

// Which modules of this vendor are inside the game, printed once. The driver's own overlay and the
// Anti-Lag state display live in modules the game never links against, so the only way to know which
// object reads the rate is to see what is really loaded here
static void LogVendorModulesOnce()
{
    static std::atomic_bool done { false };

    if (done.exchange(true))
        return;

    HMODULE modules[512] {};
    DWORD needed = 0;

    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
        return;

    const auto count = std::min<size_t>(needed / sizeof(HMODULE), std::size(modules));

    for (size_t i = 0; i < count; i++)
    {
        wchar_t path[MAX_PATH] {};
        if (GetModuleFileNameW(modules[i], path, MAX_PATH) == 0)
            continue;

        const wchar_t* name = wcsrchr(path, L'\\');
        name = name != nullptr ? name + 1 : path;

        if (wcsstr(name, L"md") == nullptr && wcsstr(name, L"ti") == nullptr && wcsstr(name, L"adeon") == nullptr &&
            wcsstr(name, L"verlay") == nullptr)
            continue;

        char narrow[MAX_PATH] {};
        WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, MAX_PATH, nullptr, nullptr);

        LOG_INFO("[AmdModule] {}", narrow);
    }
}

// through this before the present that carries it, so the spacing of these calls is the spacing of
// the presents themselves. Printed next to where a rate taken from that spacing would land, which
// is what an overlay that counts presents instead of flips shows.
static void RecordFlipMeterSpacing(INT64 now, INT64 frequency, INT64 holdQpc)
{
    struct Spacing
    {
        INT64 windowStart = 0;
        INT64 previous = 0;
        INT64 minimum = 0;
        INT64 maximum = 0;
        UINT64 calls = 0;
        UINT64 underHalfMs = 0;
        UINT64 underTwoMs = 0;
        UINT64 holds = 0;
        INT64 holdSum = 0;
        INT64 holdMax = 0;
    };

    static Spacing spacing {};

    if (frequency <= 0)
        return;

    spacing.calls++;

    if (spacing.previous != 0)
    {
        const INT64 gap = now - spacing.previous;

        if (spacing.minimum == 0 || gap < spacing.minimum)
            spacing.minimum = gap;

        if (gap > spacing.maximum)
            spacing.maximum = gap;

        if (gap < frequency / 2000)
            spacing.underHalfMs++;

        if (gap < frequency / 500)
            spacing.underTwoMs++;
    }

    spacing.previous = now;

    if (holdQpc > 0)
    {
        spacing.holds++;
        spacing.holdSum += holdQpc;

        if (holdQpc > spacing.holdMax)
            spacing.holdMax = holdQpc;
    }

    if (spacing.windowStart == 0)
    {
        spacing.windowStart = now;
        return;
    }

    const auto window = now - spacing.windowStart;

    if (window < frequency * 2)
        return;

    const auto perMs = [&](INT64 qpc) { return (double) qpc * 1000.0 / (double) frequency; };

    // A rate from the shortest spacing an overlay can see: 0.26 ms between the two flips of an app
    // frame reads as thousands of fps, and every counter that clamps ends up at 999
    const double fastestFps = spacing.minimum > 0 ? (double) frequency / (double) spacing.minimum : 0.0;

    LogVendorModulesOnce();

    LOG_INFO("[FgDiag] FlipMeterSpacing {} calls in {} ms, gap min {:.3f} ms max {:.3f} ms, under 0.5 ms {} "
             "under 2 ms {}, fastest {:.0f} fps, held {} avg {:.3f} ms max {:.3f} ms",
             spacing.calls, window * 1000 / frequency, perMs(spacing.minimum), perMs(spacing.maximum),
             spacing.underHalfMs, spacing.underTwoMs, fastestFps, spacing.holds,
             spacing.holds != 0 ? perMs(spacing.holdSum / (INT64) spacing.holds) : 0.0, perMs(spacing.holdMax));

    spacing.windowStart = now;
    spacing.calls = 0;
    spacing.underHalfMs = 0;
    spacing.underTwoMs = 0;
    spacing.minimum = 0;
    spacing.maximum = 0;
    spacing.holds = 0;
    spacing.holdSum = 0;
    spacing.holdMax = 0;
}

// FSR's ML swapchain does call Present for every flip, but what it sends can't be paced: the first
// flip of an app frame comes with targetQpc 0 (the driver's "no pacing info") and every flip comes
// with frameTimeNs 0. The driver then has no timing and flips both frames of an app frame at once,
// which is what looks like frame generation doing nothing while the counter shows the doubled rate.
// This puts the timing back, the same way FSR's own swapchain computes it (framegen/flipmeter/
// FlipMeterSwapChain.cpp): an even share of the app frame time per flip, chained from the flip before.
bool Amdxc64Hooks::PaceFlipMeterPresent(AmdExtFlipMeterPresentInfo& info, UINT* outFlipIndex, INT64* outStepQpc,
                                        UINT* outGenerated, UINT* outRealGenerated)
{
    std::scoped_lock lock(flipMeterFeedMutex);

    auto& feed = flipMeterFeed;

    LARGE_INTEGER frequency {};
    LARGE_INTEGER now {};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);

    if (frequency.QuadPart == 0)
        return false;

    // How many frames in a row may read as a transition before their length is taken as the normal one
    constexpr UINT slowStreakLimit = 8;

    feed.qpcFrequency = frequency.QuadPart;

    const bool newAppFrame = !feed.hasPresentId || info.presentId != feed.lastPresentId;

    if (newAppFrame)
    {
        double appFrameMs = 0.0;
        INT64 appDelta = 0;

        if (feed.lastAppFrameQpc != 0)
        {
            appDelta = now.QuadPart - feed.lastAppFrameQpc;
            appFrameMs = (double) appDelta * 1000.0 / (double) frequency.QuadPart;

            // A hitch (scene load, alt tab, a resized window) must not inflate the frame time, every
            // flip after it would be laid too far apart and pull the app down with it. Only frames
            // that are of normal length, or shorter, move the average
            if (feed.averageFrameQpc == 0 || appDelta * 4 < feed.averageFrameQpc * 9)
                feed.averageFrameQpc =
                    feed.averageFrameQpc == 0 ? appDelta : feed.averageFrameQpc + (appDelta - feed.averageFrameQpc) / 8;
        }

        feed.lastAppFrameQpc = now.QuadPart;
        feed.lastPresentId = info.presentId;
        feed.hasPresentId = true;
        feed.flipIndex = 0;

        // FSR knows how many flips follow in this app frame, and it drops to none while generation is
        // paused or the frame was a repeat. Taking it from there keeps a flip from being held for a
        // generated frame that never comes
        //
        // What it sends is a plan for the frame, and the plan is not always kept: on the way into a
        // scene load, a menu or the map the game stops producing 3D frames right after a frame that
        // still had one planned. The driver then holds this flip until it gives up waiting for the
        // generated one, about 195 ms, and the frame latency wait of the game holds the next frame
        // behind it. That is the map open hitch, once per transition. A frame much longer than the
        // ones before it is the transition, and promising nothing for it costs only the interpolation
        // of a frame that was already too slow to look smooth
        auto fg = State::Instance().currentFG;
        const UINT64 fgFrame = fg != nullptr ? fg->FrameCount() : 0;
        const UINT planned = info.framesLeft;
        const bool dispatched = feed.lastFgFrame == 0 || fgFrame != feed.lastFgFrame;

        const double averageMs = (double) feed.averageFrameQpc * 1000.0 / (double) frequency.QuadPart;
        const bool spike = appFrameMs > 20.0 && averageMs > 0.0 && appFrameMs > averageMs * 2.0;

        if (!spike)
            feed.slowStreak = 0;
        else if (feed.slowStreak < 1000)
            feed.slowStreak++;

        // An area can simply stay slow. After a handful of frames the new length is the normal one and
        // interpolation has to come back, otherwise a heavy scene would lose it for good
        const bool transientSpike = spike && feed.slowStreak <= slowStreakLimit;

        if (spike && !transientSpike && appDelta > 0)
        {
            feed.averageFrameQpc = appDelta;
            feed.slowStreak = 0;
        }

        feed.lastFgFrame = fgFrame;
        feed.generatedThisFrame = (dispatched && !transientSpike) ? planned : 0;
        feed.realGeneratedThisFrame = dispatched ? planned : 0;

        if (transientSpike && dispatched && planned > 0 && Config::Instance()->GenshinFgDiag.value_or_default())
            LOG_ERROR("[FgDiag] FlipMeter promise dropped, app frame {:.2f} ms against an average of {:.2f} ms, "
                      "FSR framesLeft={}, streak={}",
                      appFrameMs, averageMs, planned, feed.slowStreak);

        if (appFrameMs > 30.0 && Config::Instance()->GenshinFgDiag.value_or_default())
            LOG_ERROR("[FgDiag] FlipMeter slow app frame {:.2f} ms, FSR framesLeft={}, told framesLeft={}, "
                      "flips so far={}, fgFrame={} dispatched={}, presentId={}",
                      appFrameMs, planned, feed.generatedThisFrame, feed.flipIndex, fgFrame, (int) dispatched,
                      info.presentId);

        feed.statAppFrames++;
    }
    else
    {
        feed.flipIndex++;
    }

    feed.statFlips++;

    const UINT generated = feed.generatedThisFrame;
    const UINT frames = generated + 1;

    // A little short of an even share so the driver's timer is never late against the next flip
    const INT64 margin = feed.qpcFrequency / 20000;
    const INT64 step = feed.averageFrameQpc > 0 ? feed.averageFrameQpc / frames - margin : 0;

    if (step <= 0)
        return false;

    const INT64 period = step * (INT64) frames;

    if (newAppFrame)
    {
        if (feed.anchorQpc == 0)
        {
            feed.anchorQpc = now.QuadPart;
        }
        else
        {
            // The rhythm advances one app frame, then takes a quarter of the error against where the
            // app frame really arrived. A quarter per frame is small enough that the target never
            // moves backwards, and it keeps the flips from drifting away from the frames they belong to
            feed.anchorQpc += period;

            const auto error = now.QuadPart - feed.anchorQpc;

            if (error >= period || error <= -period)
                feed.anchorQpc = now.QuadPart; // far off, a hitch or a mode switch: start the rhythm again
            else
                feed.anchorQpc += error / 4;
        }
    }

    auto target = feed.anchorQpc + (INT64) feed.flipIndex * step;

    // A target at or before the one before it reads as no pacing at all, the driver then flips the
    // frame right away and it lands in the same vblank as the one before
    if (feed.lastTargetQpc != 0 && target <= feed.lastTargetQpc)
        target = feed.lastTargetQpc + 1;

    feed.lastTargetQpc = target;

    feed.statAheadSum += target - now.QuadPart;

    if (target < now.QuadPart)
        feed.statLate++;

    info.targetQpc = (UINT64) target;
    info.frameTimeNs = (UINT32) (feed.averageFrameQpc * 1'000'000'000 / feed.qpcFrequency);
    // How many flips still follow this one, as FSR really presents them and not as the pacing promised
    // them. Dropping the promise is about the targets; FSR still sends both flips, and writing 0 here
    // told the driver the first flip of a dropped frame was the last one: it got an end of frame
    // before the game frame, marked that game frame as generated, and the flip after it as another -
    // two generated flips, no game frame. On the map that is every frame and the driver answers with
    // 200 ms presents on the thread that has to produce the next one
    info.framesLeft = feed.realGeneratedThisFrame > feed.flipIndex ? feed.realGeneratedThisFrame - feed.flipIndex : 0;

    if (outFlipIndex != nullptr)
        *outFlipIndex = feed.flipIndex;

    if (outStepQpc != nullptr)
        *outStepQpc = step;

    if (outGenerated != nullptr)
        *outGenerated = generated;

    if (outRealGenerated != nullptr)
        *outRealGenerated = feed.realGeneratedThisFrame;

    // What actually came out over the last two seconds. The flip rate is the number the display gets,
    // if it is only the app frame rate then half of the flips are being merged away
    const auto window = now.QuadPart - feed.statWindowStart;

    if (feed.statWindowStart != 0 && window > feed.qpcFrequency * 2)
    {
        if (Config::Instance()->GenshinFgDiag.value_or_default())
        {
            LOG_ERROR("[FgDiag] FlipMeterSummary flips/s={} appFps={} flipsPerFrame={:.2f} stepMs={:.2f} "
                      "avgAheadMs={:.2f} late={} generated={} eof={}",
                      feed.statFlips * feed.qpcFrequency / window, feed.statAppFrames * feed.qpcFrequency / window,
                      feed.statAppFrames > 0 ? (double) feed.statFlips / (double) feed.statAppFrames : 0.0,
                      (double) step * 1000.0 / (double) feed.qpcFrequency,
                      feed.statFlips > 0 ? (double) feed.statAheadSum * 1000.0 / (double) feed.qpcFrequency /
                                               (double) feed.statFlips
                                         : 0.0,
                      feed.statLate, generated, eofSent.exchange(0));
        }

        feed.statWindowStart = now.QuadPart;
        feed.statFlips = 0;
        feed.statAppFrames = 0;
        feed.statAheadSum = 0;
        feed.statLate = 0;
    }
    else if (feed.statWindowStart == 0)
    {
        feed.statWindowStart = now.QuadPart;
    }

    return true;
}

HRESULT STDMETHODCALLTYPE Amdxc64Hooks::hkFlipMeterPresent(IAmdExtFlipMeter* This, ID3D12Resource* backBuffer,
                                                           const AmdExtFlipMeterPresentInfo* info, uint32_t* status)
{
    uint32_t statusBefore = status != nullptr ? *status : 0xFFFFFFFFu;

    LARGE_INTEGER spacingFrequency {};
    LARGE_INTEGER spacingNow {};
    QueryPerformanceFrequency(&spacingFrequency);
    QueryPerformanceCounter(&spacingNow);
    INT64 heldQpc = 0;

    // A copy, the pacing is filled into that and FSR keeps its own struct untouched
    AmdExtFlipMeterPresentInfo paced {};
    const AmdExtFlipMeterPresentInfo* forwarded = info;
    bool pacedByUs = false;
    UINT flipIndex = 0;
    INT64 stepQpc = 0;
    UINT generated = 0;
    UINT realGenerated = 0;
    bool feedSays = false;

    if (info != nullptr && State::Instance().amdFlipMeterMode != AmdExtFlipMeterMode_Off &&
        Config::Instance()->GenshinFlipMeterFeed.value_or_default())
    {
        paced = *info;
        pacedByUs = PaceFlipMeterPresent(paced, &flipIndex, &stepQpc, &generated, &realGenerated);
        forwarded = &paced;
        feedSays = pacedByUs;
    }

    // The present this leads into leaves right after this call returns. Waiting for the flip's own
    // target here is waiting for that present, which is what puts the flips of an app frame on the
    // display's rhythm instead of a few hundred microseconds apart. Two limits keep that from costing
    // frame time: the first flip of an app frame is never waited for (it is already on its slot when it
    // is presented, so waiting only adds to the frame), and no wait exceeds half a flip step. A flip
    // that arrives late therefore lands early and shares a vblank with the one before - one frame that
    // looks like no generation - instead of holding the thread and pulling the next app frame with it.
    if (pacedByUs && flipIndex > 0 && paced.targetQpc != 0 && spacingFrequency.QuadPart > 0 &&
        Config::Instance()->GenshinFlipMeterPresentPace.value_or_default())
    {
        const INT64 frequency = spacingFrequency.QuadPart;
        INT64 cap = stepQpc > 0 ? stepQpc / 2 : frequency / 240; // half a step, else ~4 ms

        // The step is the app frame's own length divided over its flips, so it grows with the frame
        // time - and it grows fastest exactly when it hurts. In the map the game redraws at 5 Hz, the
        // step reaches ~100 ms and half of it is 50 ms of hold inside a present, on the thread that
        // has to produce the next frame: the map drag stutters instead of gliding. A hold longer than
        // a normal half step can never buy anything anyway, both flips are already in the same
        // vblank, so the ceiling is absolute
        const INT64 absoluteCap = frequency / 240;

        if (cap > absoluteCap)
            cap = absoluteCap;

        INT64 target = (INT64) paced.targetQpc - frequency / 4000;

        if (target - spacingNow.QuadPart > cap)
            target = spacingNow.QuadPart + cap;

        if (target > spacingNow.QuadPart)
        {
            WaitUntilQpc(target, frequency);

            LARGE_INTEGER after {};
            QueryPerformanceCounter(&after);
            heldQpc = after.QuadPart - spacingNow.QuadPart;
        }
    }

    // The frame type of this flip, at the only spot it can be bound to it. The SDK asks for the marker
    // immediately before the present it describes; FSR's swapchain sends its own copy from a different
    // thread and none at all here, so the driver matched the markers to the wrong flip and ended up
    // counting both flips of an app frame as game frames - twice the rate and ten frames of latency on
    // Radeon's latency monitor. framesLeft is what says which of the two this is: 1 generated, 0 the game's
    if (forwarded != nullptr && Config::Instance()->GenshinAntiLag2MarkerAtPresent.value_or_default())
        AntiLag2::set_frame_gen_type(forwarded->framesLeft != 0);

    // Where an app frame ends is the one thing the driver never gets on this path: FSR's swapchain
    // sends a frame type for every present but no end of frame, so the driver sees two presents per
    // app frame and no boundary to time them against. The last flip of an app frame (framesLeft 0,
    // the game's own frame) is that boundary, and it is also where the SDK asks for the call
    //
    // Only while the app frame really carried generated flips: with the frame generation paused (map,
    // menu, loading screen) the app frame has none, and announcing a boundary there tells the driver a
    // generated flip is on its way. It then waits for that flip inside Update, for a whole frame, on the
    // thread that has to produce the next one - the map at 5 Hz with Update holding 197 ms of 200 ms
    const bool generating = feedSays ? realGenerated > 0 : true;

    AntiLag2::set_fg_generating(generating);

    if (forwarded != nullptr && forwarded->framesLeft == 0 && generating &&
        Config::Instance()->GenshinAntiLag2EndOfFrame.value_or_default())
    {
        AntiLag2::end_of_frame();
        eofSent.fetch_add(1, std::memory_order_relaxed);
    }

    LARGE_INTEGER presentStart {};
    QueryPerformanceCounter(&presentStart);

    auto result = o_FlipMeterPresent(This, backBuffer, forwarded, status);
    uint32_t statusAfter = status != nullptr ? *status : 0xFFFFFFFFu;

    if (spacingFrequency.QuadPart > 0)
    {
        LARGE_INTEGER presentEnd {};
        QueryPerformanceCounter(&presentEnd);

        const auto presentMs =
            (double) (presentEnd.QuadPart - presentStart.QuadPart) * 1000.0 / (double) spacingFrequency.QuadPart;

        // The driver's own flip can block on the GPU, and the render thread is what waits when it does.
        // A slow line here says the hitch is the GPU draining, not the code above it
        if (presentMs > 8.0 && Config::Instance()->GenshinFgDiag.value_or_default())
            LOG_ERROR("[FgDiag] FlipMeterPresent slow: {:.2f} ms (held {:.2f} ms, framesLeft {})", presentMs,
                      (double) heldQpc * 1000.0 / (double) spacingFrequency.QuadPart,
                      forwarded != nullptr ? forwarded->framesLeft : 0u);
    }

    // Mode 1 (KMD flip timer) is left to the driver to try, everything else on a meter of ours is
    // reported back as unpaceable
    bool inert = false;

    if (This == flipMeter && Config::Instance()->GenshinFlipMeterFeed.value_or_default() &&
        Config::Instance()->GenshinFlipMeterMode.value_or_default() != AmdExtFlipMeterMode_FrameIndex)
    {
        std::scoped_lock feedLock(flipMeterFeedMutex);
        inert = flipMeterFeed.meterOnOwnSwapChain;

        if (inert && (++flipMeterFeed.reportedInert % 1200) == 1)
            LOG_WARN("Flip meter is made for OptiScaler's wrapped swapchain, the driver holds nothing for it. "
                     "Reporting the present as unpaceable so FSR paces the frames itself");
    }

    if (inert && !Config::Instance()->GenshinFlipMeterTrustDriver.value_or_default())
    {
        // FSR skipped its own sleep because this Present came back Ok, while not a single flip was
        // held. Answering with NoPacingInfo is what puts it back on its own pacing, the one that
        // actually separates a generated frame from the real one on this port
        if (status != nullptr)
            *status = AmdExtFlipMeterStatus_NoPacingInfo;

        result = E_FAIL;
        statusAfter = AmdExtFlipMeterStatus_NoPacingInfo;
    }
    else if (inert)
    {
        // Trusting the driver: its answer is passed through untouched, so what the log prints here is
        // the verdict on whether it holds flips for this swapchain. Status 0 with a target the driver
        // accepts is real pacing, 7/8 is "not eligible / no pacing info"
        static std::atomic_uint trusted { 0 };

        if ((++trusted % 600) == 1)
            LOG_INFO("Flip meter left to the driver: status {}, result {:X}, flags {}, target {}, frames left {}",
                     statusAfter, (UINT) result, forwarded != nullptr ? forwarded->flags : 0u,
                     forwarded != nullptr ? forwarded->targetQpc : 0ull,
                     forwarded != nullptr ? forwarded->framesLeft : 0u);
    }

    if (Config::Instance()->GenshinFgDiag.value_or_default())
    {
        // One line per call: the start of the session, then a window well into it. The spacing of the
        // targets and how far ahead of the present they are is what the driver paces on, and the
        // summary lines give the rate that comes out
        static UINT64 callCount = 0;
        static UINT64 lastPresentId = ~0ull;
        static UINT64 lastTargetQpc = 0;

        LARGE_INTEGER now {};
        QueryPerformanceCounter(&now);

        const auto presentId = forwarded != nullptr ? forwarded->presentId : 0ull;
        const auto targetQpc = forwarded != nullptr ? forwarded->targetQpc : 0ull;
        const auto targetDelta = lastTargetQpc != 0 && targetQpc != 0 ? (INT64) (targetQpc - lastTargetQpc) : 0;
        const bool samePresent = presentId == lastPresentId;

        lastPresentId = presentId;
        lastTargetQpc = targetQpc;

        const bool sample = callCount <= 40 || (callCount >= 1000 && callCount < 1060);

        ++callCount;

        if (sample)
        {
            LOG_ERROR("[FgDiag] FlipMeterPresentCall #{} sameId={} paced={} presentId={} targetQpc={} "
                      "targetDelta={} ahead={} frameTimeNs={} framesLeft={} flags={} bb={} statusIn={} statusOut={} "
                      "result={:X}",
                      callCount, samePresent, pacedByUs, presentId, targetQpc, targetDelta,
                      targetQpc != 0 ? (INT64) (targetQpc - (UINT64) now.QuadPart) : 0,
                      forwarded != nullptr ? forwarded->frameTimeNs : 0u,
                      forwarded != nullptr ? forwarded->framesLeft : 0u,
                      forwarded != nullptr ? forwarded->flags : 0u, (size_t) backBuffer, statusBefore, statusAfter,
                      (UINT) result);
        }
    }

    if (Config::Instance()->GenshinFgDiag.value_or_default())
    {
        LARGE_INTEGER spacingAfter {};
        QueryPerformanceCounter(&spacingAfter);
        RecordFlipMeterSpacing(spacingAfter.QuadPart, spacingFrequency.QuadPart, heldQpc);
    }

    return result;
}
