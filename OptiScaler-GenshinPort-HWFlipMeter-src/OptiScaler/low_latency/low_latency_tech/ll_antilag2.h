#pragma once

#include "low_latency_tech.h"

#include <ffx_antilag2_dx12.h>
#include <ffx_antilag2_dx11.h>

// Fork only. Anti-Lag 2 answers S_OK whether it held the CPU or not, so the only way to tell a setup
// that works from one the driver ignores is to time the calls ourselves: held is the delay the driver
// inserted, app is the game's own frame time, present is how long the presenting call took - a delay
// the driver puts there instead shows up nowhere else. Both the framework's AntiLag 2 and the self
// driven one feed the same counters; a report goes out every two seconds.
namespace Al2Diag
{
    // A new run: zeroes the counters and sets the label the reports carry
    void Begin(const char* label);

    // One app frame: what the driver held inside Update, the distance to the previous frame's call, and
    // what Update answered - S_OK means it inserted the delay, S_FALSE that it saw nothing to insert
    void Frame(int64_t heldQpc, int64_t appGapQpc, HRESULT result);

    // How long the present took, in QPC ticks, and how it was presented: the driver can only time a
    // present it paced itself, so syncInterval 0 with ALLOW_TEARING is a present it did not pace
    void Present(int64_t qpcTicks, unsigned syncInterval, unsigned flags);
}

class AntiLag2 : public LowLatencyTech
{
  private:
    // Static storage on purpose. The address goes into the presenting swapchain's private data and the
    // frame generation's presenter thread reads it on every present; a context living in this object
    // would be a dangling pointer there the moment the output is rebuilt (resolution change, device
    // lost, output switched in the menu). This memory outlives any deinit, and deinit still clears the
    // private data first so the presenter never calls into a released API.
    static AMD::AntiLag2DX12::Context dx12_ctx;
    AMD::AntiLag2DX11::Context dx11_ctx = {};
    ID3D12Device* dx12_device = nullptr;

    std::mutex amdxc64_load_mutex;
    uint64_t amdxc64_load_times = 0;

    uint32_t minimum_interval_us = 0;

    uint64_t last_sleep_framecount = 0;
    uint64_t simulation_framecount = 0;
    const uint64_t call_spot_switch_threshold = 20;

    uint64_t previous_oob_frame_id = INVALID_ID;
    bool previous_interpolated = false;

    // The swapchain this output's context is in the private data of, and the one it was last seen on
    std::atomic<IUnknown*> attached_swapchain = nullptr;

    HRESULT al2_sleep();

  public:
    AntiLag2() : LowLatencyTech() {}

    // From LowLatencyTech
    bool init(IUnknown* pDevice) override;
    void deinit() override;

    LowLatencyMode get_mode() override { return LowLatencyMode::AntiLag2; };
    void* get_tech_context() override;
    void set_fg_type(bool interpolated, uint64_t frame_id) override;
    void set_low_latency_override(ForceReflex low_latency_override) override
    {
        this->low_latency_override = low_latency_override;
    };
    void set_effective_fg_state(bool effective_fg_state) override { this->effective_fg_state = effective_fg_state; };

    bool is_enabled() override
    {
        return low_latency_override != ForceReflex::InGame ? low_latency_override == ForceReflex::ForceEnable
                                                           : low_latency_enabled;
    };

    void get_sleep_status(SleepParams* sleep_params) override;
    void set_sleep_mode(SleepMode* sleep_mode) override;
    void sleep(std::optional<uint32_t> frame_id) override;
    void set_marker(IUnknown* pDevice, const MarkerParams& marker_params) override;
    void set_async_marker(IUnknown* pCommandQueue, const MarkerParams& marker_params) override;

    // Fork only, from LowLatencyTech. FSR's frame generation marks every generated frame for Anti-Lag 2
    // itself, but only when the swapchain it presents on carries our context in its private data - that
    // is the one place the frame type reaches the driver, because this port's frame generation is FSR's
    // own swapchain and never OptiScaler's FlipMeterSwapChain (which is what calls fg_frame_type).
    void attach_swapchain(IUnknown* swapchain) override;
    void detach_swapchain() override;

