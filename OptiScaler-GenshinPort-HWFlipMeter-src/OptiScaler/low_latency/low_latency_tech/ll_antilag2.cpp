#include "pch.h"
#include "ll_antilag2.h"
#include <nvapi/fakenvapi/log.h>
#include <hooks/Amdxc64_Hooks.h>
#include "detours/detours.h"

// Static storage, see the comment in the header: the frame generation's presenter thread holds this
// address for as long as it presents.
AMD::AntiLag2DX12::Context AntiLag2::dx12_ctx {};

namespace
{
    struct Al2DiagState
    {
        std::mutex mutex;
        std::string label { "idle" };
        int64_t heldQpc = 0;
        uint32_t frames = 0;
        uint32_t delayed = 0;
        uint32_t skipped = 0;
        int64_t gapQpc = 0;
        uint32_t gaps = 0;
        int64_t presentQpc = 0;
        uint32_t presents = 0;
        uint32_t unpacedPresents = 0;
        uint32_t tearingPresents = 0;
        int64_t reportQpc = 0;
    };

    Al2DiagState diag;
    std::atomic<int64_t> diagFrequency { 0 };

    // Set by the presenting thread, read by Frame(). True until told otherwise so a path that never
    // reports (the meter feed switched off) keeps the upstream behaviour of updating every frame.
    std::atomic_bool fgGenerating { true };

    int64_t QpcFrequency()
    {
        if (auto cached = diagFrequency.load(); cached != 0)
            return cached;

        LARGE_INTEGER frequency {};
        QueryPerformanceFrequency(&frequency);
        diagFrequency.store(frequency.QuadPart);

        return frequency.QuadPart;
    }

    int64_t QpcNow()
    {
        LARGE_INTEGER now {};
        QueryPerformanceCounter(&now);

        return now.QuadPart;
    }
}

// Every marker the driver gets goes through one entry point: SetFrameGenFrameType is UpdateAntiLagState
// with APIData_v2::flags::signalFgFrameType set. Timing that call is the only way to see whether a real
// frame is followed by exactly one interpolated one and how far apart the two land - the driver turns
// those markers into the frame rate and the latency its monitor shows. A pair that arrives back to back,
// or an app frame with no generated frame at all, is visible here and nowhere else.
namespace
{
    struct MarkerDiag
    {
        std::mutex mutex;

        // Markers: one real and one generated per app frame while frame generation runs
        int64_t lastMarkerQpc = 0;
        int64_t minGapQpc = 0;
        int64_t maxGapQpc = 0;
        int64_t sumGapQpc = 0;
        uint64_t gaps = 0;
        uint64_t underOneMs = 0;
        uint64_t real = 0;
        uint64_t interpolated = 0;
        // Split of the two counters above by who made the call: this fork's own set_fg_type or the frame
        // generation reading our context out of the swapchain's private data
        uint64_t oursReal = 0;
        uint64_t oursGenerated = 0;
        uint64_t theirsReal = 0;
        uint64_t theirsGenerated = 0;
        uint64_t realAfterReal = 0;
        uint64_t interpAfterInterp = 0;
        uint64_t calls = 0;
        bool haveLastType = false;
        bool lastWasInterpolated = false;
        int64_t reportQpc = 0;
        uint64_t lateLogs = 0;

        // The other two calls that reach the same entry point: our per frame Update on the app thread and
        // MarkEndOfFrameRendering. Where a marker lands relative to an Update is what tells whether the
        // driver sees the pair as one app frame or as two unrelated presents.
        uint64_t updates = 0;
        uint64_t endOfFrame = 0;
        uint64_t otherCalls = 0;
        uint64_t enableCalls = 0;
        int64_t lastUpdateQpc = 0;
        uint64_t updatesSinceMarker = 0;
        uint64_t markersAfterNone = 0;
        uint64_t markersAfterOne = 0;
        uint64_t markersAfterTwo = 0;
        uint64_t markersAfterMore = 0;
        int64_t sumAgeQpc = 0;
        int64_t minAgeQpc = 0;
        int64_t maxAgeQpc = 0;
        uint64_t ages = 0;
    };

    MarkerDiag marker;
    std::atomic<int64_t> markerFrequency { 0 };
    std::atomic<uint32_t> markerHook { 0 };
    std::atomic_bool enableCallLogged { false };

    // Two different code paths can mark a frame: the frame generation reads our context from its
    // swapchain's private data and marks for us, and this fork's own set_fg_type marks as well. They both
    // end up in the same entry point, so the only way to tell them apart is the thread that set this.
    thread_local bool markerFromOwnCall = false;

    HRESULT(STDMETHODCALLTYPE* o_UpdateAntiLagState)(AMD::AntiLag2DX12::IAmdExtAntiLagApi*, void*) = nullptr;

    int64_t MarkerFrequency()
    {
        if (auto cached = markerFrequency.load(); cached != 0)
            return cached;

        LARGE_INTEGER frequency {};
        QueryPerformanceFrequency(&frequency);
        markerFrequency.store(frequency.QuadPart);

        return frequency.QuadPart;
    }

    // Our own per frame call, UpdateAntiLagState(nullptr). It runs on the app thread at the end of the
    // present, the markers below run on the presenter thread, so the two interleave.
    void RecordUpdate()
    {
        const auto now = QpcNow();
        const auto frequency = MarkerFrequency();

        bool sample = false;
        uint64_t count = 0;
        double gapMs = 0.0;

        {
            std::scoped_lock lock(marker.mutex);

            ++marker.updates;

            const auto gapQpc = marker.lastUpdateQpc != 0 ? now - marker.lastUpdateQpc : 0;
            marker.lastUpdateQpc = now;
            ++marker.updatesSinceMarker;

            count = marker.updates;
            sample = count <= 20;
            gapMs = frequency != 0 ? (double) gapQpc * 1000.0 / (double) frequency : 0.0;
        }

        if (sample)
            LOG_INFO("[Al2Marker] update {} gap {:.3f} ms", count, gapMs);
    }

    void RecordEndOfFrame()
    {
        std::scoped_lock lock(marker.mutex);
        ++marker.endOfFrame;
    }

