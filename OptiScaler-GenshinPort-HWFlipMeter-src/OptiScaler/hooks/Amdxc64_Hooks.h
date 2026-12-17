#pragma once

#include "AmdExtFlipMeter.h"

#include <atomic>
#include <mutex>
#include <optional>

// Forward declarations
struct AmdExtFfxApi;
struct AmdExtAntiLagApi;
struct AmdExtD3DFactory;
struct AmdExtD3DShaderIntrinsics;
struct AmdExtD3DDevice8;

// Based on the PDBs provided with FFX 2.1.0
enum AmdExtWaveMatrixPropertiesType : int32_t
{
    float16 = 0x0,
    float32 = 0x1,
    float64 = 0x2,
    sint8 = 0x3,
    sint16 = 0x4,
    sint32 = 0x5,
    sint64 = 0x6,
    uint8 = 0x7,
    uint16 = 0x8,
    uint32 = 0x9,
    uint64 = 0xA,
    fp8 = 0xB,
    bf8 = 0xC,
};

struct __declspec(align(8)) AmdExtWaveMatrixProperties
{
    unsigned __int64 mSize;
    unsigned __int64 nSize;
    unsigned __int64 kSize;
    AmdExtWaveMatrixPropertiesType aType;
    AmdExtWaveMatrixPropertiesType bType;
    AmdExtWaveMatrixPropertiesType cType;
    AmdExtWaveMatrixPropertiesType resultType;
    bool saturatingAccumulation;
};

MIDL_INTERFACE("F714E11A-B54E-4E0F-ABC5-DF58B18133D1")
IAmdExtD3DDevice8 : public IUnknown
{
    virtual HRESULT unknown1() = 0;  // not used
    virtual HRESULT unknown2() = 0;  // not used
    virtual HRESULT unknown3() = 0;  // not used
    virtual HRESULT unknown4() = 0;  // not used
    virtual HRESULT unknown5() = 0;  // not used
    virtual HRESULT unknown6() = 0;  // not used
    virtual HRESULT unknown7() = 0;  // not used
    virtual HRESULT unknown8() = 0;  // not used
    virtual HRESULT unknown9() = 0;  // not used
    virtual HRESULT unknown10() = 0; // not used
    virtual HRESULT unknown11() = 0; // not used
    virtual HRESULT unknown12() = 0; // not used
    virtual HRESULT unknown13() = 0; // not used
    virtual HRESULT GetWaveMatrixProperties(uint64_t* a, AmdExtWaveMatrixProperties* waveMatrixProperties) = 0;
};

enum AmdExtD3DShaderIntrinsicsSupport : int32_t
{
    AmdExtD3DShaderIntrinsicsSupport_Readfirstlane = 0x1,
    AmdExtD3DShaderIntrinsicsSupport_Readlane = 0x2,
    AmdExtD3DShaderIntrinsicsSupport_LaneId = 0x3,
    AmdExtD3DShaderIntrinsicsSupport_Swizzle = 0x4,
    AmdExtD3DShaderIntrinsicsSupport_Ballot = 0x5,
    AmdExtD3DShaderIntrinsicsSupport_MBCnt = 0x6,
    AmdExtD3DShaderIntrinsicsSupport_Compare3 = 0x7,
    AmdExtD3DShaderIntrinsicsSupport_Barycentrics = 0x8,
    AmdExtD3DShaderIntrinsicsSupport_WaveReduce = 0x9,
    AmdExtD3DShaderIntrinsicsSupport_WaveScan = 0xA,
    AmdExtD3DShaderIntrinsicsSupport_LoadDwordAtAddr = 0xB,
    AmdExtD3DShaderIntrinsicsSupport_Reserved1 = 0xC,
    AmdExtD3DShaderIntrinsicsSupport_IntersectInternal = 0xD,
    AmdExtD3DShaderIntrinsicsSupport_DrawIndex = 0xE,
    AmdExtD3DShaderIntrinsicsSupport_AtomicU64 = 0xF,
    AmdExtD3DShaderIntrinsicsSupport_BaseInstance = 0x10,
    AmdExtD3DShaderIntrinsicsSupport_BaseVertex = 0x11,
    AmdExtD3DShaderIntrinsicsSupport_FloatConversion = 0x12,
    AmdExtD3DShaderIntrinsicsSupport_GetWaveSize = 0x13,
    AmdExtD3DShaderIntrinsicsSupport_ReadlaneAt = 0x14,
    AmdExtD3DShaderIntrinsicsSupport_RayTraceHitToken = 0x15,
    AmdExtD3DShaderIntrinsicsSupport_ShaderClock = 0x16,
    AmdExtD3DShaderIntrinsicsSupport_ShaderRealtimeClock = 0x17,
    AmdExtD3DShaderIntrinsicsSupport_Halt = 0x18,
    AmdExtD3DShaderIntrinsicsSupport_IntersectBvhNode = 0x19,
    AmdExtD3DShaderIntrinsicsSupport_BufferStoreByte = 0x1A,
    AmdExtD3DShaderIntrinsicsSupport_BufferStoreShort = 0x1B,
    AmdExtD3DShaderIntrinsicsSupport_ShaderMarker = 0x1C,
    AmdExtD3DShaderIntrinsicsSupport_FloatOpWithRoundMode = 0x1D,
    AmdExtD3DShaderIntrinsicsSupport_Reserved2 = 0x1E,
    AmdExtD3DShaderIntrinsicsSupport_WaveMatrix = 0x1F,
    AmdExtD3DShaderIntrinsicsSupport_Float8Conversion = 0x20,
    AmdExtD3DShaderIntrinsicsSupport_Builtins = 0x21,
    AmdExtD3DShaderIntrinsicsSupport_LoadByteAtAddr = 0x22,
};

