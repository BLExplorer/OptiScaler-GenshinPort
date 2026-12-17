#pragma once

// ---------------------------------------------------------------------------
// GenshinFsr2Bridge
//
// Glue between the ported Bridge hook layers (IL2CPP observe + D3D11 draw
// capture) and OptiScaler's own FSR4 output pipeline.
//
// On each frame, if the draw layer identified the game's FSR2-upscale pass,
// we synthesize an NVSDK_NGX_Parameter exactly like FSR2_Dx11.cpp does and
// call OptiScaler's CreateFeature/EvaluateFeature. The configured
// Dx11Upscaler (FSR22 / FFX_on12 = FSR4) then renders into the game's own
// FSR2 output RTV, so no Present / backbuffer hook is needed.
// ---------------------------------------------------------------------------

namespace Dx11Fsr2Capture
{
    struct Capture;
}

struct ID3D11DeviceContext;

namespace GenshinFsr2Bridge
{
    // One-time init: locate IL2CPP RVAs, install observe hook, install draw hooks.
    // Called from dllmain after D3D11 device is available.
    void Initialize();

    // Called synchronously from the D3D11 Draw hook right after the game's FSR2
    // accumulate pass is identified. Context + resources are live at this point.
    // Returns true when OptiScaler handled the pass (draw should be skipped).
    bool OnFsr2PassIdentified(ID3D11DeviceContext* ctx, const struct Dx11Fsr2Capture::Capture& cap);

    void Shutdown();

    bool IsEnabled();
} // namespace GenshinFsr2Bridge