    void RecordMarker(bool interpolated, bool ours)
    {
        const auto now = QpcNow();
        const auto frequency = MarkerFrequency();

        bool sample = false;
        bool late = false;
        bool report = false;
        uint64_t callCount = 0;
        uint64_t updateIndex = 0;
        uint64_t updatesBefore = 0;
        double gapMs = 0.0;
        double ageMs = 0.0;

        uint64_t realCount = 0;
        uint64_t generatedCount = 0;
        uint64_t oursReal = 0;
        uint64_t oursGenerated = 0;
        uint64_t theirsReal = 0;
        uint64_t theirsGenerated = 0;
        uint64_t gapCount = 0;
        uint64_t underOneMs = 0;
        uint64_t realAfterReal = 0;
        uint64_t interpAfterInterp = 0;
        uint64_t updates = 0;
        uint64_t endOfFrame = 0;
        uint64_t otherCalls = 0;
        uint64_t enableCalls = 0;
        uint64_t afterNone = 0;
        uint64_t afterOne = 0;
        uint64_t afterTwo = 0;
        uint64_t afterMore = 0;
        uint64_t ageCount = 0;
        int64_t sumGapQpc = 0;
        int64_t minGapQpc = 0;
        int64_t maxGapQpc = 0;
        int64_t sumAgeQpc = 0;
        int64_t minAgeQpc = 0;
        int64_t maxAgeQpc = 0;

        {
            std::scoped_lock lock(marker.mutex);

            ++marker.calls;

            if (interpolated)
            {
                ++marker.interpolated;

                if (ours)
                    ++marker.oursGenerated;
                else
                    ++marker.theirsGenerated;
            }
            else
            {
                ++marker.real;

                if (ours)
                    ++marker.oursReal;
                else
                    ++marker.theirsReal;
            }

            if (marker.haveLastType)
            {
                if (!interpolated && !marker.lastWasInterpolated)
                    ++marker.realAfterReal;
                else if (interpolated && marker.lastWasInterpolated)
                    ++marker.interpAfterInterp;
            }

            marker.lastWasInterpolated = interpolated;
            marker.haveLastType = true;

            const auto gapQpc = marker.lastMarkerQpc != 0 ? now - marker.lastMarkerQpc : 0;
            marker.lastMarkerQpc = now;

            if (gapQpc > 0)
            {
                ++marker.gaps;
                marker.sumGapQpc += gapQpc;

                if (marker.minGapQpc == 0 || gapQpc < marker.minGapQpc)
                    marker.minGapQpc = gapQpc;

                if (gapQpc > marker.maxGapQpc)
                    marker.maxGapQpc = gapQpc;

                // A pair that is not separated at all is what a frame rate clamped to its maximum looks like
                if (frequency != 0 && gapQpc < frequency / 1000)
                    ++marker.underOneMs;

                gapMs = frequency != 0 ? (double) gapQpc * 1000.0 / (double) frequency : 0.0;

                // Printed only a bounded number of times: the point is to catch the first pairs that land
                // on top of each other, not to write 200 lines a second on the presenter thread
                if (frequency != 0 && gapQpc < frequency / 1000 && marker.lateLogs < 40)
                {
                    late = true;
                    ++marker.lateLogs;
                }
            }

            // Which Update this marker belongs to: the index of the last one seen, how many came since the
            // previous marker, and how long ago it was. Real frame N of the app can be presented after the
            // Update of frame N+1, and that shift is visible right here.
            updateIndex = marker.updates;
            updatesBefore = marker.updatesSinceMarker;

            if (updatesBefore == 0)
                ++marker.markersAfterNone;
            else if (updatesBefore == 1)
                ++marker.markersAfterOne;
            else if (updatesBefore == 2)
                ++marker.markersAfterTwo;
            else
                ++marker.markersAfterMore;

            marker.updatesSinceMarker = 0;

            if (marker.lastUpdateQpc != 0 && now >= marker.lastUpdateQpc)
            {
                const auto ageQpc = now - marker.lastUpdateQpc;
                ++marker.ages;
                marker.sumAgeQpc += ageQpc;

                if (marker.minAgeQpc == 0 || ageQpc < marker.minAgeQpc)
                    marker.minAgeQpc = ageQpc;

                if (ageQpc > marker.maxAgeQpc)
                    marker.maxAgeQpc = ageQpc;

                ageMs = frequency != 0 ? (double) ageQpc * 1000.0 / (double) frequency : 0.0;
            }

            sample = marker.calls <= 80;

            if (marker.reportQpc == 0 || (frequency != 0 && now - marker.reportQpc >= frequency * 2))
            {
                report = true;
                marker.reportQpc = now;
            }

            callCount = marker.calls;
            realCount = marker.real;
            generatedCount = marker.interpolated;
            oursReal = marker.oursReal;
            oursGenerated = marker.oursGenerated;
            theirsReal = marker.theirsReal;
            theirsGenerated = marker.theirsGenerated;
            gapCount = marker.gaps;
            underOneMs = marker.underOneMs;
            realAfterReal = marker.realAfterReal;
            interpAfterInterp = marker.interpAfterInterp;
            updates = marker.updates;
            endOfFrame = marker.endOfFrame;
            otherCalls = marker.otherCalls;
            enableCalls = marker.enableCalls;
            afterNone = marker.markersAfterNone;
            afterOne = marker.markersAfterOne;
            afterTwo = marker.markersAfterTwo;
            afterMore = marker.markersAfterMore;
            ageCount = marker.ages;
            sumGapQpc = marker.sumGapQpc;
            minGapQpc = marker.minGapQpc;
            maxGapQpc = marker.maxGapQpc;
            sumAgeQpc = marker.sumAgeQpc;
            minAgeQpc = marker.minAgeQpc;
            maxAgeQpc = marker.maxAgeQpc;
        }

        if (sample)
            LOG_INFO("[Al2Marker] call {} type {} from {} gap {:.3f} ms after update {} ({} updates since previous "
                     "marker, {:.3f} ms ago)",
                     callCount, interpolated ? "generated" : "real", ours ? "this fork" : "frame generation", gapMs,
                     updateIndex, updatesBefore, ageMs);

        if (late)
            LOG_INFO("[Al2Marker] call {} type {} from {} gap {:.3f} ms is under 1 ms", callCount,
                     interpolated ? "generated" : "real", ours ? "this fork" : "frame generation", gapMs);

        if (report)
        {
            const double average =
                gapCount != 0 && frequency != 0 ? (double) sumGapQpc / (double) gapCount * 1000.0 / (double) frequency : 0.0;
            const double minimum = frequency != 0 ? (double) minGapQpc * 1000.0 / (double) frequency : 0.0;
            const double maximum = frequency != 0 ? (double) maxGapQpc * 1000.0 / (double) frequency : 0.0;
            const double ageAverage =
                ageCount != 0 && frequency != 0 ? (double) sumAgeQpc / (double) ageCount * 1000.0 / (double) frequency : 0.0;
            const double ageMinimum = frequency != 0 ? (double) minAgeQpc * 1000.0 / (double) frequency : 0.0;
            const double ageMaximum = frequency != 0 ? (double) maxAgeQpc * 1000.0 / (double) frequency : 0.0;

            LOG_INFO("[Al2Marker] real {} generated {} gap avg {:.3f} ms min {:.3f} max {:.3f} under 1 ms {} "
                     "real twice {} generated twice {}",
                     realCount, generatedCount, average, minimum, maximum, underOneMs, realAfterReal, interpAfterInterp);

            LOG_INFO("[Al2Marker] updates {} end of frame {} enable {} other {} markers after 0/1/2/more updates "
                     "{}/{}/{}/{}, marker age avg {:.3f} ms min {:.3f} max {:.3f}",
                     updates, endOfFrame, enableCalls, otherCalls, afterNone, afterOne, afterTwo, afterMore, ageAverage,
                     ageMinimum, ageMaximum);

            LOG_INFO("[Al2Marker] markers from this fork real {} generated {}, from the frame generation real {} "
                     "generated {}",
                     oursReal, oursGenerated, theirsReal, theirsGenerated);
        }
    }

