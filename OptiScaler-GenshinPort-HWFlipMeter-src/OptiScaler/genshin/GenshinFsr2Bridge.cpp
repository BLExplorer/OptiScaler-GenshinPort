#include "pch.h"
#include "GenshinFsr2Bridge.h"

#include "Dx11Fsr2Capture.h"
#include "GenshinFsr2Decode.h"
#include "Il2CppFsr2Locator.h"
#include "TransparentJitterHook.h"

#include "Config.h"
#include "Logger.h"
#include "resource.h"
#include "State.h"
#include "Util.h"
#include "NVNGX_Parameter.h"
#include "inputs/NVNGX_DLSS.h"
#include "upscalers/IFeature.h"

#include <d3d11.h>
#include <atomic>
#include <mutex>

namespace
{
    std::atomic_bool g_enabled {false};
    std::atomic_bool g_initialized {false};

    // Bridge Ffx12AccumTest.cpp:46-56: standard van der Corput / Halton.
    // Genshin's FSR2 jitter is an 8-phase Halton(2,3) sequence; we verified
    // byte-for-byte against the game's real jitter in OptiScaler.log (all 8
    // phases match). Synthesizing it locally removes the need to hook (and
    // patch the CODE SEGMENT of) YuanShen.exe, which triggered miHoYo's
    // integrity check (client damaged 2,0,4).
    static float Halton(std::uint32_t index, std::uint32_t base)
    {
        float f = 1.0f, r = 0.0f;
        while (index > 0)
        {
            f /= static_cast<float>(base);
            r += f * static_cast<float>(index % base);
            index /= base;
        }
        return r;
    }

    constexpr std::uint32_t k_halton_phases = 8;

    NVSDK_NGX_Parameter* g_params = nullptr;

    // One independent NGX feature (temporal history) per concurrently active
    // view. The game runs FSR2 once per view per frame (split screen /
    // multi-camera scenes: 2 evals per frame into two different color SRVs).
    // Feeding both views through a single feature interleaves their histories
    // (view A, view B, view A, ...) and smears one view's previous frame over
    // the other -> blue ghosting.
    //
    // Slots must NOT be tied one-to-one to the color SRV pointer: the game
    // allocates a fresh FSR2 color target for almost every UI screen / scene
    // change, and NVSDK ReleaseFeature takes ~500 ms on the render thread
    // (visible hitch when opening the character screen / closing the map).
    // A new key is therefore only given its own slot when another view was
    // already evaluated in the same canvas frame; a sequential view switch
    // repurposes the primary slot and resets its history.
    struct FeatureSlot
    {
        std::uintptr_t key = 0; // 0 = free slot
        NVSDK_NGX_Handle* handle = nullptr;
        std::uint32_t featureRw = 0, featureRh = 0, featureOw = 0, featureOh = 0;
        std::uint32_t lastRw = 0, lastRh = 0;
        std::uint64_t evalCount = 0;
        std::uint64_t lastUseSeq = 0;
        std::uint64_t lastFrameId = 0;
        std::uint64_t lastEvalMs = 0;
    };
    constexpr int kMaxSlots = 4;
    FeatureSlot g_slots[kMaxSlots];
    std::uint64_t g_useSeq = 0;
    std::uint64_t g_totalEvals = 0;
    std::uint64_t g_lastCaptureGeneration = 0;

    // Resolve a view to its underlying ID3D11Resource with a proper AddRef we own.
    template <typename ViewT>
    ID3D11Resource* ResolveResource(ViewT* view)
    {
        if (view == nullptr)
            return nullptr;
        ID3D11Resource* res = nullptr;
        view->GetResource(&res); // AddRef's
        return res;
    }

