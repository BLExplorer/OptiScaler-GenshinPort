#include "pch.h"
#include "Dx11Fsr2Capture.h"
#include "GenshinFsr2Bridge.h"

#include "Logger.h"

#include <d3d11.h>
#include <detours/detours.h>
#include <atomic>
#include <cstring>
#include <mutex>

namespace
{
    // ID3D11DeviceContext vtable indices (D3D11.0):
    // 0-2 IUnknown, 3-7 DeviceChild, 8 PSSetShaderResources, 12 DrawIndexed, 13 Draw
    constexpr std::size_t kVTableIndex_Draw = 13;
    constexpr std::size_t kVTableIndex_DrawIndexed = 12;

    typedef void(WINAPI* PFN_Draw)(ID3D11DeviceContext*, UINT, UINT);
    typedef void(WINAPI* PFN_DrawIndexed)(ID3D11DeviceContext*, UINT, UINT, INT, UINT);

    static PFN_Draw o_Draw = nullptr;
    static PFN_DrawIndexed o_DrawIndexed = nullptr;
    static ID3D11DeviceContext* g_context = nullptr; // borrowed, never Released

    static std::atomic_bool g_installed {false};
    static thread_local bool t_in_evaluate = false; // prevent re-entrancy from our own dispatch
    static std::atomic_uint64_t g_draw_calls {0};
    static std::atomic_uint64_t g_identify_count {0};
    static std::atomic_uint64_t g_generation {0};

    static std::mutex g_capture_mutex;
    static Dx11Fsr2Capture::Capture g_capture {};

    // ---- Real jitter readback from the game's FSR2 constant buffer ----------
    // Bridge reads cb0[112]/[113] (byte offset 448 = 28*4 floats) each frame:
    // normalized jitter in (0,1), converted to pixels via -(norm*render)+0.5.
    // The game's cb0 is DEFAULT usage, so we keep one cached STAGING buffer and
    // CopyResource -> Map(READ) only on an identified FSR2 pass (once/frame).
    static ID3D11Buffer* g_jitterStaging = nullptr;
    static UINT g_jitterStagingBytes = 0;
    static std::atomic_uint64_t g_jitterReadOk {0};
    static std::atomic_uint64_t g_jitterReadFail {0};