    HRESULT STDMETHODCALLTYPE hkUpdateAntiLagState(AMD::AntiLag2DX12::IAmdExtAntiLagApi* This, void* pData)
    {
        const auto result = o_UpdateAntiLagState(This, pData);

        // One entry point carries three different things, and they must not be counted as each other:
        // null is our own per frame update, version 1 is the enable call, version 2 carries either a frame
        // type (SetFrameGenFrameType) or an end of frame marker, told apart by which flag is set
        if (pData == nullptr)
        {
            RecordUpdate();
            return result;
        }

        const auto size = *(const uint32_t*) pData;
        const auto version = *((const uint32_t*) pData + 1);

        if (version == 1)
        {
            {
                std::scoped_lock lock(marker.mutex);
                ++marker.enableCalls;
            }

            if (size >= sizeof(AMD::AntiLag2DX12::APIData_v1) && !enableCallLogged.exchange(true))
            {
                const auto& data = *(const AMD::AntiLag2DX12::APIData_v1*) pData;
                LOG_INFO("[Al2Marker] enable call, mode {} max fps {}, result {:X}", data.eMode, data.maxFPS, (UINT) result);
            }
        }
        else if (version == 2 && size >= sizeof(AMD::AntiLag2DX12::APIData_v2))
        {
            const auto& data = *(const AMD::AntiLag2DX12::APIData_v2*) pData;

            if (data.flags.signalFgFrameType != 0)
                RecordMarker(data.flags.isInterpolatedFrame != 0, markerFromOwnCall);
            else if (data.flags.signalEndOfFrameIdx != 0)
                RecordEndOfFrame();
            else
            {
                std::scoped_lock lock(marker.mutex);
                ++marker.otherCalls;
            }
        }

        return result;
    }
}

// One hook is enough, every interface of that driver shares the vtable. Called once the DX12 interface is
// ours; the DX11 one answers the same way but never sees a frame type
static void HookAntiLagApi(AMD::AntiLag2DX12::IAmdExtAntiLagApi* api)
{
    if (api == nullptr)
        return;

    uint32_t expected = 0;
    if (!markerHook.compare_exchange_strong(expected, 1))
        return;

    auto vtable = *(void***) api;

    // IUnknown takes the first three slots, UpdateAntiLagState is the fourth
    if (vtable == nullptr || vtable[3] == nullptr)
    {
        LOG_WARN("[Al2Marker] no UpdateAntiLagState to hook, frame markers are not timed");
        return;
    }

    o_UpdateAntiLagState = (decltype(o_UpdateAntiLagState)) vtable[3];

    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&(PVOID&) o_UpdateAntiLagState, hkUpdateAntiLagState);

    if (DetourTransactionCommit() != NO_ERROR)
    {
        o_UpdateAntiLagState = nullptr;
        LOG_WARN("[Al2Marker] hooking UpdateAntiLagState failed, frame markers are not timed");
    }
    else
    {
        LOG_INFO("[Al2Marker] UpdateAntiLagState hooked, every frame type of the frame generation is timed");
    }
}

void Al2Diag::Begin(const char* label)
{
    std::scoped_lock lock(diag.mutex);

    diag.label = label != nullptr ? label : "unknown";
    diag.heldQpc = 0;
    diag.frames = 0;
    diag.delayed = 0;
    diag.skipped = 0;
    diag.gapQpc = 0;
    diag.gaps = 0;
    diag.presentQpc = 0;
    diag.presents = 0;
    diag.unpacedPresents = 0;
    diag.tearingPresents = 0;
    diag.reportQpc = 0;
}

void Al2Diag::Present(int64_t qpcTicks, unsigned syncInterval, unsigned flags)
{
    std::scoped_lock lock(diag.mutex);

    if (qpcTicks > 0)
    {
        diag.presentQpc += qpcTicks;
        ++diag.presents;
    }

    // A present with no sync interval and tearing allowed returns as soon as it is queued: the driver
    // never got to pace it, so it also has no way to derive the real frame cadence from it
    if (syncInterval == 0)
        ++diag.unpacedPresents;

    if ((flags & DXGI_PRESENT_ALLOW_TEARING) != 0)
        ++diag.tearingPresents;
}

