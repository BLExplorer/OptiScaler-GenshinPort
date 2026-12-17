#pragma once

// ---------------------------------------------------------------------------
// GenshinFsr2Decode
//
// Ported from genshin_fsr_bridge (Ffx12ShaderSource.h / NgxBackend.cpp).
//
// Genshin's FSR2 pass stores motion vectors in an R10G10B10A2 texture using a
// "signed-in-unorm squared" encoding. Feeding that raw texture to FSR4 is
// catastrophic: a静止 pixel reads ~0.498 as a UV displacement, which times
// MV_Scale (render_w) becomes half a screen of motion. FSR4 then rejects the
// history every frame -> single-frame upscale -> heavy edge aliasing/shimmer.
//
// Bridge decodes it with a tiny D3D11 compute shader into R16G16_FLOAT UV
// motion. This module does the same, plus provides a neutral 1x1 exposure
// (Bridge never passes a real exposure texture; pre_exposure is always 1.0).
// ---------------------------------------------------------------------------

#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

namespace GenshinFsr2Decode
{
    struct DecodedMotion
    {
        // R16G16_FLOAT, render-resolution, decoded UV motion vectors.
        // Borrowed: owned by this module, valid until the next Decode() call.
        ID3D11ShaderResourceView* motion_srv = nullptr;
    };

    // Compile the CS / create persistent resources. Idempotent.
    bool Initialize(ID3D11Device* device);

    // Decode the game's packed motion for the current FSR2 pass.
    // `gameMotionSrv` is SRV3 identified by Dx11Fsr2Capture.
    bool Decode(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* gameMotionSrv,
                std::uint32_t width, std::uint32_t height, DecodedMotion& out);

    // Stable 1x1 R32_FLOAT = 1.0 exposure SRV (pass this instead of color).
    ID3D11ShaderResourceView* NeutralExposureSrv();

    // True when Initialize() succeeded.
    bool IsReady();

    void Shutdown();
} // namespace GenshinFsr2Decode