MIDL_INTERFACE("BA019D53-CCAB-4CBD-B56A-7230ED4330AD")
IAmdExtD3DShaderIntrinsics : public IUnknown
{
  public:
    virtual HRESULT GetInfo(void* ShaderIntrinsicsInfo) = 0; // not used
    virtual HRESULT CheckSupport(AmdExtD3DShaderIntrinsicsSupport intrinsic) = 0;
    virtual HRESULT Enable() = 0;
};

MIDL_INTERFACE("b58d6601-7401-4234-8180-6febfc0e484c")
IAmdExtFfxApi : public IUnknown
{
  public:
    virtual HRESULT UpdateFfxApiProvider(void* pData, uint32_t dataSizeInBytes) = 0;
};

typedef HRESULT(STDMETHODCALLTYPE* PFN_AmdExtD3DFactory_CreateInterface)(IAmdExtD3DFactory* This, IUnknown* pOuter,
                                                                         REFIID riid, void** ppvObject);
typedef HRESULT(STDMETHODCALLTYPE* PFN_AmdExtFlipMeter_Config)(IAmdExtFlipMeter* This, AmdExtFlipMeterConfig* config);
typedef HRESULT(STDMETHODCALLTYPE* PFN_AmdExtFlipMeter_Caps)(IAmdExtFlipMeter* This, uint32_t index,
                                                             AmdExtFlipMeterCaps* caps, uint32_t capsSize);
typedef HRESULT(STDMETHODCALLTYPE* PFN_AmdExtFlipMeter_Present)(IAmdExtFlipMeter* This, ID3D12Resource* backBuffer,
                                                               const AmdExtFlipMeterPresentInfo* info,
                                                               uint32_t* status);
typedef ULONG(STDMETHODCALLTYPE* PFN_AmdExtFlipMeter_Release)(IAmdExtFlipMeter* This);

struct IDXGISwapChain;
struct IDXGISwapChain1;
struct DXGI_PRESENT_PARAMETERS;
struct DXGI_FRAME_STATISTICS;

typedef HRESULT(STDMETHODCALLTYPE* PFN_FlipMeterSC_Present)(IDXGISwapChain* This, UINT SyncInterval, UINT Flags);
typedef HRESULT(STDMETHODCALLTYPE* PFN_FlipMeterSC_Present1)(IDXGISwapChain1* This, UINT SyncInterval, UINT Flags,
                                                             const DXGI_PRESENT_PARAMETERS* pPresentParameters);
typedef HRESULT(STDMETHODCALLTYPE* PFN_FlipMeterSC_GetFrameStatistics)(IDXGISwapChain* This,
                                                                      DXGI_FRAME_STATISTICS* pStats);
typedef HRESULT(STDMETHODCALLTYPE* PFN_FlipMeterSC_GetLastPresentCount)(IDXGISwapChain* This,
                                                                       UINT* pLastPresentCount);

class Amdxc64Hooks
{
  public:
    inline static HMODULE moduleAmdxc64 = nullptr;

    inline static AmdExtD3DDevice8* amdExtD3DDevice8 = nullptr;
    inline static AmdExtD3DShaderIntrinsics* amdExtD3DShaderIntrinsics = nullptr;
    inline static AmdExtD3DShaderIntrinsics* o_amdExtD3DShaderIntrinsics = nullptr;
    inline static AmdExtFfxApi* amdExtFfxApi = nullptr;
    inline static AmdExtAntiLagApi* amdExtAntiLagApi = nullptr;

