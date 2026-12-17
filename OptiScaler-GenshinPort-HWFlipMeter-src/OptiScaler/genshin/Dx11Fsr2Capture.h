#pragma once

// ---------------------------------------------------------------------------
// Dx11Fsr2Capture
//
// Ported from genshin_fsr_bridge (Dx11FsrBridge.cpp, on-demand identify).
//
// Hooks ID3D11DeviceContext::Draw / DrawIndexed via vtable and inspects the
// bound resources to find the game's internal FSR2 upscale pass. No shader
// hash filter: uses the fixed slot layout + dimension relationships that the
// FFX_FSR2 pass uses in Genshin (DX11):
//
//   SRV0 = color (render res)   SRV1 = weights (16x16)
//   SRV2 = depth                SRV3 = motion vectors
//   SRV4 = flags                SRV5 = history metadata
//   SRV6 = history color        RTV0 = output metadata
//   RTV1 = output color         CB0  = FSR2 constants (>= 464 bytes)
//
// On a match it captures the resource pointers + dimensions, which the glue
// module feeds to OptiScaler's own NGX CreateFeature/EvaluateFeature pipeline.
// ---------------------------------------------------------------------------

#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11RenderTargetView;
struct ID3D11Buffer;

namespace Dx11Fsr2Capture
{
    struct Capture
    {
        std::uint32_t render_width = 0;
        std::uint32_t render_height = 0;
        std::uint32_t output_width = 0;
        std::uint32_t output_height = 0;

        // Raw resource pointers (ID3D11Resource*) resolved from the views.
        void* color_resource = nullptr;
        void* depth_resource = nullptr;
        void* motion_resource = nullptr;
        void* output_resource = nullptr;
        void* history_color_resource = nullptr;
        void* transparency_resource = nullptr;

        // The views themselves (needed for GetResource / binding).
        ID3D11ShaderResourceView* color_srv = nullptr;
        ID3D11ShaderResourceView* depth_srv = nullptr;
        ID3D11ShaderResourceView* motion_srv = nullptr;
        // SRV slot 4: game's R8 transparency/composition mask (render res).
        // Fed to FSR4 so alpha edges (hair, wings) get temporal protection.
        ID3D11ShaderResourceView* transparency_srv = nullptr;
        ID3D11RenderTargetView* output_rtv = nullptr;

        // Per-frame jitter read from the game's FSR2 constant buffer.
        // float[112]/float[113] (byte offset 448) hold normalized jitter in
        // NDC space; FSR wants -(norm * render_size) + 0.5 pixels.
        float cb_jitter_x = 0.0f;
        float cb_jitter_y = 0.0f;
        bool cb_jitter_valid = false;

        std::uint64_t generation = 0;
        std::uint32_t matched_frames = 0;
    };

    // Install vtable hooks on the given immediate context. Call once per device.
    bool Install(ID3D11Device* device, ID3D11DeviceContext* context);
    void Uninstall();
    bool IsInstalled();

    // The hooked immediate context (do not Release).
    ID3D11DeviceContext* GetContext();

    // True when a capture was made in the most recent frame.
    bool HasCapture();

    // Thread-safe snapshot of the latest capture (generation==0 => none).
    Capture LastCapture();

    // Number of Draw/DrawIndexed calls seen (diagnostics).
    std::uint64_t DrawCallCount();

    // Number of successful identifications (diagnostics).
    std::uint64_t IdentifyCount();
} // namespace Dx11Fsr2Capture