void Al2Diag::Frame(int64_t heldQpc, int64_t appGapQpc, HRESULT result)
{
    std::scoped_lock lock(diag.mutex);

    diag.heldQpc += heldQpc;
    ++diag.frames;

    if (result == S_FALSE)
        ++diag.skipped;
    else
        ++diag.delayed;

    if (appGapQpc > 0)
    {
        diag.gapQpc += appGapQpc;
        ++diag.gaps;
    }

    const auto frequency = QpcFrequency();
    const auto now = QpcNow();

    if (diag.reportQpc == 0)
    {
        diag.reportQpc = now;
        return;
    }

    if (now - diag.reportQpc < frequency * 2)
        return;

    diag.reportQpc = now;

    const auto frames = diag.frames;
    const auto held = diag.heldQpc;
    const auto delayed = diag.delayed;
    const auto skipped = diag.skipped;
    const auto gaps = diag.gaps;
    const auto gap = diag.gapQpc;
    const auto presents = diag.presents;
    const auto presented = diag.presentQpc;
    const auto unpaced = diag.unpacedPresents;
    const auto tearing = diag.tearingPresents;

    diag.frames = 0;
    diag.heldQpc = 0;
    diag.delayed = 0;
    diag.skipped = 0;
    diag.gaps = 0;
    diag.gapQpc = 0;
    diag.presents = 0;
    diag.presentQpc = 0;
    diag.unpacedPresents = 0;
    diag.tearingPresents = 0;

    LOG_INFO("AntiLag 2.0 {} held {:.2f} ms per frame on average, over {} frames, {} delayed / {} no pacing, "
             "app {:.2f} ms/frame, present {:.2f} ms, {} presents ({} unsynced / {} tearing)",
             diag.label, frames > 0 ? (double) held / (double) frequency * 1000.0 / (double) frames : 0.0, frames,
             delayed, skipped, gaps > 0 ? (double) gap / (double) frequency * 1000.0 / (double) gaps : 0.0,
             presents > 0 ? (double) presented / (double) frequency * 1000.0 / (double) presents : 0.0, presents,
             unpaced, tearing);
}

bool SetFfxAntiLag2Data(IUnknown* swapchain, AMD::AntiLag2DX12::Context* context, bool enabled, bool log)
{
    if (swapchain == nullptr || (enabled && context == nullptr))
        return false;

    IDXGISwapChain1* dxgiSwapchain = nullptr;
    if (FAILED(swapchain->QueryInterface(IID_PPV_ARGS(&dxgiSwapchain))) || dxgiSwapchain == nullptr)
        return false;

    // FFX reads this same key on its presenter thread and calls SetFrameGenFrameType only when the flag is
    // set, so writing our context with the flag cleared keeps the whole Anti-Lag 2 path alive and stops
    // only the frame type tagging. That is the one variable the experiment needs to isolate.
    const bool tagging = enabled && Config::Instance()->GenshinAntiLag2FgTagging.value_or_default();

    FfxAntiLag2Data data { context, tagging };
    const auto result = dxgiSwapchain->SetPrivateData(IID_IFfxAntiLag2Data, sizeof(data), &data);

    if (log)
    {
        // Read it back: FSR's presenter reads the same key on its own thread before every present, so a
        // value that survives the round trip is the one it will see
        FfxAntiLag2Data readBack {};
        UINT readBackSize = sizeof(readBack);
        const auto readResult = dxgiSwapchain->GetPrivateData(IID_IFfxAntiLag2Data, &readBackSize, &readBack);

        DXGI_SWAP_CHAIN_DESC1 desc {};
        if (SUCCEEDED(dxgiSwapchain->GetDesc1(&desc)))
            LOG_INFO("AntiLag 2.0 swapchain {:X}: {}x{}, {} buffers, swap effect {}, flags {:X}", (size_t) dxgiSwapchain,
                     desc.Width, desc.Height, desc.BufferCount, (UINT) desc.SwapEffect, (UINT) desc.Flags);

        // The driver only paces while the window is the fullscreen app flipped to the display's main plane, or
        // while it covers its whole output. GetFullscreenState only reports the state of THIS swapchain, and
        // this one is always created windowed by the port, so it says nothing about what the game asked for.
        // What the driver looks at is the window: its rect against the monitor, its style, and whether DWM
        // still composes it. Those are what is logged here.
        BOOL fullscreen = FALSE;
        IDXGIOutput* output = nullptr;
        dxgiSwapchain->GetFullscreenState(&fullscreen, &output);

        if (output != nullptr)
            output->Release();

        DXGI_SWAP_CHAIN_DESC dd {};
        IDXGISwapChain* swapChain = nullptr;
        bool haveDesc = false;

        if (SUCCEEDED(dxgiSwapchain->QueryInterface(IID_PPV_ARGS(&swapChain))) && swapChain != nullptr)
        {
            haveDesc = SUCCEEDED(swapChain->GetDesc(&dd));
            swapChain->Release();
        }

        if (!haveDesc)
            return SUCCEEDED(result);

        HWND window = dd.OutputWindow;
        RECT windowRect {};
        RECT clientRect {};
        GetWindowRect(window, &windowRect);
        GetClientRect(window, &clientRect);

        MONITORINFO monitorInfo {};
        monitorInfo.cbSize = sizeof(monitorInfo);
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitorInfo);

        const LONG windowWidth = windowRect.right - windowRect.left;
        const LONG windowHeight = windowRect.bottom - windowRect.top;
        const LONG clientWidth = clientRect.right - clientRect.left;
        const LONG clientHeight = clientRect.bottom - clientRect.top;
        const LONG monitorWidth = monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left;
        const LONG monitorHeight = monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top;

        // Independent flip needs the window to sit exactly on the output; anything smaller is composed by DWM
        const bool coversOutput = clientWidth >= monitorWidth && clientHeight >= monitorHeight &&
                                  windowRect.left <= monitorInfo.rcMonitor.left &&
                                  windowRect.top <= monitorInfo.rcMonitor.top;

        const auto style = GetWindowLongPtrW(window, GWL_STYLE);
        const auto exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);

        LOG_INFO("AntiLag 2.0 window {:X}: swapchain fullscreen {}, desc windowed {}, client {}x{}, window {}x{} at "
                 "{},{} on a {}x{} output, covers output {}, style popup {} caption {} topmost {}",
                 (size_t) window, fullscreen, dd.Windowed, clientWidth, clientHeight, windowWidth, windowHeight,
                 windowRect.left, windowRect.top, monitorWidth, monitorHeight, coversOutput,
                 (style & WS_POPUP) != 0, (style & WS_CAPTION) == WS_CAPTION, (exStyle & WS_EX_TOPMOST) != 0);

        LOG_INFO("AntiLag 2.0 private data {} on {:X} with frame type tagging {}, read back {:X} ({}), context {:X}",
                 enabled ? "set" : "cleared", (size_t) dxgiSwapchain, tagging ? "on" : "off", (UINT) readResult,
                 readBack.context == context ? "ours" : "not ours", (size_t) context);
    }

    dxgiSwapchain->Release();

    return SUCCEEDED(result);
}