    static bool ReadCbJitter(ID3D11DeviceContext* ctx, ID3D11Buffer* cb0,
                             float& outX, float& outY)
    {
        if (ctx == nullptr || cb0 == nullptr)
            return false;
        D3D11_BUFFER_DESC bd {};
        cb0->GetDesc(&bd);
        if (bd.ByteWidth < 464 || bd.ByteWidth > 64 * 1024)
            return false;

        ID3D11Device* dev = nullptr;
        ctx->GetDevice(&dev);
        if (dev == nullptr)
            return false;

        bool ok = false;
        if (g_jitterStaging == nullptr || g_jitterStagingBytes < bd.ByteWidth)
        {
            if (g_jitterStaging != nullptr)
            {
                g_jitterStaging->Release();
                g_jitterStaging = nullptr;
            }
            D3D11_BUFFER_DESC sd {};
            sd.ByteWidth = bd.ByteWidth;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            sd.BindFlags = 0;
            if (SUCCEEDED(dev->CreateBuffer(&sd, nullptr, &g_jitterStaging)) && g_jitterStaging != nullptr)
                g_jitterStagingBytes = bd.ByteWidth;
        }
        dev->Release();

        if (g_jitterStaging == nullptr)
            return false;

        ctx->CopyResource(g_jitterStaging, cb0);
        D3D11_MAPPED_SUBRESOURCE mapped {};
        if (SUCCEEDED(ctx->Map(g_jitterStaging, 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData != nullptr)
        {
            const float* f = static_cast<const float*>(mapped.pData);
            const float a = f[112];
            const float b = f[113];
            // Bridge validity: normalized jitter must be finite, in (0,1).
            // 0 / >=1 means unwritten or stale data for this pass variant.
            if (std::isfinite(a) && std::isfinite(b) &&
                a > 0.0f && a < 1.0f && b > 0.0f && b < 1.0f)
            {
                outX = a;
                outY = b;
                ok = true;
            }
            ctx->Unmap(g_jitterStaging, 0);
        }

        if (ok)
            g_jitterReadOk.fetch_add(1, std::memory_order_relaxed);
        else
            g_jitterReadFail.fetch_add(1, std::memory_order_relaxed);
        return ok;
    }

    struct ResInfo
    {
        std::uint64_t key = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };

    static ResInfo ReadViewInfo(ID3D11View* view)
    {
        ResInfo info {};
        if (view == nullptr)
            return info;
        info.key = reinterpret_cast<std::uint64_t>(view);

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        if (resource == nullptr)
            return info;

        ID3D11Texture2D* tex2d = nullptr;
        if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex2d))) &&
            tex2d != nullptr)
        {
            D3D11_TEXTURE2D_DESC desc {};
            tex2d->GetDesc(&desc);
            info.width = desc.Width;
            info.height = desc.Height;
            info.format = desc.Format;
            tex2d->Release();
        }
        resource->Release();
        return info;
    }

    // Fixed-slot FSR2 pass identification (ported from Bridge's
    // fixed_slot_identify). Inputs are copies of bound views; we release after.
    static bool Identify(ID3D11DeviceContext* ctx, UINT element_count)
    {
        // Do not inspect draws issued by our own FSR4 dispatch (re-entrancy).
        if (t_in_evaluate)
            return false;

        // FSR2 accumulate pass is a 3-vertex fullscreen triangle.
        if (element_count != 3)
            return false;

        ID3D11RenderTargetView* rtvs[2] = {nullptr, nullptr};
        ctx->OMGetRenderTargets(2, rtvs, nullptr);
        if (rtvs[0] == nullptr || rtvs[1] == nullptr)
        {
            if (rtvs[0]) rtvs[0]->Release();
            if (rtvs[1]) rtvs[1]->Release();
            return false;
        }

        ID3D11ShaderResourceView* srvs[7] = {nullptr};
        ID3D11Buffer* cb0 = nullptr;
        ctx->PSGetShaderResources(0, 7, srvs);
        ctx->PSGetConstantBuffers(0, 1, &cb0);

        D3D11_BUFFER_DESC cbDesc {};
        if (cb0 != nullptr)
            cb0->GetDesc(&cbDesc);

        D3D11_VIEWPORT vp {};
        UINT vpCount = 1;
        ctx->RSGetViewports(&vpCount, &vp);

        ResInfo in[7];
        for (int i = 0; i < 7; ++i)
            in[i] = ReadViewInfo(reinterpret_cast<ID3D11View*>(srvs[i]));
        ResInfo outMeta = ReadViewInfo(reinterpret_cast<ID3D11View*>(rtvs[0]));
        ResInfo outColor = ReadViewInfo(reinterpret_cast<ID3D11View*>(rtvs[1]));

        // Release all bound views we acquired.
        for (int i = 0; i < 7; ++i)
            if (srvs[i]) srvs[i]->Release();
        if (cb0) cb0->Release();
        if (rtvs[0]) rtvs[0]->Release();
        if (rtvs[1]) rtvs[1]->Release();

        const bool resourcesPresent =
            in[0].key != 0 && in[1].key != 0 && in[2].key != 0 && in[3].key != 0 &&
            in[4].key != 0 && in[5].key != 0 && in[6].key != 0 &&
            outMeta.key != 0 && outColor.key != 0;
        if (!resourcesPresent)
            return false;

        // color/depth/motion/flags all at render resolution
        const bool inputDimsMatch =
            in[2].width == in[0].width && in[2].height == in[0].height &&
            in[3].width == in[0].width && in[3].height == in[0].height &&
            in[4].width == in[0].width && in[4].height == in[0].height;
        if (!inputDimsMatch)
            return false;

        // weights is 16x16 (FSR2 lookup table)
        if (in[1].width != 16 || in[1].height != 16)
            return false;

        // history metadata/color and output metadata at output resolution
        const bool outputDimsMatch =
            outMeta.width == outColor.width && outMeta.height == outColor.height &&
            in[5].width == outColor.width && in[5].height == outColor.height &&
            in[6].width == outColor.width && in[6].height == outColor.height &&
            vpCount != 0 && static_cast<std::uint32_t>(vp.Width) == outColor.width &&
            static_cast<std::uint32_t>(vp.Height) == outColor.height;
        if (!outputDimsMatch)
            return false;

        if (in[0].width > outColor.width || in[0].height > outColor.height)
            return false;
        if (cbDesc.ByteWidth < 464)
            return false;

        // Build the capture. Resolve resources from views again (we released them).
        ID3D11RenderTargetView* curRtvs[2] = {nullptr, nullptr};
        ctx->OMGetRenderTargets(2, curRtvs, nullptr);
        ID3D11ShaderResourceView* curSrvs[7] = {nullptr};
        ctx->PSGetShaderResources(0, 7, curSrvs);
        ID3D11Buffer* curCb0 = nullptr;
        ctx->PSGetConstantBuffers(0, 1, &curCb0);

        Dx11Fsr2Capture::Capture cap {};
        cap.render_width = in[0].width;
        cap.render_height = in[0].height;
        cap.output_width = outColor.width;
        cap.output_height = outColor.height;

        cap.color_srv = curSrvs[0];
        cap.depth_srv = curSrvs[2];
        cap.motion_srv = curSrvs[3];
        cap.output_rtv = curRtvs[1];

        // SRV slot 4 is the game's R8 transparency/composition mask (render res).
        // Bridge identifies it via fsr_feature_transparency(): R8_TYPELESS/R8_UNORM.
        // Only take it when the format matches, so a non-mask texture at slot 4
        // can never be mistaken for one. This is a real alpha mask, NOT color —
        // feeding it to FSR4 protects hair/alpha edges without any code patch.
        if (in[4].format == DXGI_FORMAT_R8_UNORM || in[4].format == DXGI_FORMAT_R8_TYPELESS)
            cap.transparency_srv = curSrvs[4];

        // Read the game's real per-frame jitter from cb0[112]/[113] while the
        // context and buffer are live. This is the same source Bridge uses and
        // carries the game's actual phase — unlike our synthesized Halton.
        if (curCb0 != nullptr)
        {
            float nx = 0.0f, ny = 0.0f;
            if (ReadCbJitter(ctx, curCb0, nx, ny))
            {
                cap.cb_jitter_x = nx;
                cap.cb_jitter_y = ny;
                cap.cb_jitter_valid = true;
            }
        }

        // The views above that are non-null are handed to g_capture (released on
        // the next capture). Every OTHER view from this second Get() must be
        // released here: leaking them adds ~5 COM refs per frame (~16k over
        // 3300 frames) and can keep stale pre-resolution-change textures alive.
        for (int i = 0; i < 7; ++i)
        {
            if (i == 0 || i == 2 || i == 3 || (i == 4 && cap.transparency_srv != nullptr))
                continue; // transferred to cap / g_capture
            if (curSrvs[i])
                curSrvs[i]->Release();
        }
        if (curRtvs[0])
            curRtvs[0]->Release(); // RTV1 is transferred to cap / g_capture
        if (curCb0)
            curCb0->Release(); // cb0 jitter already copied into cap

        // The glue re-resolves ID3D11Resource from these views with a proper
        // AddRef via ResolveResource(), so we keep the views alive (refs held in
        // g_capture and released on the next capture) and leave the raw resource
        // fields at nullptr. They are diagnostic-only.

        {
            std::lock_guard lock(g_capture_mutex);
            // Release previous frame's held views.
            if (g_capture.color_srv) g_capture.color_srv->Release();
            if (g_capture.depth_srv) g_capture.depth_srv->Release();
            if (g_capture.motion_srv) g_capture.motion_srv->Release();
            if (g_capture.transparency_srv) g_capture.transparency_srv->Release();
            if (g_capture.output_rtv) g_capture.output_rtv->Release();

            cap.generation = g_generation.fetch_add(1, std::memory_order_relaxed) + 1;
            cap.matched_frames = static_cast<std::uint32_t>(g_identify_count.fetch_add(1, std::memory_order_relaxed) + 1);
            g_capture = cap;
        }

        // Note: we intentionally keep the 4 view references (AddRef from
        // OMGetRenderTargets/PSGetShaderResources) in g_capture so the resources
        // stay alive until the next capture.

        // Feed the capture into OptiScaler's FSR4 pipeline synchronously, while
        // the FSR2 pass resources and device context are still live. The flag
        // prevents our own dispatch's Draw calls from re-entering Identify.
        t_in_evaluate = true;
        bool handled = GenshinFsr2Bridge::OnFsr2PassIdentified(ctx, cap);
        t_in_evaluate = false;
        return handled;
    }

    static void WINAPI hkDraw(ID3D11DeviceContext* ctx, UINT vertexCount, UINT startVertexLocation)
    {
        g_draw_calls.fetch_add(1, std::memory_order_relaxed);
        bool handled = false;
        if (vertexCount == 3)
            handled = Identify(ctx, vertexCount);
        if (!handled)
            o_Draw(ctx, vertexCount, startVertexLocation);
    }

    static void WINAPI hkDrawIndexed(ID3D11DeviceContext* ctx, UINT indexCount, UINT startIndexLocation,
                                     INT baseVertexLocation, UINT flags)
    {
        g_draw_calls.fetch_add(1, std::memory_order_relaxed);
        bool handled = false;
        if (indexCount == 3)
            handled = Identify(ctx, indexCount);
        if (!handled)
            o_DrawIndexed(ctx, indexCount, startIndexLocation, baseVertexLocation, flags);
    }
} // namespace

