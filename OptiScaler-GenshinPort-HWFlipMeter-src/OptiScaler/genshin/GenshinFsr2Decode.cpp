#include "pch.h"
#include "GenshinFsr2Decode.h"

#include "Logger.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <atomic>
#include <mutex>

namespace
{
    // Bridge Ffx12ShaderSource.h:26-59 (default decode variant, FFX12_MOTION_RAW
    // and FFX12_MOTION_DEADZONE off). g_flip is 1.0 on the FSR path.
    //   d = c.rg - 0.498039;  mv = -sign(d) * (4*d*d) * g_flip
    // Reversed-depth NOT involved; this is purely the R10G10B10A2 squared
    // encoding that Genshin's FSR2 accumulate shader writes.
    static const char kMotionDecodeCs[] = R"(
cbuffer MotionParams : register(b0)
{
    float g_flip;
    float3 g_pad;
};
Texture2D<float4> in_mv : register(t0);
RWTexture2D<float2> out_mv : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    float4 c = in_mv.Load(int3(id.xy, 0));
    float2 d = c.rg - 0.498039;
    float2 mv = -sign(d) * (4.0 * d * d) * g_flip;
    out_mv[id.xy] = mv;
}
)";

    std::mutex g_mutex;
    bool g_ready = false;
    std::atomic_bool g_dispatchedOnce {false};

    ID3D11ComputeShader* g_cs = nullptr;
    ID3D11Buffer* g_motionCb = nullptr;

    // Decoded motion pool (R16G16_FLOAT, UAV|SRV), recreated on size change.
    ID3D11Texture2D* g_decodedTex = nullptr;
    ID3D11UnorderedAccessView* g_decodedUav = nullptr;
    ID3D11ShaderResourceView* g_decodedSrv = nullptr;
    std::uint32_t g_poolW = 0, g_poolH = 0;

    // Typed SRV over the game's R10G10B10A2_TYPELESS motion resource, recreated
    // when the underlying resource changes (e.g. resolution change / new frame).
    ID3D11ShaderResourceView* g_gameMotionTypedSrv = nullptr;
    ID3D11Resource* g_gameMotionResource = nullptr; // owned AddRef, released with the SRV

    // Stable neutral exposure 1x1 R32_FLOAT = 1.0.
    ID3D11Texture2D* g_exposureTex = nullptr;
    ID3D11ShaderResourceView* g_exposureSrv = nullptr;

    void ReleaseDecodedPool()
    {
        if (g_decodedSrv) { g_decodedSrv->Release(); g_decodedSrv = nullptr; }
        if (g_decodedUav) { g_decodedUav->Release(); g_decodedUav = nullptr; }
        if (g_decodedTex) { g_decodedTex->Release(); g_decodedTex = nullptr; }
        g_poolW = g_poolH = 0;
    }

    void ReleaseGameTypedSrv()
    {
        if (g_gameMotionTypedSrv) { g_gameMotionTypedSrv->Release(); g_gameMotionTypedSrv = nullptr; }
        if (g_gameMotionResource) { g_gameMotionResource->Release(); g_gameMotionResource = nullptr; }
    }

    bool EnsureDecodedPool(ID3D11Device* device, std::uint32_t w, std::uint32_t h)
    {
        if (g_decodedSrv != nullptr && g_decodedUav != nullptr && g_poolW == w && g_poolH == h)
            return true;
        ReleaseDecodedPool();

        D3D11_TEXTURE2D_DESC td {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(device->CreateTexture2D(&td, nullptr, &g_decodedTex)) || g_decodedTex == nullptr)
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateTexture2D(R16G16_FLOAT {}x{}) failed", w, h);
            return false;
        }

        D3D11_UNORDERED_ACCESS_VIEW_DESC uav {};
        uav.Format = DXGI_FORMAT_R16G16_FLOAT;
        uav.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateUnorderedAccessView(g_decodedTex, &uav, &g_decodedUav)))
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateUnorderedAccessView failed");
            ReleaseDecodedPool();
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC srv {};
        srv.Format = DXGI_FORMAT_R16G16_FLOAT;
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(g_decodedTex, &srv, &g_decodedSrv)))
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateShaderResourceView(R16G16) failed");
            ReleaseDecodedPool();
            return false;
        }

        g_poolW = w;
        g_poolH = h;
        return true;
    }

    bool EnsureGameTypedSrv(ID3D11Device* device, ID3D11ShaderResourceView* gameSrv)
    {
        if (gameSrv == nullptr)
            return false;

        ID3D11Resource* res = nullptr;
        gameSrv->GetResource(&res);
        if (res == nullptr)
            return false;

        if (g_gameMotionTypedSrv != nullptr && g_gameMotionResource == res)
        {
            res->Release(); // GetResource AddRef'd; identity already cached
            return true;
        }

        ReleaseGameTypedSrv(); // drops the previous resource AddRef + old SRV

        // Bridge NgxBackend.cpp:5000-5021: the game texture is
        // R10G10B10A2_TYPELESS(23); TYPELESS cannot be used directly for an SRV,
        // so we build a fixed R10G10B10A2_UNORM SRV over the same resource.
        D3D11_SHADER_RESOURCE_VIEW_DESC srv {};
        srv.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;

        HRESULT hr = device->CreateShaderResourceView(res, &srv, &g_gameMotionTypedSrv);
        if (FAILED(hr) || g_gameMotionTypedSrv == nullptr)
        {
            // Fallback: reuse the game's own SRV if our typed SRV creation fails.
            LOG_WARN("[GenshinFsr2Decode] typed R10G10B10A2_UNORM SRV failed: {:X}, using game SRV", (UINT) hr);
            g_gameMotionTypedSrv = gameSrv;
            g_gameMotionTypedSrv->AddRef();
        }
        // Keep the AddRef from GetResource as our identity handle; it is dropped
        // by ReleaseGameTypedSrv() together with the SRV.
        g_gameMotionResource = res;
        return g_gameMotionTypedSrv != nullptr;
    }

    bool EnsureExposure(ID3D11Device* device)
    {
        if (g_exposureSrv != nullptr)
            return true;

        D3D11_TEXTURE2D_DESC td {};
        td.Width = 1;
        td.Height = 1;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        const float neutral = 1.0f;
        D3D11_SUBRESOURCE_DATA init {};
        init.pSysMem = &neutral;
        init.SysMemPitch = sizeof(float);

        if (FAILED(device->CreateTexture2D(&td, &init, &g_exposureTex)) || g_exposureTex == nullptr)
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateTexture2D(exposure) failed");
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC srv {};
        srv.Format = DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(g_exposureTex, &srv, &g_exposureSrv)))
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateShaderResourceView(exposure) failed");
            g_exposureTex->Release();
            g_exposureTex = nullptr;
            return false;
        }
        return true;
    }
} // namespace