inline HRESULT AntiLag2::al2_sleep()
{
    int max_fps = 0;

    // TODO: test more, config for this?

    // if (effective_fg_state && minimum_interval_us != 0) {
    //     static uint64_t previous_frame_time = 0;
    //     uint64_t current_time = Util::GetTimestamp();
    //     uint64_t frame_time = current_time - previous_frame_time;
    //     if (frame_time < 1000 * minimum_interval_us) {
    //         if (auto res = eepy(minimum_interval_us * 1000 - frame_time); res)
    //             LOG_ERROR("Sleep command failed: {}", res);
    //     }
    //     previous_frame_time = Util::GetTimestamp();
    // } else {
    //     max_fps = minimum_interval_us > 0 ? (int) std::round(1000000.0f / minimum_interval_us) : 0;
    // }
    max_fps = minimum_interval_us > 0 ? (int) std::round(1000000.0f / minimum_interval_us) : 0;

    HRESULT result = {};

    // Fork only: the driver answers S_OK whether or not it held anything, so the call itself is timed.
    // frame_gap is the distance to this input's previous call, which is the game's own frame time.
    static std::atomic_int64_t previousCallQpc { 0 };
    const auto beforeQpc = QpcNow();
    const auto previousQpc = previousCallQpc.exchange(beforeQpc);

    // auto pre_sleep = Util::GetTimestamp();

    if (dx12_ctx.m_pAntiLagAPI)
        result = AMD::AntiLag2DX12::Update(&dx12_ctx, is_enabled(), max_fps);
    else if (dx11_ctx.m_pAntiLagAPI)
        result = AMD::AntiLag2DX11::Update(&dx11_ctx, is_enabled(), max_fps);

    const auto afterQpc = QpcNow();
    Al2Diag::Frame(afterQpc - beforeQpc, previousQpc != 0 ? beforeQpc - previousQpc : 0, result);

    // Fork only: this is the path the game really reaches, and the summary only shows its average - a
    // hold of this length is one frame that waited a whole story inside the driver, and the frame it
    // lands on is the frame the player sees as a stall
    if (Config::Instance()->GenshinFgDiag.value_or_default())
    {
        static std::atomic_int64_t qpf { 0 };

        if (qpf.load() == 0)
        {
            LARGE_INTEGER frequency {};
            QueryPerformanceFrequency(&frequency);
            qpf.store(frequency.QuadPart);
        }

        if (qpf.load() > 0 && (afterQpc - beforeQpc) * 1000 > qpf.load() * 8)
            LOG_ERROR("[Al2Hold] framework UpdateAntiLagState held {:.2f} ms, maxFps {}, fgGenerating {}, enabled {}",
                      (double) (afterQpc - beforeQpc) * 1000.0 / (double) qpf.load(), max_fps,
                      (int) fgGenerating.load(), (int) is_enabled());
    }

    // log_event("al2_sleep", "{}", Util::GetTimestamp() - pre_sleep);

    LOG_TRACE_LOWLATENCY("FSR Anti-Lag 2.0 Call Spot: {}",
                         current_call_spot == CallSpot::SimulationStart ? "SimulationStart" : "SleepCall");

    return result;
}

// HACK: To make AL2 somewhat work with MFG
void AntiLag2::set_fg_type(bool interpolated, uint64_t frame_id)
{
    const bool afterGenerated = std::exchange(previous_interpolated, interpolated);

    // The frame generation can mark the frames itself (it reads our context out of the swapchain's private
    // data), in which case this marking is a second opinion on the same presents and only adds markers the
    // driver never asked for. Off leaves the frame types entirely to the frame generation.
    if (!Config::Instance()->GenshinAntiLag2OwnMarker.value_or_default())
        return;

    // Every call is one present and one present carries one frame type, so one marker is what the driver
    // expects. The pair below sends two on the transition out of a generated frame, which shows up as two
    // markers a few microseconds apart and a frame rate the driver cannot derive anything sane from.
    const bool single = Config::Instance()->GenshinAntiLag2SingleMarker.value_or_default();

    markerFromOwnCall = true;

    if (single)
    {
        AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, interpolated);
    }
    else
    {
        if (afterGenerated || interpolated)
            AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, true);

        if (afterGenerated || !interpolated)
            AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, false);
    }

    markerFromOwnCall = false;
}

bool AntiLag2::init(IUnknown* pDevice)
{
    if (!dx12_ctx.m_pAntiLagAPI && !dx11_ctx.m_pAntiLagAPI && pDevice)
    {
        // Specifically for Linux where the amdxc64.dll may not be loaded yet
        {
            std::scoped_lock lock(amdxc64_load_mutex);
            LoadLibraryA("amdxc64.dll");
            amdxc64_load_times++;
        }

        HRESULT hr = pDevice->QueryInterface(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dx12_device));
        if (hr == S_OK)
        {
            Amdxc64Hooks::giveGameAl2Proxy = false;
            ScopedSkipVulkanHooks skipVulkanHooks {};

            // Not AMD::AntiLag2DX12::Initialize: it resolves amdxc64.dll with GetModuleHandleA, which on a
            // machine with two GPUs of this vendor is the 140 KB forwarding stub of whichever package loaded
            // first. That extension is not bound to this device, answers S_OK to everything and never holds
            // the CPU. CreateFlipMeter resolves the device's own package for exactly the same reason.
            auto createInterface = Amdxc64Hooks::CreateInterfaceForDevice(dx12_device);
            AMD::AntiLag2DX12::IAmdExtAntiLagApi* antiLagApi = nullptr;
            HRESULT init_return = createInterface != nullptr
                                      ? createInterface(dx12_device, IID_IAmdExtAntiLagApi, (void**) &antiLagApi)
                                      : E_NOINTERFACE;

            if (SUCCEEDED(init_return) && antiLagApi != nullptr)
            {
                dx12_ctx.m_pAntiLagAPI = antiLagApi;
                HookAntiLagApi(antiLagApi);

                // What the SDK's Initialize does once it has the interface: start out disabled, the first
                // Update then flips it to enabled
                AMD::AntiLag2DX12::APIData_v1 data {};
                data.uiSize = sizeof(data);
                data.uiVersion = 1;
                data.eMode = 2;
                data.sControlStr = nullptr;
                data.uiControlStrLength = 0;
                data.maxFPS = 0;

                antiLagApi->UpdateAntiLagState(&data);
                init_return = S_OK;
            }
            else
            {
                init_return = SUCCEEDED(init_return) ? E_NOINTERFACE : init_return;
            }

            Amdxc64Hooks::giveGameAl2Proxy = true;

            if (init_return == S_OK)
            {
                Al2Diag::Begin("DX12 (framework)");
                LOG_INFO("FSR Anti-Lag 2.0 DX12 initialized, interface from the device's own driver package");
                return true;
            }
            else
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX12 initialization failed: {:X}", (UINT) init_return);
                dx12_device->Release();
                dx12_device = nullptr;
            }
        }
        else
        {
            // dxvk + windows, antilag2 dx11 calls vkCreateDevice late and kills the overlay
            ScopedSkipVulkanHooks skipVulkanHooks {};
            HRESULT init_return = AMD::AntiLag2DX11::Initialize(&dx11_ctx);
            if (init_return == S_OK)
            {
                Al2Diag::Begin("DX11 (framework)");
                LOG_INFO("FSR Anti-Lag 2.0 DX11 initialized");
                return true;
            }
            else
            {
                LOG_INFO("FSR Anti-Lag 2.0 DX11 initialization failed");
            }
        }
    }
    else
    {
        LOG_WARN("Initialization of FSR Anti-Lag 2.0 was attempted while the context is not null");
    }

    return false;
}