namespace Dx11Fsr2Capture
{
    bool Install(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        if (g_installed.load(std::memory_order_relaxed))
            return true;
        if (context == nullptr)
            return false;
        g_context = context;

        PVOID* vtable = *(PVOID**) context;
        o_Draw = reinterpret_cast<PFN_Draw>(vtable[kVTableIndex_Draw]);
        o_DrawIndexed = reinterpret_cast<PFN_DrawIndexed>(vtable[kVTableIndex_DrawIndexed]);
        if (o_Draw == nullptr || o_DrawIndexed == nullptr)
            return false;

        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        DetourAttach(reinterpret_cast<PVOID*>(&o_Draw), reinterpret_cast<PVOID>(&hkDraw));
        DetourAttach(reinterpret_cast<PVOID*>(&o_DrawIndexed), reinterpret_cast<PVOID>(&hkDrawIndexed));
        LONG result = DetourTransactionCommit();
        if (result != NO_ERROR)
        {
            LOG_ERROR("[GenshinFsr2] Draw vtable hook failed: {}", result);
            o_Draw = nullptr;
            o_DrawIndexed = nullptr;
            return false;
        }

        g_installed.store(true, std::memory_order_release);
        LOG_INFO("[GenshinFsr2] Draw vtable hooks installed");
        return true;
    }