    bool InitFeature(ID3D11DeviceContext* ctx, const Dx11Fsr2Capture::Capture& cap, FeatureSlot& slot)
    {
        if (ctx == nullptr)
            return false;

        // Get device from context, init NGX input runtime.
        ID3D11Device* device = nullptr;
        ctx->GetDevice(&device);
        if (device == nullptr)
            return false;

        // Compile the motion decode CS once the D3D11 device exists. Bridge
        // decodes R10G10B10A2 squared motion -> R16G16_FLOAT before FSR4; without
        // it the raw packed motion produces half-screen UV motion and no AA.
        if (!GenshinFsr2Decode::Initialize(device))
            LOG_WARN("[GenshinFsr2] motion decode init failed; FSR4 will use raw motion (degraded AA)");

        State& state = State::Instance();
        if (!state.nvngxDx11Inited)
        {
            NVSDK_NGX_FeatureCommonInfo fcInfo {};
            auto exePath = Util::ExePath().remove_filename();
            auto nvResult = NVNGXDx11InputInit(OPTI_GUID, state.NVNGX_Engine, OPTI_VERSION, exePath.c_str(), device,
                                               &fcInfo,
                                               state.NVNGX_Version == 0 ? NVSDK_NGX_Version_API
                                                                        : state.NVNGX_Version);
            if (nvResult != NVSDK_NGX_Result_Success)
            {
                LOG_ERROR("[GenshinFsr2] NVNGXDx11InputInit failed: {:X}", (UINT) nvResult);
                device->Release();
                return false;
            }
        }
        device->Release(); // NVNGXDx11InputInit AddRef'd its own copy

        if (g_params == nullptr)
        {
            if (NVSDK_NGX_D3D11_GetCapabilityParameters(&g_params) != NVSDK_NGX_Result_Success || g_params == nullptr)
            {
                LOG_ERROR("[GenshinFsr2] GetCapabilityParameters failed");
                return false;
            }
        }

        // Choose upscaler: FFX_on12 (FSR4) if configured, else the DX11 default.
        Upscaler upscaler = Config::Instance()->Dx11Upscaler.value_or_default();
        g_params->Set(NVSDK_NGX_Parameter_Width, cap.render_width);
        g_params->Set(NVSDK_NGX_Parameter_Height, cap.render_height);
        g_params->Set(NVSDK_NGX_Parameter_OutWidth, cap.output_width);
        g_params->Set(NVSDK_NGX_Parameter_OutHeight, cap.output_height);

        float ratio = static_cast<float>(cap.output_width) / static_cast<float>(cap.render_width);
        if (ratio > 2.0f)
            g_params->Set(NVSDK_NGX_Parameter_PerfQualityValue, NVSDK_NGX_PerfQuality_Value_UltraPerformance);
        else if (ratio > 1.7f)
            g_params->Set(NVSDK_NGX_Parameter_PerfQualityValue, NVSDK_NGX_PerfQuality_Value_MaxPerf);
        else if (ratio > 1.5f)
            g_params->Set(NVSDK_NGX_Parameter_PerfQualityValue, NVSDK_NGX_PerfQuality_Value_Balanced);
        else if (ratio > 1.3f)
            g_params->Set(NVSDK_NGX_Parameter_PerfQualityValue, NVSDK_NGX_PerfQuality_Value_MaxQuality);
        else
            g_params->Set(NVSDK_NGX_Parameter_PerfQualityValue, NVSDK_NGX_PerfQuality_Value_DLAA);

        // Bridge: Ffx12DepthInverted=1 (Genshin DX11 uses reversed depth, 0=far).
        // CRITICAL: missing this makes disocclusion/depth-clip invert, so FSR4
        // rejects history every frame -> degrades to single-frame upscale with
        // heavy shimmer. MVLowRes is set by Bridge unconditionally as well.
        // AutoExposure / MVJittered are NOT set by Bridge's NGX path.
        UINT initFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                         NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, initFlags);

        auto result = NVSDK_NGX_D3D11_CreateFeature(ctx, NVSDK_NGX_Feature_SuperSampling, g_params, &slot.handle);
        if (result != NVSDK_NGX_Result_Success || slot.handle == nullptr)
        {
            LOG_ERROR("[GenshinFsr2] CreateFeature failed: {:X} upscaler={} view={:x}", (UINT) result, (int) upscaler, slot.key);
            slot.handle = nullptr;
            return false;
        }

        // Remember the dimensions this NGX feature was created for. A resize must
        // rebuild it (Bridge NgxBackend.cpp:6216-6247 does Release + CreateFeature).
        slot.featureRw = cap.render_width;
        slot.featureRh = cap.render_height;
        slot.featureOw = cap.output_width;
        slot.featureOh = cap.output_height;