void AntiLag2::deinit()
{
    // Before anything is released: the presenter thread reads this on every present and must find the
    // context disabled, not freed
    detach_swapchain();

    if (dx12_ctx.m_pAntiLagAPI)
    {
        // WAR for AL2 not deiniting properly when it's enabled
        AMD::AntiLag2DX12::Update(&dx12_ctx, false, 0);

        if (!AMD::AntiLag2DX12::DeInitialize(&dx12_ctx))
            LOG_INFO("FSR Anti-Lag 2.0 DX12 deinitialized");
    }

    // Held while the context lives
    if (dx12_device != nullptr)
    {
        dx12_device->Release();
        dx12_device = nullptr;
    }

    if (dx11_ctx.m_pAntiLagAPI && !AMD::AntiLag2DX11::DeInitialize(&dx11_ctx))
        LOG_INFO("FSR Anti-Lag 2.0 DX11 deinitialized");

    // AntiLag 2 calls run in amdxc64, unloaded only after them
    {
        std::scoped_lock lock(amdxc64_load_mutex);

        const auto module = GetModuleHandleA("amdxc64.dll");
        for (uint64_t i = 0; i < amdxc64_load_times; i++)
            FreeLibrary(module);

        amdxc64_load_times = 0;
    }
}

void* AntiLag2::get_tech_context()
{
    if (dx12_ctx.m_pAntiLagAPI)
        return &dx12_ctx;
    else if (dx11_ctx.m_pAntiLagAPI)
        return &dx11_ctx;

    return nullptr;
}

void AntiLag2::attach_swapchain(IUnknown* swapchain)
{
    // Nothing to attach for the DX11 extension, it never looks at generated frames
    if (swapchain == nullptr || dx12_ctx.m_pAntiLagAPI == nullptr)
        return;

    auto previous = attached_swapchain.exchange(swapchain);

    if (previous == swapchain)
        return;

    // A resolution change replaces the swapchain. The old one is left with a disabled entry pointing at
    // a context that stays alive, so a presenter thread still inside it can't reach a freed API.
    if (previous != nullptr)
        SetFfxAntiLag2Data(previous, &dx12_ctx, false, false);

    SetFfxAntiLag2Data(swapchain, &dx12_ctx, true, true);
}

void AntiLag2::detach_swapchain()
{
    if (auto swapchain = attached_swapchain.exchange(nullptr); swapchain != nullptr)
        SetFfxAntiLag2Data(swapchain, &dx12_ctx, false, true);
}

void AntiLag2::end_of_frame()
{
    // MarkEndOfFrameRendering is the SDK's render thread call: it tells the driver that the app frame's
    // work has been submitted and that whatever follows is generated. The frame generation swapchain does
    // not send it on its own (only SetFrameGenFrameType), so without this the driver knows which presents
    // are generated but never when the app frame ended, which is exactly the timing it needs to pace.
    if (dx12_ctx.m_pAntiLagAPI == nullptr)
        return;

    AMD::AntiLag2DX12::MarkEndOfFrameRendering(&dx12_ctx);
}

// Fork only. The frame type belongs to one flip of the swapchain, so it is sent from where that flip is
// presented, not from the frame generation's own output path: the driver matches the marker to the next
// present of the context's swapchain, and between our call spot and the present there are two flips and a
// thread switch. Without the match it takes both flips of an app frame for game frames, which doubles the
// rate it reports and halves its idea of a frame time.
void AntiLag2::set_frame_gen_type(bool interpolated)
{
    if (dx12_ctx.m_pAntiLagAPI == nullptr)
        return;

    AMD::AntiLag2DX12::SetFrameGenFrameType(&dx12_ctx, interpolated);
}

void AntiLag2::set_fg_generating(bool generating)
{
    fgGenerating.store(generating);
}

bool AntiLag2::fg_is_generating()
{
    return fgGenerating.load();
}

void AntiLag2::get_sleep_status(SleepParams* sleep_params)
{
    sleep_params->low_latency_enabled = is_enabled();
    sleep_params->fullscreen_vrr = true;
    sleep_params->control_panel_vsync_override = false;
}

void AntiLag2::set_sleep_mode(SleepMode* sleep_mode)
{
    // UNUSED:
    // low_latency_boost
    // use_markers_to_optimize

    low_latency_enabled = sleep_mode->low_latency_enabled;
    minimum_interval_us =
        sleep_mode->minimum_interval_us; // don't convert to fps due to fg fps limit fallback using intervals
}

void AntiLag2::sleep(std::optional<uint32_t> frame_id)
{
    last_sleep_framecount = simulation_framecount;

    // Inputs that only sleep (OptiScaler's present markers) never send a simulation start to switch with
    if (simulation_framecount == 0)
        current_call_spot = CallSpot::SleepCall;

    if (current_call_spot == CallSpot::SleepCall)
        al2_sleep();
}