namespace GenshinFsr2Decode
{
    bool Initialize(ID3D11Device* device)
    {
        if (device == nullptr)
            return false;
        std::lock_guard lock(g_mutex);
        if (g_ready)
            return true;

        ID3DBlob* csBlob = nullptr;
        ID3DBlob* errBlob = nullptr;
        HRESULT hr = D3DCompile(kMotionDecodeCs, sizeof(kMotionDecodeCs) - 1, nullptr, nullptr, nullptr,
                                "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob);
        if (FAILED(hr) || csBlob == nullptr)
        {
            if (errBlob)
            {
                LOG_ERROR("[GenshinFsr2Decode] CS compile failed: {}", (const char*) errBlob->GetBufferPointer());
                errBlob->Release();
            }
            return false;
        }
        if (errBlob) errBlob->Release();

        hr = device->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(), nullptr, &g_cs);
        csBlob->Release();
        if (FAILED(hr) || g_cs == nullptr)
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateComputeShader failed: {:X}", (UINT) hr);
            return false;
        }

        // b0: g_flip = 1.0 (FSR path; Bridge upload_motion_cb(ctx, inst, 1.0f)).
        D3D11_BUFFER_DESC cbDesc {};
        cbDesc.ByteWidth = 16;
        cbDesc.Usage = D3D11_USAGE_IMMUTABLE;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const float cbInit[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        D3D11_SUBRESOURCE_DATA cbData {};
        cbData.pSysMem = cbInit;
        hr = device->CreateBuffer(&cbDesc, &cbData, &g_motionCb);
        if (FAILED(hr) || g_motionCb == nullptr)
        {
            LOG_ERROR("[GenshinFsr2Decode] CreateBuffer(motion cb) failed: {:X}", (UINT) hr);
            g_cs->Release();
            g_cs = nullptr;
            return false;
        }

        if (!EnsureExposure(device))
        {
            g_motionCb->Release(); g_motionCb = nullptr;
            g_cs->Release(); g_cs = nullptr;
            return false;
        }

        g_ready = true;
        LOG_INFO("[GenshinFsr2Decode] initialized (motion squared-decode CS, neutral exposure)");
        return true;
    }