        LOG_INFO("[GenshinFsr2] CreateFeature OK handle={} view={:x} render={}x{} output={}x{} upscaler={}",
                 slot.handle->Id, slot.key, cap.render_width, cap.render_height, cap.output_width, cap.output_height,
                 (int) upscaler);
        return true;
    }

    // Bridge parity: on render/output resize the NGX feature must be destroyed and
    // recreated with the new dimensions; merely rewriting Width/Height on the
    // capability params leaves the feature's internal history/resources at the old
    // size. That mismatch is a strong candidate for the 0xc0000409 crash right after
    // Genshin switched 2304x1296 -> 3456x1944.
    bool EnsureFeatureSize(ID3D11DeviceContext* ctx, const Dx11Fsr2Capture::Capture& cap, FeatureSlot& slot)
    {
        if (slot.handle == nullptr)
            return InitFeature(ctx, cap, slot);

        const bool outputChanged =
            (slot.featureOw != cap.output_width || slot.featureOh != cap.output_height);
        const bool renderChanged =
            (slot.featureRw != cap.render_width || slot.featureRh != cap.render_height);

        if (!outputChanged && !renderChanged)
            return true;

        // Genshin forces render scale to 1.0 while the character screen is open,
        // then restores the configured scale on exit. Rebuilding the NGX feature
        // for that transient render-size flip costs ~500ms in ReleaseFeature and
        // shows up as a visible hitch. The FFX context is created with
        // maxRenderSize = display size, and Evaluate() reads the real render size
        // every frame from DLSS.Render.Subrect.Dimensions — so a render-only
        // change needs no rebuild at all (with DynamicResolution enabled).
        // EvaluateFrame already emits Reset=1 on the first frame whose render
        // size differs from slot.lastRw/slot.lastRh, so stale history is discarded
        // without the expensive teardown.
        if (!outputChanged && Config::Instance()->GenshinKeepFeatureOnResize.value_or_default())
        {
            LOG_INFO("[GenshinFsr2] render resized {}x{}->{}x{}, keeping feature (dynamic resolution) view={:x}",
                     slot.featureRw, slot.featureRh, cap.render_width, cap.render_height, slot.key);
            slot.featureRw = cap.render_width;
            slot.featureRh = cap.render_height;
            return true;
        }

        // Output/display size really changed — the feature's output resources
        // must match, so a full Release + Create is required.
        LOG_WARN("[GenshinFsr2] output resized {}x{}->{}x{} (or keep disabled), releasing + recreating feature view={:x}",
                 slot.featureOw, slot.featureOh, cap.output_width, cap.output_height, slot.key);

        auto rel = NVSDK_NGX_D3D11_ReleaseFeature(slot.handle);
        LOG_INFO("[GenshinFsr2] ReleaseFeature result: {:X}", (UINT) rel);
        slot.handle = nullptr;
        slot.evalCount = 0;

        return InitFeature(ctx, cap, slot);
    }

    FeatureSlot* AcquireSlot(std::uintptr_t key, std::uint64_t frameId)
    {
        if (key == 0)
            return nullptr;
        const std::uint64_t now = static_cast<std::uint64_t>(GetTickCount64());

        for (auto& s : g_slots)
        {
            if (s.key == key)
            {
                // Same view returning after a pause (scene / UI switch): its
                // history is stale, force Reset=1 on the next Evaluate.
                if (s.evalCount > 0 && now - s.lastEvalMs > 250)
                    s.evalCount = 0;
                s.lastFrameId = frameId;
                s.lastEvalMs = now;
                return &s;
            }
        }

        bool concurrent = false;
        for (auto& s : g_slots)
        {
            if (s.key != 0 && s.lastFrameId == frameId)
            {
                concurrent = true;
                break;
            }
        }

        FeatureSlot* target = nullptr;
        if (!concurrent)
        {
            // Sequential view switch (UI screen, map, cutscene...): take over
            // the most recently used slot and reuse its NGX handle.
            for (auto& s : g_slots)
                if (s.key != 0 && (target == nullptr || s.lastUseSeq > target->lastUseSeq))
                    target = &s;
        }
        else
        {
            // Another view is already being evaluated in this same game frame:
            // allocate a free slot, else repurpose a slot not used this frame.
            for (auto& s : g_slots)
                if (s.key == 0)
                {
                    target = &s;
                    break;
                }
            if (target == nullptr)
            {
                for (auto& s : g_slots)
                    if (s.lastFrameId != frameId &&
                        (target == nullptr || s.lastUseSeq < target->lastUseSeq))
                        target = &s;
            }
        }

        if (target == nullptr)
        {
            // Every slot is already busy in this same frame: only reachable
            // with more than kMaxSlots simultaneous views. Evict LRU.
            target = &g_slots[0];
            for (auto& s : g_slots)
                if (s.lastUseSeq < target->lastUseSeq)
                    target = &s;
            if (target->handle != nullptr)
            {
                NVSDK_NGX_D3D11_ReleaseFeature(target->handle);
                LOG_INFO("[GenshinFsr2] evicting view={:x} for new view={:x}", target->key, key);
            }
            else if (target->key != 0)
            {
                LOG_INFO("[GenshinFsr2] replacing failed view={:x} with view={:x}", target->key, key);
            }
            target->handle = nullptr;
            target->featureRw = target->featureRh = target->featureOw = target->featureOh = 0;
        }

        // If the repurposed slot already owns a feature, keep the handle (no
        // Release/Create). evalCount=0 makes the next Evaluate pass Reset=1, so
        // no history leaks from the previous view.
        target->key = key;
        target->evalCount = 0;
        target->lastRw = target->lastRh = 0;
        target->lastFrameId = frameId;
        target->lastEvalMs = now;
        return target;
    }

    void EvaluateFrame(ID3D11DeviceContext* ctx, const Dx11Fsr2Capture::Capture& cap, FeatureSlot& slot)
    {
        if (ctx == nullptr || slot.handle == nullptr || g_params == nullptr)
            return;

        g_params->Set(NVSDK_NGX_Parameter_Width, cap.render_width);
        g_params->Set(NVSDK_NGX_Parameter_Height, cap.render_height);
        g_params->Set(NVSDK_NGX_Parameter_OutWidth, cap.output_width);
        g_params->Set(NVSDK_NGX_Parameter_OutHeight, cap.output_height);
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, cap.render_width);
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, cap.render_height);

        // Synthesize Genshin's jitter locally instead of reading it from the
        // IL2CPP Render hook. The game uses an 8-phase Halton(2,3) sequence:
        //   jitPx = -(halton(n,2)) + 0.5, jitPy = -(halton(n,3)) + 0.5
        // Verified byte-for-byte against the real per-frame jitter in the log
        // (all 8 phases match). This removes the IL2CPP code-segment patch that
        // miHoYo's integrity check flagged as "client damaged (2,0,4)".
        // Phase is driven by our own evaluate counter; on feature recreation
        // g_evalCount resets to 0, matching the game's own jitter restart.
        std::uint32_t phase = (slot.evalCount % k_halton_phases) + 1;
        float jitterX = -Halton(phase, 2) + 0.5f;
        float jitterY = -Halton(phase, 3) + 0.5f;
        const char* jitterSource = "synth";

        // Prefer the game's REAL jitter from cb0[112]/[113]. Bridge reads these
        // normalized (0,1) values and maps to pixels with mode 3:
        //   px = -(norm * render_w) + 0.5,  py = -(norm * render_h) + 0.5
        // This carries the exact per-frame phase the game used to render color
        // and motion — the synthesized Halton can drift out of sync.
        if (Config::Instance()->GenshinUseCbJitter.value_or_default() && cap.cb_jitter_valid)
        {
            jitterX = -(cap.cb_jitter_x * static_cast<float>(cap.render_width)) + 0.5f;
            jitterY = -(cap.cb_jitter_y * static_cast<float>(cap.render_height)) + 0.5f;
            jitterSource = "cb0";
        }

        // DIAGNOSTIC jitter probe. The synthesized sequence matches Bridge's
        // default mode numerically, but our own g_evalCount phase can drift out
        // of sync with the game's real per-frame jitter. Full-screen shake under
        // ForceReset (no history to hide it) means jitter mismatch, so expose a
        // runtime-switchable override to isolate sign/amplitude/phase.
        int probe = Config::Instance()->GenshinJitterProbe.value_or_default();
        switch (probe)
        {
        case 1: jitterX = 0.0f; jitterY = 0.0f; break;                    // no jitter
        case 2: jitterX = -jitterX; break;                                 // X inverted
        case 3: jitterY = -jitterY; break;                                 // Y inverted
        case 4: jitterX = -jitterX; jitterY = -jitterY; break;             // both inverted
        case 5: jitterX *= 0.5f; jitterY *= 0.5f; break;                   // half amplitude
        case 6: jitterX *= 2.0f; jitterY *= 2.0f; break;                   // double amplitude
        default: break;                                                     // 0 = synthesized
        }
        // Log the exact value we hand to FSR for the first few frames so the
        // amplitude (±0.5), per-frame variation and 8-phase period are visible.
        // Once-only at startup — no periodic logging (that caused the 2s stutter).
        if (g_totalEvals < 16)
            LOG_INFO("[GenshinJitter] frame={} phase={} src={} probe={} cbNorm=({:.6f},{:.6f}) cbValid={} jit=({:.6f},{:.6f})",
                     slot.evalCount, phase, jitterSource, probe,
                     cap.cb_jitter_x, cap.cb_jitter_y, cap.cb_jitter_valid ? 1 : 0,
                     jitterX, jitterY);

        g_params->Set(NVSDK_NGX_Parameter_Jitter_Offset_X, jitterX);
        g_params->Set(NVSDK_NGX_Parameter_Jitter_Offset_Y, jitterY);

        // Bridge default Fsr2MotionVectorScaleMode=1 => positive_scale=true,
        // motion_scale=1 => scale = +render_w / +render_h.
        // Bridge comment (Dx11FsrBridge.cpp:4408-4414): game reprojection is
        // UV - mv_g; Bridge's decoded mv_sample = -mv_g, so +renderSize is
        // required. The old -renderSize default reversed history reprojection
        // and degraded AA to single-frame upscale (jaggies/shimmer).
        g_params->Set(NVSDK_NGX_Parameter_MV_Scale_X, static_cast<float>(cap.render_width));
        g_params->Set(NVSDK_NGX_Parameter_MV_Scale_Y, static_cast<float>(cap.render_height));
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Exposure_Scale, 1.0f);
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, 1.0f);
        // DIAGNOSTIC GenshinForceReset: force Reset=1 every frame so NGX throws
        // away temporal history and each frame is an independent single-frame
        // upscale. If head-accessory dark outlines stop shimmering with this on,
        // the root cause is history reprojection (MV decode / FOV / depth / jitter
        // phase mismatch); if they still shimmer, the problem is the jittered
        // low-res rasterization itself and only a higher render scale helps.
        // This is a probe only — never leave it enabled in production.
        bool forceReset = Config::Instance()->GenshinForceReset.value_or_default();
        g_params->Set(NVSDK_NGX_Parameter_Reset,
                      (forceReset || slot.evalCount == 0 ||
                       (slot.lastRw != cap.render_width || slot.lastRh != cap.render_height)) ? 1 : 0);

        // Resolve resources with AddRef we own; NGX Evaluate consumes them.
        ID3D11Resource* color = ResolveResource(cap.color_srv);
        ID3D11Resource* depth = ResolveResource(cap.depth_srv);
        ID3D11Resource* output = ResolveResource(cap.output_rtv);

        // Genshin's FSR2 pass exposes its real R8 transparency/composition mask in
        // SRV slot 4. Forward it through OptiScaler's DX11on12 mask cache so FSR4
        // can protect hair / thin dark outlines during temporal accumulation.
        // The 20:28 crash was caused by Bias_Dx12::Dispatch, NOT by the mask:
        // with DlssReactiveMaskBias=0 that dispatch is skipped and the mask is
        // handed straight to FFX4 as transparencyAndComposition.
        ID3D11Resource* mask = cap.transparency_srv != nullptr
                                   ? ResolveResource(cap.transparency_srv)
                                   : nullptr;

        // CRITICAL: Genshin's motion is R10G10B10A2 *squared encoding*, not UV
        // motion. Bridge decodes it with a CS into R16G16_FLOAT before handing it
        // to NGX. Feeding the raw packed texture makes FSR4 read ~0.498 (静止值)
        // as a UV displacement and multiply by MV_Scale=render_w -> half-screen
        // motion -> history rejected every frame -> single-frame upscale with
        // heavy edge aliasing. Decode first; skip this frame if it fails rather
        // than falling back to color-as-motion (which is equally wrong).
        ID3D11Resource* motion = nullptr;
        GenshinFsr2Decode::DecodedMotion decoded {};
        if (GenshinFsr2Decode::IsReady() &&
            GenshinFsr2Decode::Decode(ctx, cap.motion_srv, cap.render_width, cap.render_height, decoded) &&
            decoded.motion_srv != nullptr)
        {
            motion = ResolveResource(decoded.motion_srv);
        }

        if (color == nullptr || depth == nullptr || output == nullptr || motion == nullptr)
        {
            LOG_WARN("[GenshinFsr2] resolve/decode failed color={} depth={} motion={} out={}",
                     (bool) color, (bool) depth, (bool) motion, (bool) output);
            if (color) color->Release();
            if (depth) depth->Release();
            if (motion) motion->Release();
            if (output) output->Release();
            if (mask) mask->Release();
            return;
        }

        g_params->Set(NVSDK_NGX_Parameter_Color, color);
        g_params->Set(NVSDK_NGX_Parameter_Depth, depth);
        g_params->Set(NVSDK_NGX_Parameter_MotionVectors, motion);
        g_params->Set(NVSDK_NGX_Parameter_Output, output);
        g_params->Set(NVSDK_NGX_Parameter_DLSS_Input_Bias_Current_Color_Mask, mask);

        // Bridge NGX path: ExposureTexture is NOT set (F-21) and reactive mask is
        // OFF by default (NgxUseReactiveMask=0). Passing color as either makes
        // FSR4 treat the whole frame as "reactive/high-exposure" and discard
        // history -> no temporal AA -> edge shimmer. Use a neutral 1x1 exposure
        // only (OptiScaler's DX11wDX12 resource prep requires an exposure view
        // when AutoExposure is off) and do NOT set a reactive/transparency mask.
        ID3D11ShaderResourceView* neutralExp = GenshinFsr2Decode::NeutralExposureSrv();
        if (neutralExp != nullptr)
        {
            ID3D11Resource* expRes = ResolveResource(neutralExp);
            if (expRes != nullptr)
            {
                g_params->Set(NVSDK_NGX_Parameter_ExposureTexture, expRes);
                expRes->Release(); // NGX copies the reference internally
            }
        }
        // Bridge production values: Ffx12CameraNear=0.5, CameraFar=6000,
        // FovScale=1.0 => 0.7853981634 rad (45 deg, NOT 40). Reprojection
        // depends on a correct FOV; a wrong one makes history mismatch at screen
        // edges -> shimmer there.
        g_params->Set("FSR.cameraNear", 0.5f);
        g_params->Set("FSR.cameraFar", 6000.0f);
        g_params->Set("FSR.cameraFovAngleVertical", 0.7853981634f); // 45 deg
        g_params->Set("FSR.viewSpaceToMetersFactor", 1.0f);
        g_params->Set("FSR.frameTimeDelta", 16.67f);
        // RCAS/内置锐化：低渲染精度(0.6x)下输入高频不足，必须靠锐化补回边缘。
        // OverrideSharpness=false(默认)时，_sharpness 直接读 NGX Sharpness 参数；
        // 之前写死 0.0f 导致日志 Sharpness:0、enableSharpening=false → 边缘糊。
        // 0.4 是 OptiScaler 默认值；如需调整可在 ini 设 OverrideSharpness=true + Sharpness=X。
        g_params->Set(NVSDK_NGX_Parameter_Sharpness, 0.4f);

        State::Instance().setInputApiName = ApiUpscalerInput::FSR2X_DX11;

        auto result = NVSDK_NGX_D3D11_EvaluateFeature(ctx, slot.handle, g_params, nullptr);
        if (result != NVSDK_NGX_Result_Success)
            LOG_WARN("[GenshinFsr2] Evaluate failed: {:X} frame={} view={:x}", (UINT) result, slot.evalCount, slot.key);
        else if (g_totalEvals < 6)
            LOG_INFO("[GenshinFsr2] Evaluate OK frame={} render={}x{} out={}x{} phase={} jitPx={},{} mask={} gen={}",
                     slot.evalCount, cap.render_width, cap.render_height, cap.output_width, cap.output_height,
                     phase, jitterX, jitterY, mask != nullptr, cap.generation);

        // Release our references after Evaluate consumed them.
        color->Release();
        depth->Release();
        if (motion) motion->Release();
        output->Release();
        if (mask) mask->Release();

        slot.lastRw = cap.render_width;
        slot.lastRh = cap.render_height;
        slot.lastUseSeq = ++g_useSeq;
        slot.lastEvalMs = static_cast<std::uint64_t>(GetTickCount64());
        ++slot.evalCount;
        ++g_totalEvals;
    }
} // namespace