void AntiLag2::set_marker(IUnknown* pDevice, const MarkerParams& marker_params)
{
    switch (marker_params.marker_type)
    {
    case MarkerType::SIMULATION_START:
        simulation_framecount++;

        if (last_sleep_framecount + call_spot_switch_threshold < simulation_framecount)
            current_call_spot = CallSpot::SimulationStart;
        else
            current_call_spot = CallSpot::SleepCall;

        if (current_call_spot == CallSpot::SimulationStart)
            al2_sleep();
        break;

    case MarkerType::PRESENT_START:
        AMD::AntiLag2DX12::MarkEndOfFrameRendering(&dx12_ctx);
        break;
    }
}

void AntiLag2::set_async_marker(IUnknown* pCommandQueue, const MarkerParams& marker_params)
{
    if (marker_params.marker_type == MarkerType::OUT_OF_BAND_PRESENT_START)
    {
        // A present with the previous one's frame id is a generated frame
        set_fg_type(marker_params.interpolated.value_or(previous_oob_frame_id == marker_params.frame_id),
                    marker_params.frame_id);
        previous_oob_frame_id = marker_params.frame_id;
    }
}

// Anti-Lag 2 of the driver, driven by OptiScaler itself. The game has no low latency API of its own,
// so OptiScaler's output would never start for it. Two ways to reach the driver:
//  - the DX11 extension of amdxx64, one Update per frame and nothing else
//  - the DX12 extension on the device the frames are actually presented on, plus the two calls the
//    SDK asks for while a frame generation is on
// Measured on this port the DX11 one gets S_OK but the driver holds nothing (0.04 ms): the frames are
// presented on the DX12 swapchain of the interop, the DX11 one is hidden and presented without waiting,
// so it carries no timing to hold against. The DX12 one sees the presents that reach the display.
namespace AntiLag2Self
{
    namespace
    {
        AMD::AntiLag2DX11::Context dx11Context {};
        AMD::AntiLag2DX12::Context dx12Context {};
        ID3D12Device* dx12Device = nullptr;

        std::mutex contextMutex;
        // 0 not started, 1 running, -1 the driver doesn't offer it or it stopped working
        std::atomic_int state { 0 };
        // 1 the DX11 extension, 2 the DX12 one, 0 until one of them started
        std::atomic_int api { 0 };
        std::atomic_uint failures { 0 };

        // The swapchain the frames are presented on, and the one that already carries our context in its
        // private data. Only the render thread touches them.
        std::atomic<void*> fgSwapchain { nullptr };
        std::atomic<void*> fgSwapchainRegistered { nullptr };

        // Which module owns an object's vtable. The driver's Anti-Lag 2 object lives in amdxc64, the
        // proxy this project hands to games lives in this dll, and only one of the two can hold a CPU.
        std::string objectModule(const void* object)
        {
            if (object == nullptr)
                return "null";

            const auto vtable = *reinterpret_cast<const void* const*>(object);
            HMODULE module = nullptr;

            if (vtable != nullptr &&
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR) vtable, &module) &&
                module != nullptr)
            {
                char path[MAX_PATH] {};
                if (GetModuleFileNameA(module, path, MAX_PATH) > 0)
                    return path;
            }