    void Uninstall()
    {
        if (!g_installed.load(std::memory_order_relaxed))
            return;
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        if (o_Draw) DetourDetach(reinterpret_cast<PVOID*>(&o_Draw), reinterpret_cast<PVOID>(&hkDraw));
        if (o_DrawIndexed) DetourDetach(reinterpret_cast<PVOID*>(&o_DrawIndexed), reinterpret_cast<PVOID>(&hkDrawIndexed));
        DetourTransactionCommit();
        o_Draw = nullptr;
        o_DrawIndexed = nullptr;

        if (g_jitterStaging != nullptr)
        {
            g_jitterStaging->Release();
            g_jitterStaging = nullptr;
            g_jitterStagingBytes = 0;
        }

        {
            std::lock_guard lock(g_capture_mutex);
            if (g_capture.color_srv) g_capture.color_srv->Release();
            if (g_capture.depth_srv) g_capture.depth_srv->Release();
            if (g_capture.motion_srv) g_capture.motion_srv->Release();
            if (g_capture.transparency_srv) g_capture.transparency_srv->Release();
            if (g_capture.output_rtv) g_capture.output_rtv->Release();
            g_capture = {};
        }
        g_installed.store(false, std::memory_order_release);
    }

    bool IsInstalled()
    {
        return g_installed.load(std::memory_order_relaxed);
    }

    ID3D11DeviceContext* GetContext()
    {
        return g_installed.load(std::memory_order_relaxed) ? g_context : nullptr;
    }

    bool HasCapture()
    {
        std::lock_guard lock(g_capture_mutex);
        return g_capture.generation != 0;
    }

    Capture LastCapture()
    {
        std::lock_guard lock(g_capture_mutex);
        return g_capture;
    }

    std::uint64_t DrawCallCount()
    {
        return g_draw_calls.load(std::memory_order_relaxed);
    }

    std::uint64_t IdentifyCount()
    {
        return g_identify_count.load(std::memory_order_relaxed);
    }
} // namespace Dx11Fsr2Capture