namespace GenshinFsr2Bridge
{
    void Initialize()
    {
        if (g_initialized.exchange(true))
            return;

        if (!Config::Instance()->GenshinFsr2Bridge.value_or_default())
        {
            LOG_INFO("[GenshinFsr2] disabled by config (GenshinFsr2Bridge=false)");
            return;
        }

        // Jitter is synthesized locally from the verified 8-phase Halton sequence,
        // so the normal path touches only D3D11 vtable slots (no game code bytes).
        //
        // OPTIONAL: TransparentJitter forcibly makes Unity's transparent queue
        // (hair/wings) use jittered projection — the only real fix for their edge
        // shimmer. It DOES patch one 16-byte setter prologue in YuanShen.exe .text,
        // so it is gated behind GenshinTransparentJitter (default off) and expects
        // a signed dbghelp.dll. Pure PE fingerprint locates the anchor; no observe
        // hook and no other game code is touched.
        if (Config::Instance()->GenshinTransparentJitter.value_or_default())
        {
            std::uint64_t exeBase = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
            Il2CppFsr2Locator::Rvas rvas {};
            if (Il2CppFsr2Locator::DetectMethodRvas(exeBase, rvas) && rvas.camera != 0)
            {
                GenshinTransparentJitter::Config tjCfg {};
                tjCfg.force = true;
                tjCfg.cameraRva = rvas.camera;

                // SizeOfImage from PE header at exeBase+0x3C -> e_lfanew -> OptionalHeader.SizeOfImage
                if (exeBase != 0)
                {
                    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exeBase);
                    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exeBase + dos->e_lfanew);
                    tjCfg.imageSize = nt->OptionalHeader.SizeOfImage;
                }

                const char* reason = nullptr;
                if (!GenshinTransparentJitter::Install(exeBase, tjCfg, &reason))
                    LOG_WARN("[GenshinFsr2] TransparentJitter install failed: {}", reason ? reason : "unknown");
            }
            else
            {
                LOG_WARN("[GenshinFsr2] TransparentJitter: camera RVA fingerprint failed (game version changed?)");
            }
        }

        g_enabled.store(true, std::memory_order_release);
        LOG_INFO("[GenshinFsr2] bridge initialized (draw capture, TransparentJitter={} ForceReset={} JitterProbe={} UseCbJitter={})",
                 GenshinTransparentJitter::IsActive(),
                 Config::Instance()->GenshinForceReset.value_or_default(),
                 Config::Instance()->GenshinJitterProbe.value_or_default(),
                 Config::Instance()->GenshinUseCbJitter.value_or_default());
    }

    bool OnFsr2PassIdentified(ID3D11DeviceContext* ctx, const Dx11Fsr2Capture::Capture& cap)
    {
        if (!g_enabled.load(std::memory_order_relaxed) || ctx == nullptr)
            return false;
        if (cap.generation == 0 || cap.generation == g_lastCaptureGeneration)
            return false;
        g_lastCaptureGeneration = cap.generation;

        // One NGX feature per view. In multi-view scenes the game evaluates FSR2
        // twice per frame (two color SRVs / two outputs); a shared feature would
        // interleave both views' temporal histories. Normal single-view frames
        // keep hitting the same slot for the whole stage.
        const std::uintptr_t viewKey = reinterpret_cast<std::uintptr_t>(cap.color_srv);
        FeatureSlot* slot = AcquireSlot(viewKey, static_cast<std::uint64_t>(State::Instance().frameCount));
        if (slot == nullptr)
            return false;
        if (!EnsureFeatureSize(ctx, cap, *slot))
            return false;
        EvaluateFrame(ctx, cap, *slot);

        // Only skip the original draw once Evaluate succeeded at least once;
        // on the very first frame the output texture may not be valid yet.
        return slot->evalCount > 0;
    }

    void Shutdown()
    {
        if (!g_initialized.load(std::memory_order_relaxed))
            return;
        for (auto& s : g_slots)
        {
            if (s.handle != nullptr)
            {
                NVSDK_NGX_D3D11_ReleaseFeature(s.handle);
                s.handle = nullptr;
            }
            s.key = 0;
        }
        GenshinTransparentJitter::Shutdown();
        Dx11Fsr2Capture::Uninstall();
        GenshinFsr2Decode::Shutdown();
        g_enabled.store(false, std::memory_order_release);
        g_initialized.store(false, std::memory_order_release);
    }

    bool IsEnabled()
    {
        return g_enabled.load(std::memory_order_relaxed);
    }
} // namespace GenshinFsr2Bridge