            return "unmapped";
        }

        const char* apiName() { return api.load() == 2 ? "DX12" : "DX11"; }

        bool startDx12(IUnknown* device)
        {
            if (device == nullptr)
                return false;

            ID3D12Device* d3d12Device = nullptr;
            if (FAILED(device->QueryInterface(IID_PPV_ARGS(&d3d12Device))) || d3d12Device == nullptr)
                return false;

            // Not AMD::AntiLag2DX12::Initialize: that one takes amdxc64 through GetModuleHandleA, which
            // is the first copy loaded. On a machine with two GPUs of this vendor that is a 140 KB
            // forwarding stub of the other package (the real one next to the device's driver is 140 MB),
            // and the extension it hands out is not bound to this device. It answers S_OK all the same,
            // and every Update then returns without holding a single microsecond - which is exactly what
            // the driver's own Anti-Lag 2 latency monitor shows as "never called". CreateFlipMeter
            // resolves the device's own package for the same reason.
            Amdxc64Hooks::giveGameAl2Proxy = false;
            const auto createInterface = Amdxc64Hooks::CreateInterfaceForDevice(d3d12Device);
            AMD::AntiLag2DX12::IAmdExtAntiLagApi* antiLagApi = nullptr;
            auto result = createInterface != nullptr ? createInterface(d3d12Device, IID_IAmdExtAntiLagApi, (void**) &antiLagApi)
                                                    : E_NOINTERFACE;
            Amdxc64Hooks::giveGameAl2Proxy = true;

            if (SUCCEEDED(result) && antiLagApi != nullptr)
            {
                dx12Context.m_pAntiLagAPI = antiLagApi;
                HookAntiLagApi(antiLagApi);

                // What the SDK's Initialize does right after it gets the interface: start out disabled,
                // the first per frame call then flips it to enabled
                AMD::AntiLag2DX12::APIData_v1 data {};
                data.uiSize = sizeof(data);
                data.uiVersion = 1;
                data.eMode = 2;
                data.sControlStr = nullptr;
                data.uiControlStrLength = 0;
                data.maxFPS = 0;

                antiLagApi->UpdateAntiLagState(&data);
                result = S_OK;
            }
            else
            {
                result = SUCCEEDED(result) ? E_NOINTERFACE : result;
            }

            if (result != S_OK)
            {
                LOG_INFO("AntiLag 2.0 DX12 is not offered by the driver: {:X}", (UINT) result);
                d3d12Device->Release();
                return false;
            }

            dx12Device = d3d12Device;
            api.store(2);

            {
                char modulePath[MAX_PATH] {};
                if (auto module = GetModuleHandleA("amdxc64.dll"); module != nullptr)
                    GetModuleFileNameA(module, modulePath, MAX_PATH);

                LOG_INFO("AntiLag 2.0 DX12 interface object lives in {}, amdxc64.dll is {}", objectModule(dx12Context.m_pAntiLagAPI),
                         modulePath);
            }

            Al2Diag::Begin("DX12 (self)");
            LOG_INFO("AntiLag 2.0 DX12 started by OptiScaler on the presenting device, held ms in the log below");
            return true;
        }

        bool startDx11()
        {
            auto result = AMD::AntiLag2DX11::Initialize(&dx11Context);

            if (result != S_OK)
            {
                LOG_INFO("AntiLag 2.0 DX11 is not offered by the driver: {:X}", (UINT) result);
                return false;
            }

            api.store(1);
            Al2Diag::Begin("DX11 (self)");
            LOG_INFO("AntiLag 2.0 DX11 started by OptiScaler, the game has no low latency of its own");
            return true;
        }

        bool start(IUnknown* device)
        {
            std::scoped_lock lock(contextMutex);

            if (auto current = state.load(); current != 0)
                return current == 1;

            const auto wanted = Config::Instance()->GenshinAntiLag2Mode.value_or_default();

            // Falling back is deliberate: a device that failed to hand out the DX12 interface may still
            // get the DX11 one, and a held 0 there is more than a never started extension
            if (wanted != 1 && startDx12(device))
            {
                state.store(1);
                return true;
            }

            if (!startDx11())
            {
                state.store(-1);
                return false;
            }

            state.store(1);
            return true;
        }
    }

    bool IsDx12() { return api.load() == 2; }

    void Stop()
    {
        // The frame generation's presenter thread reads this on every present, it has to be told to
        // stop before the context it points to goes away
        if (auto swapchain = fgSwapchainRegistered.exchange(nullptr); swapchain != nullptr)
            SetFfxAntiLag2Data((IUnknown*) swapchain, &dx12Context, false, true);

        std::scoped_lock lock(contextMutex);

        if (dx12Context.m_pAntiLagAPI != nullptr)
        {
            // WAR for AL2 not deiniting properly when it's enabled
            AMD::AntiLag2DX12::Update(&dx12Context, false, 0);
            AMD::AntiLag2DX12::DeInitialize(&dx12Context);
        }

        if (dx12Device != nullptr)
        {
            dx12Device->Release();
            dx12Device = nullptr;
        }

        if (dx11Context.m_pAntiLagAPI != nullptr)
        {
            AMD::AntiLag2DX11::Update(&dx11Context, false, 0);
            AMD::AntiLag2DX11::DeInitialize(&dx11Context);
        }

        if (state.exchange(-1) == 1)
            LOG_INFO("AntiLag 2.0 {} stopped", api.load() == 2 ? "DX12" : "DX11");
    }

    void EndOfFrameRendering()
    {
        if (api.load() != 2 || dx12Context.m_pAntiLagAPI == nullptr)
            return;

        AMD::AntiLag2DX12::MarkEndOfFrameRendering(&dx12Context);
    }

    void Frame(IUnknown* device)
    {
        if (state.load() < 0 || (state.load() == 0 && !start(device)))
            return;

        // No generated frame is coming, so the driver has nothing to pace against and its Update would
        // sit on the fence of a flip that never arrives - a full frame of hold on the thread that has
        // to produce the next one. Skipping the call leaves the driver's state for the resume, which
        // re-sends the frame boundary on the first frame that generates again
        static std::atomic_bool pausedLogged { false };
        const bool paused = !fgGenerating.load();

        if (paused != pausedLogged.load() && !pausedLogged.exchange(paused))
        {
            if (paused)
                LOG_DEBUG("AntiLag 2.0 {} skipping Update, the frame generation is paused",
                          api.load() == 2 ? "DX12" : "DX11");
            else
                LOG_DEBUG("AntiLag 2.0 {} updating again, the frame generation resumed",
                          api.load() == 2 ? "DX12" : "DX11");
        }

        if (paused)
            return;

        const bool useDx12 = api.load() == 2;

        // FSR FI only forwards the frame type to the driver when the presenting swapchain has our
        // context in its private data, and that forward is what tells the driver which of the two
        // presents per game frame is generated. Set once per swapchain.
        if (useDx12)
        {
            auto swapchain = fgSwapchain.load();
            if (swapchain != nullptr && swapchain != fgSwapchainRegistered.load() &&
                SetFfxAntiLag2Data((IUnknown*) swapchain, &dx12Context, true, true))
            {
                fgSwapchainRegistered.store(swapchain);

                if (Config::Instance()->GenshinAntiLag2FgTagging.value_or_default())
                    LOG_INFO("AntiLag 2.0 DX12 handed to the frame generation swapchain, it now marks generated frames");
                else
                    LOG_INFO("AntiLag 2.0 DX12 handed to the frame generation swapchain without frame type tagging, "
                             "the generated frames stay unmarked");
            }
        }

        // Fork only diagnostics: this call is the only place the driver's answer is visible, so it is
        // timed and counted (S_OK = it inserted the delay, S_FALSE = it saw nothing to insert)
        static std::atomic_int64_t lastFrameQpc { 0 };
        const auto before = QpcNow();
        const auto previousQpc = lastFrameQpc.exchange(before);

        auto result = (useDx12 && dx12Context.m_pAntiLagAPI != nullptr)
                          ? dx12Context.m_pAntiLagAPI->UpdateAntiLagState(nullptr)
                          : AMD::AntiLag2DX11::Update(&dx11Context, true, 0);

        const auto after = QpcNow();

        if (FAILED(result))
        {
            // A single failure isn't worth giving up on, a device reset makes a few of them
            if (++failures == 30)
            {
                LOG_WARN("AntiLag 2.0 {} stopped working: {:X}", apiName(), (UINT) result);
                Stop();
            }

            return;
        }

        failures.store(0);

        // Fork only: a hold of this length inside Update is the driver waiting for a generated flip that
        // was announced but never came, and it lands on the thread that has to produce the next frame
        if (Config::Instance()->GenshinFgDiag.value_or_default())
        {
            static std::atomic_int64_t qpf { 0 };

            if (qpf.load() == 0)
            {
                LARGE_INTEGER frequency {};
                QueryPerformanceFrequency(&frequency);
                qpf.store(frequency.QuadPart);
            }

            if (qpf.load() > 0 && (after - before) * 1000 > qpf.load() * 8)
                LOG_ERROR("[Al2Hold] UpdateAntiLagState held {:.2f} ms, fgGenerating={}",
                          (double) (after - before) * 1000.0 / (double) qpf.load(), (int) fgGenerating.load());
        }

        Al2Diag::Frame(after - before, previousQpc != 0 ? before - previousQpc : 0, result);
    }

    void PresentTime(int64_t qpcTicks, unsigned syncInterval, unsigned flags)
    {
        Al2Diag::Present(qpcTicks, syncInterval, flags);
    }

    void RegisterSwapchain(IUnknown* swapchain)
    {
        if (swapchain == nullptr)
            return;

        fgSwapchain.store(swapchain);
    }
}