    bool Decode(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* gameMotionSrv,
                std::uint32_t width, std::uint32_t height, DecodedMotion& out)
    {
        out = {};
        if (!g_ready || ctx == nullptr || gameMotionSrv == nullptr || width == 0 || height == 0)
            return false;

        std::lock_guard lock(g_mutex);

        ID3D11Device* device = nullptr;
        ctx->GetDevice(&device);
        if (device == nullptr)
            return false;

        bool ok = EnsureGameTypedSrv(device, gameMotionSrv) &&
                  EnsureDecodedPool(device, width, height);
        device->Release();
        if (!ok)
            return false;

        // Save CS state so we don't disturb the game's own compute bindings.
        ID3D11ComputeShader* prevCs = nullptr;
        ctx->CSGetShader(&prevCs, nullptr, nullptr);
        ID3D11ShaderResourceView* prevSrv = nullptr;
        ctx->CSGetShaderResources(0, 1, &prevSrv);
        ID3D11Buffer* prevCb = nullptr;
        ctx->CSGetConstantBuffers(0, 1, &prevCb);
        ID3D11UnorderedAccessView* prevUav = nullptr;
        ctx->CSGetUnorderedAccessViews(0, 1, &prevUav);

        ctx->CSSetShader(g_cs, nullptr, 0);
        ID3D11ShaderResourceView* srvs[1] = {g_gameMotionTypedSrv};
        ctx->CSSetShaderResources(0, 1, srvs);
        ID3D11Buffer* cbs[1] = {g_motionCb};
        ctx->CSSetConstantBuffers(0, 1, cbs);
        ID3D11UnorderedAccessView* uavs[1] = {g_decodedUav};
        // Texture2D UAV is not append/consume -> pInitCounts must be null.
        ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);

        if (!g_dispatchedOnce.exchange(true))
            LOG_INFO("[GenshinFsr2Decode] first Dispatch {}x{} groups={}x{}",
                     width, height, (width + 7) / 8, (height + 7) / 8);
        ctx->Dispatch((width + 7) / 8, (height + 7) / 8, 1);

        // Restore CS state. IMPORTANT: D3D11 requires a non-null ppResources
        // array whenever NumViews > 0; passing nullptr with count 1 makes
        // d3d11.dll dereference ppResources[0] -> 0xc0000005 (this crashed the
        // first frame because the game's CS slots were empty -> prev*=null).
        // An array whose ELEMENT is null is the correct way to unbind a slot.
        ID3D11ShaderResourceView* restoreSrvs[1] = {prevSrv};
        ID3D11Buffer* restoreCbs[1] = {prevCb};
        ID3D11UnorderedAccessView* restoreUavs[1] = {prevUav};
        ctx->CSSetShader(prevCs, nullptr, 0);
        ctx->CSSetShaderResources(0, 1, restoreSrvs);
        ctx->CSSetConstantBuffers(0, 1, restoreCbs);
        ctx->CSSetUnorderedAccessViews(0, 1, restoreUavs, nullptr);
        if (prevCs) prevCs->Release();
        if (prevSrv) prevSrv->Release();
        if (prevCb) prevCb->Release();
        if (prevUav) prevUav->Release();

        out.motion_srv = g_decodedSrv;
        return true;
    }

    ID3D11ShaderResourceView* NeutralExposureSrv()
    {
        return g_exposureSrv;
    }

    bool IsReady()
    {
        return g_ready;
    }

    void Shutdown()
    {
        std::lock_guard lock(g_mutex);
        ReleaseDecodedPool();
        ReleaseGameTypedSrv();
        if (g_exposureSrv) { g_exposureSrv->Release(); g_exposureSrv = nullptr; }
        if (g_exposureTex) { g_exposureTex->Release(); g_exposureTex = nullptr; }
        if (g_motionCb) { g_motionCb->Release(); g_motionCb = nullptr; }
        if (g_cs) { g_cs->Release(); g_cs = nullptr; }
        g_ready = false;
    }
} // namespace GenshinFsr2Decode