    inline static PFN_AmdExtD3DCreateInterface o_AmdExtD3DCreateInterface = nullptr;
    inline static PFN_AmdExtD3DFactory_CreateInterface o_FactoryCreateInterface = nullptr;
    inline static PFN_AmdExtFlipMeter_Config o_FlipMeterSetConfig = nullptr;
    inline static PFN_AmdExtFlipMeter_Config o_FlipMeterGetConfig = nullptr;
    inline static PFN_AmdExtFlipMeter_Caps o_FlipMeterGetCaps = nullptr;
    inline static PFN_AmdExtFlipMeter_Present o_FlipMeterPresent = nullptr;
    inline static PFN_AmdExtFlipMeter_Release o_FlipMeterRelease = nullptr;

    inline static bool giveGameAl2Proxy = true;

    static void Init();
    static HRESULT hkAmdExtD3DCreateInterface(IUnknown* pOuter, REFIID riid, void** ppvObject);

    // Re-sends the last config FSR requested, with DisableFlipMetering applied
    static void ApplyFlipMeterOverride();

    // The flip meter of a swapchain, from the amdxc64 of the device's driver, the same way FSR makes it
    static HRESULT CreateFlipMeter(ID3D12Device* device, IUnknown* swapChain, IAmdExtFlipMeter** flipMeter);

    // AmdExtD3DCreateInterface of the device's own driver package. The hooked amdxc64 is the first copy
    // loaded, and with two GPUs of this vendor that can be the 140 KB forwarding stub of another
    // package: an extension created through it answers S_OK but is not bound to this device.
    static PFN_AmdExtD3DCreateInterface CreateInterfaceForDevice(IUnknown* pOuter);

    // FSR's ML FG swapchain sets the driver's flip metering up but never sends the per-present pacing
    // info, the driver then holds flips it can't pace. This hooks the presents of the swapchain the
    // meter was made for and feeds it what FSR would send.
    static void HookFlipMeterSwapChain(IUnknown* swapChain);

    // One app frame can present several flips (generated ones and the game's frame) inside a single
    // present of the FG swapchain. FGHooks calls this right before that present so the flips can be
    // grouped, the first one of a group being the generated frame with the most frames left.
    static void MarkFlipMeterAppFrame();

  private:
    // What FSR's ML FG swapchain sends the driver for every present, see AmdExtFlipMeter.h
    struct FlipMeterFeed
    {
        bool enabled = false;    // the driver has metering on for this swapchain
        UINT generated = 1;      // generated frames the running config was made with
        UINT flipIndex = 0;      // flip of the current app frame the next present is
        UINT currentFlips = 0;   // flips the current app frame has presented so far
        UINT plannedFlips = 2;   // flips an app frame presents, learned from the app frames before
        UINT lastAppFrameFlips = 0;
        UINT64 presentCount = 0; // app frames presented, the presentId FSR would send
        INT64 qpcFrequency = 0;
        INT64 lastPresentQpc = 0;
        INT64 lastAppFrameQpc = 0;
        INT64 averageFrameQpc = 0;
        INT64 lastTargetQpc = 0;
        UINT badPresents = 0; // in a row without the driver pacing them

        // Pacing the presents FSR itself sends: what it feeds is missing the target QPC of the first
        // flip of an app frame (0) and the frame time of all of them (0), so the driver has no timing
        UINT64 lastPresentId = 0;
        bool hasPresentId = false;
        UINT generatedThisFrame = 0; // flips after this one in the app frame, from what FSR sends
        // What FSR really plans for this app frame, before a promise is dropped. How many flips are
        // promised and where the frame ends are two different things, and taking the boundary away
        // with the promise leaves the driver waiting in Update for a frame that already finished
        UINT realGeneratedThisFrame = 0;
        UINT slowStreak = 0;         // frames in a row that read as a transition into a load
        UINT64 lastFgFrame = 0;      // the frame generation's own frame counter at the last app frame

        // The rhythm the targets are laid on. It follows the app frame with a phase error taken out a
        // quarter at a time, so a late or early frame doesn't make the flips jump around
        INT64 anchorQpc = 0;

        // Two second samples, the flip rate is what the display actually gets
        INT64 statWindowStart = 0;
        UINT64 statFlips = 0;
        UINT64 statAppFrames = 0;
        INT64 statAheadSum = 0;
        UINT64 statLate = 0; // targets that were already in the past when they were sent