    // The render thread half of the DX12 extension: tells the driver the app frame's work is submitted.
    // The frame generation's swapchain never sends it, so in this port nobody would unless it is called
    // right before the present that may generate frames after it. A no-op without a DX12 context.
    // Static because the context it marks is static: the presenter thread of the frame generation holds
    // it for as long as it presents, so the call must not depend on which instance happens to exist.
    static void end_of_frame();

    // The same flag the Update gate reads, for the other end of frame call site: a boundary may only be
    // announced on a frame that really carries generated flips, and what the flip meter saw is the only
    // thing that knows
    static bool fg_is_generating();

    // SetFrameGenFrameType from the presenting thread, immediately before the flip it describes. The SDK
    // asks for the marker there and nowhere else: it is how the driver learns which of the two presents of
    // an app frame is interpolated, and a marker it cannot attach to a flip leaves both of them counted as
    // game frames - which is what an fps of twice the presented rate and a latency of ten frames look like
    // on Radeon's own latency monitor. A no-op without a DX12 context.
    static void set_frame_gen_type(bool interpolated);

    // Whether the frame generation is generating frames right now, told by the presenting thread. Its
    // swapchain presents two flips per app frame while it generates and only one while it is paused
    // (map, menu, loading screen), and the driver expects the pair: with one flip it waits inside
    // Update for the second until it gives up, which lands on the thread that has to produce the next
    // frame. A map that ran at 5 Hz with Update holding 197 ms of every 200 ms frame is what that
    // looks like. While it is false Update is skipped, so the wait never starts.
    static void set_fg_generating(bool generating);
};

// Anti-Lag 2 of the driver driven by OptiScaler itself, for a game that has no low latency API of its
// own (Genshin never calls Reflex, Anti-Lag 2 or XeLL, so there is no input for the output to follow).
// The DX11 extension in amdxx64 needs nothing but one Update per frame: it reads the timing of the
// presents itself and holds the CPU until the frame has to start.
namespace AntiLag2Self
{
    // One call per app frame, right after the game's present returned. Enables one of the driver's two
    // Anti-Lag 2 extensions on the first call and keeps it on, later calls only insert the frame's
    // delay. device is the DX12 device the frames are presented on, required for the DX12 extension.
    void Frame(IUnknown* device);

    // The swapchain the frame generation presents on. FSR 3.1.1 and newer call SetFrameGenFrameType for
    // us, but only when that swapchain carries our context in its private data (the GUID below), which
    // this puts there. Without it the driver sees the generated frames as game frames and paces nothing.
    void RegisterSwapchain(IUnknown* swapchain);

    // The render thread half of the DX12 extension: tells the driver the frame's work is submitted.
    // Only needed while a frame generation runs, harmless otherwise, and a no-op on the DX11 extension.
    void EndOfFrameRendering();

    // True when the DX12 extension is the one running
    bool IsDx12();

    // How long the game's own present call took, in QPC ticks. A driver that inserts its delay inside
    // the present instead of inside Update would show up here and nowhere else, so both are reported.
    void PresentTime(int64_t qpcTicks, unsigned syncInterval, unsigned flags);

    // Turns it off and stops calling into the driver, for a device that is going away
    void Stop();
}

// The private data key FSR's frame generation swapchain reads before every present, and the payload it
// expects: the Anti-Lag 2 context plus whether that context may be used. Shared by both paths above,
// they only differ in which context they hand over.
// {5083ae5b-8070-4fca-8ee5-3582dd367d13}
inline const GUID IID_IFfxAntiLag2Data = { 0x5083ae5b, 0x8070, 0x4fca, { 0x8e, 0xe5, 0x35, 0x82, 0xdd, 0x36, 0x7d, 0x13 } };

struct FfxAntiLag2Data
{
    AMD::AntiLag2DX12::Context* context;
    bool enabled;
};

// Writes that payload into a swapchain's private data, or clears its enabled flag. Both paths use it,
// so a shutdown always goes through the same "enabled = false first" order.
bool SetFfxAntiLag2Data(IUnknown* swapchain, AMD::AntiLag2DX12::Context* context, bool enabled, bool log);