        // The driver only paces a meter that was made for the swapchain the flips really go through.
        // FSR asks for it on the swapchain OptiScaler hands it, which is a wrapper of ours, so there
        // is nothing for the driver to hold and it answers Ok to every Present regardless of what it
        // was given. FSR then skips its own sleep because the Present succeeded, and both frames of
        // an app frame end up in the same vblank
        bool meterOnOwnSwapChain = false;
        UINT64 reportedInert = 0;
    };

    // Fills in the pacing FSR leaves out. outFlipIndex is which flip of the app frame this is (0 the
    // first), outStepQpc the distance the pacing puts between two flips, both for the caller to decide
    // whether it is worth waiting for this one and how long it may wait. outGenerated is how many flips
    // FSR said it would generate for the app frame this present belongs to - zero while the generation
    // is paused, which is how the caller tells a real frame boundary from a paused one.
    static bool PaceFlipMeterPresent(AmdExtFlipMeterPresentInfo& info, UINT* outFlipIndex = nullptr,
                                     INT64* outStepQpc = nullptr, UINT* outGenerated = nullptr,
                                     UINT* outRealGenerated = nullptr);
    static void FeedFlipMeter(IDXGISwapChain* swapChain);
    static void StopFeedingFlipMeter(bool disableMetering);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterSCPresent(IDXGISwapChain* This, UINT SyncInterval, UINT Flags);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterSCPresent1(IDXGISwapChain1* This, UINT SyncInterval, UINT Flags,
                                                           const DXGI_PRESENT_PARAMETERS* pPresentParameters);
    // Diagnostic only: who reads the swapchain's frame statistics, and what it gets. An overlay that
    // derives its rate from these instead of from presents is fixed here, not in the presents
    static HRESULT STDMETHODCALLTYPE hkSCGetFrameStatistics(IDXGISwapChain* This, DXGI_FRAME_STATISTICS* pStats);
    static HRESULT STDMETHODCALLTYPE hkSCGetLastPresentCount(IDXGISwapChain* This, UINT* pLastPresentCount);
    inline static PFN_FlipMeterSC_GetFrameStatistics o_SCGetFrameStatistics = nullptr;
    inline static PFN_FlipMeterSC_GetLastPresentCount o_SCGetLastPresentCount = nullptr;

    inline static FlipMeterFeed flipMeterFeed {};
    inline static std::mutex flipMeterFeedMutex;
    inline static std::atomic<bool> flipMeterAppFramePending { false };
    // Kept referenced so the detours stay valid, the meter belongs to this swapchain
    inline static IDXGISwapChain* flipMeterSwapChain = nullptr;
    inline static PFN_FlipMeterSC_Present o_FlipMeterSCPresent = nullptr;
    inline static PFN_FlipMeterSC_Present1 o_FlipMeterSCPresent1 = nullptr;

    // Recursive in case the driver releases the interface from within its own calls
    inline static std::recursive_mutex flipMeterMutex;
    // Not ref counted to not keep the swapchain alive, cleared on its final Release
    inline static IAmdExtFlipMeter* flipMeter = nullptr;
    inline static std::optional<AmdExtFlipMeterConfig> flipMeterRequested {};

    static HRESULT SetFlipMeterConfig(IAmdExtFlipMeter* flipMeter, const AmdExtFlipMeterConfig& requested,
                                      AmdExtFlipMeterConfig* applied = nullptr);
    static ULONG STDMETHODCALLTYPE hkFlipMeterRelease(IAmdExtFlipMeter* This);
    static void HookFactory(IAmdExtD3DFactory* factory);
    static void HookFlipMeter(IAmdExtFlipMeter* flipMeter);
    static HRESULT STDMETHODCALLTYPE hkFactoryCreateInterface(IAmdExtD3DFactory* This, IUnknown* pOuter, REFIID riid,
                                                              void** ppvObject);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterSetConfig(IAmdExtFlipMeter* This, AmdExtFlipMeterConfig* config);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterGetCaps(IAmdExtFlipMeter* This, uint32_t index,
                                                        AmdExtFlipMeterCaps* caps, uint32_t capsSize);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterGetConfig(IAmdExtFlipMeter* This, AmdExtFlipMeterConfig* config);
    static HRESULT STDMETHODCALLTYPE hkFlipMeterPresent(IAmdExtFlipMeter* This, ID3D12Resource* backBuffer,
                                                        const AmdExtFlipMeterPresentInfo* info, uint32_t* status);
};
