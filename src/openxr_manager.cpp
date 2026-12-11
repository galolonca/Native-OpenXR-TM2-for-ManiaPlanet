#include "openxr_manager.h"
#include "d3d11_hook.h"
#include "game_hooks.h"
#include "vr_config.h"
#include "log.h"
#include "openxr/openxr_loader_negotiation.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

thread_local bool t_capturingUI = false;
thread_local ID3D11DeviceContext* t_captureCtx = nullptr;
thread_local ID3D11RenderTargetView* t_capturedGameRTV = nullptr;

const char* g_blitVS = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.uv = uv;
    return o;
}
)";

const char* g_blitPS = R"(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);
cbuffer Params : register(b0) {
    float4 uvRect; // (uMin, vMin, uSize, vSize)
};
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 sampleUV = uvRect.xy + uv * uvRect.zw;
    float4 c = srcTex.Sample(linSamp, sampleUV);
    return float4(c.rgb, 1.0f);
}
)";

const char* g_uiBlitPS = R"(
Texture2D uiTex : register(t0);
SamplerState linSamp : register(s0);
cbuffer UIBlitParams : register(b0) {
    float4 uvRect;     // (uMin, vMin, uSize, vSize)
    float4 cursorInfo; // (cursorU, cursorV, visible, isOpaqueMode)
    float4 texInfo;    // (texW, texH, hasUiTex, isLaserPointer)
};

float sdTriangle(float2 p, float2 p0, float2 p1, float2 p2) {
    float2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
    float2 v0 = p - p0,  v1 = p - p1,  v2 = p - p2;
    float2 pq0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0f, 1.0f);
    float2 pq1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0f, 1.0f);
    float2 pq2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0f, 1.0f);
    float s = sign(e0.x * e2.y - e0.y * e2.x);
    float2 d = min(min(
        float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
        float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
        float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
    return -sqrt(d.x) * sign(d.y);
}

float sdCursorArrow(float2 p) {
    float d0 = sdTriangle(p, float2(0.0f, 0.0f), float2(0.0f, 21.0f), float2(6.0f, 16.0f));
    float d1 = sdTriangle(p, float2(0.0f, 0.0f), float2(6.0f, 16.0f), float2(15.0f, 15.0f));
    float d2 = sdTriangle(p, float2(5.5f, 15.0f), float2(8.5f, 14.0f), float2(12.5f, 22.5f));
    float d3 = sdTriangle(p, float2(5.5f, 15.0f), float2(12.5f, 22.5f), float2(9.5f, 23.5f));
    return min(min(d0, d1), min(d2, d3));
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 sampleUV = uvRect.xy + uv * uvRect.zw;
    float3 outRGB = float3(0.0f, 0.0f, 0.0f);
    float outA = 0.0f;

    if (texInfo.z > 0.5f) {
        float4 c = uiTex.Sample(linSamp, sampleUV);
        if (cursorInfo.w > 0.5f) {
            outRGB = c.rgb;
            outA = 1.0f;
        } else {
            outRGB = c.rgb;
            float alpha = saturate(1.0f - c.a);
            float maxC = max(c.r, max(c.g, c.b));
            outA = max(alpha, saturate(maxC));
        }
    } else if (cursorInfo.w > 0.5f) {
        outA = 1.0f;
    }

    if (cursorInfo.z > 0.5f) {
        float scale = max(texInfo.y / 1080.0f, 0.5f);
        float2 p = (sampleUV - cursorInfo.xy) * texInfo.xy / scale;
        if (p.x >= -15.0f && p.x <= 24.0f && p.y >= -15.0f && p.y <= 32.0f) {
            if (texInfo.w > 0.5f) {
                float r = length(p);
                float darkHalo = exp(-pow((r - 9.0f) / 2.8f, 2.0f)) * 0.70f + exp(-pow(r / 5.0f, 2.0f)) * 0.65f;
                float ring = exp(-pow((r - 8.5f) / 1.8f, 2.0f));
                float dotGlow = exp(-pow(r / 2.6f, 2.0f));
                float3 laserCol = lerp(float3(0.15f, 0.92f, 1.0f), float3(1.0f, 1.0f, 1.0f), dotGlow * 0.75f);
                float laserA = saturate(ring * 0.90f + dotGlow * 0.98f);
                outRGB = outRGB * (1.0f - darkHalo * 0.65f);
                outA = max(outA, darkHalo * 0.65f);
                outRGB = lerp(outRGB, laserCol, laserA);
                outA = max(outA, laserA);
            } else if (p.x >= -6.0f) {
                float d = sdCursorArrow(p);
                float dShadow = sdCursorArrow(p - float2(1.5f, 2.0f));
                float outlineCov = clamp(smoothstep(2.2f, 0.9f, d), 0.0f, 1.0f);
                float fillCov = clamp(smoothstep(0.65f, -0.65f, d), 0.0f, 1.0f);
                float shadowA = 0.55f * clamp(smoothstep(3.2f, 0.2f, dShadow), 0.0f, 1.0f);

                float3 curPremul = float3(1.0f, 1.0f, 1.0f) * fillCov;
                float arrowA = max(outlineCov, fillCov);
                float curA = arrowA + shadowA * (1.0f - arrowA);

                outRGB = curPremul + outRGB * (1.0f - curA);
                outA = curA + outA * (1.0f - curA);
            }
        }
    }

    return float4(outRGB, outA);
}
)";

const char* g_compositePS = R"(
Texture2D worldTex : register(t0);
Texture2D uiTex    : register(t1);
SamplerState linSamp : register(s0);
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float4 world = worldTex.Sample(linSamp, uv);
    float4 ui    = uiTex.Sample(linSamp, uv);
    return float4(ui.rgb + world.rgb * saturate(ui.a), 1.0f);
}
)";

struct BlitParams {
    float uMin;
    float vMin;
    float uSize;
    float vSize;
};

struct UIBlitParams {
    float uMin;
    float vMin;
    float uSize;
    float vSize;
    float cursorU;
    float cursorV;
    float cursorVisible;
    float isOpaqueMode;
    float texW;
    float texH;
    float hasUiTex;
    float isLaserPointer;
};
static_assert(sizeof(UIBlitParams) == 48, "UIBlitParams must be 16-byte aligned");

class D3D11StateBackup {
public:
    explicit D3D11StateBackup(ID3D11DeviceContext* ctx) : m_ctx(ctx) {
        if (!m_ctx) return;
        m_ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, m_rtvs, &m_dsv);
        m_ctx->RSGetViewports(&m_numViewports, m_viewports);
        m_ctx->RSGetState(&m_rs);
        m_ctx->OMGetBlendState(&m_blend, m_blendFactor, &m_sampleMask);
        m_ctx->OMGetDepthStencilState(&m_dss, &m_stencilRef);
        m_ctx->VSGetShader(&m_vs, nullptr, nullptr);
        m_ctx->PSGetShader(&m_ps, nullptr, nullptr);
        m_ctx->GSGetShader(&m_gs, nullptr, nullptr);
        m_ctx->HSGetShader(&m_hs, nullptr, nullptr);
        m_ctx->DSGetShader(&m_ds, nullptr, nullptr);
        m_ctx->IAGetInputLayout(&m_inputLayout);
        m_ctx->IAGetPrimitiveTopology(&m_topology);
        m_ctx->PSGetShaderResources(0, 2, m_psSrvs);
        m_ctx->PSGetSamplers(0, 1, &m_psSampler);
        m_ctx->PSGetConstantBuffers(0, 1, &m_psCb);
    }

    ~D3D11StateBackup() {
        if (!m_ctx) return;
        m_ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, m_rtvs, m_dsv);
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
            if (m_rtvs[i]) m_rtvs[i]->Release();
        }
        if (m_dsv) m_dsv->Release();

        m_ctx->RSSetViewports(m_numViewports, m_viewports);
        m_ctx->RSSetState(m_rs);
        if (m_rs) m_rs->Release();

        D3D11Hook::CallOriginalOMSetBlendState(m_ctx, m_blend, m_blendFactor, m_sampleMask);
        if (m_blend) m_blend->Release();

        m_ctx->OMSetDepthStencilState(m_dss, m_stencilRef);
        if (m_dss) m_dss->Release();

        m_ctx->VSSetShader(m_vs, nullptr, 0);
        if (m_vs) m_vs->Release();
        m_ctx->PSSetShader(m_ps, nullptr, 0);
        if (m_ps) m_ps->Release();
        m_ctx->GSSetShader(m_gs, nullptr, 0);
        if (m_gs) m_gs->Release();
        m_ctx->HSSetShader(m_hs, nullptr, 0);
        if (m_hs) m_hs->Release();
        m_ctx->DSSetShader(m_ds, nullptr, 0);
        if (m_ds) m_ds->Release();

        m_ctx->IASetInputLayout(m_inputLayout);
        if (m_inputLayout) m_inputLayout->Release();
        m_ctx->IASetPrimitiveTopology(m_topology);

        m_ctx->PSSetShaderResources(0, 2, m_psSrvs);
        for (int i = 0; i < 2; ++i) {
            if (m_psSrvs[i]) m_psSrvs[i]->Release();
        }
        m_ctx->PSSetSamplers(0, 1, &m_psSampler);
        if (m_psSampler) m_psSampler->Release();
        m_ctx->PSSetConstantBuffers(0, 1, &m_psCb);
        if (m_psCb) m_psCb->Release();
    }

private:
    ID3D11DeviceContext* m_ctx = nullptr;
    ID3D11RenderTargetView* m_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* m_dsv = nullptr;
    UINT m_numViewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT m_viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    ID3D11RasterizerState* m_rs = nullptr;
    ID3D11BlendState* m_blend = nullptr;
    FLOAT m_blendFactor[4] = {};
    UINT m_sampleMask = 0xFFFFFFFFu;
    ID3D11DepthStencilState* m_dss = nullptr;
    UINT m_stencilRef = 0;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11GeometryShader* m_gs = nullptr;
    ID3D11HullShader* m_hs = nullptr;
    ID3D11DomainShader* m_ds = nullptr;
    ID3D11InputLayout* m_inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY m_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11ShaderResourceView* m_psSrvs[2] = {};
    ID3D11SamplerState* m_psSampler = nullptr;
    ID3D11Buffer* m_psCb = nullptr;
};

bool IsSrgbFormat(DXGI_FORMAT fmt) {
    return fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
}

DXGI_FORMAT ToTypeless8Bit(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_TYPELESS;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return DXGI_FORMAT_B8G8R8A8_TYPELESS;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return DXGI_FORMAT_B8G8R8X8_TYPELESS;
        default:
            return fmt;
    }
}

DXGI_FORMAT ChooseSrvFormat(DXGI_FORMAT bbFormat, DXGI_FORMAT targetSwapchainFormat) {
    bool wantSrgb = IsSrgbFormat(targetSwapchainFormat);
    switch (bbFormat) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return wantSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return wantSrgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return wantSrgb ? DXGI_FORMAT_B8G8R8X8_UNORM_SRGB : DXGI_FORMAT_B8G8R8X8_UNORM;
        default:
            return bbFormat;
    }
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], len);
    return w;
}

bool ExtractLibraryPathFromJson(const std::wstring& jsonPath, std::wstring& outDllPath) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, jsonPath.c_str(), L"rb") != 0 || !f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(f);
        return false;
    }
    std::string content(static_cast<size_t>(sz), '\0');
    fread(&content[0], 1, static_cast<size_t>(sz), f);
    fclose(f);

    const char* key = "\"library_path\"";
    size_t pos = content.find(key);
    if (pos == std::string::npos) return false;
    pos = content.find(':', pos + strlen(key));
    if (pos == std::string::npos) return false;
    pos = content.find('"', pos + 1);
    if (pos == std::string::npos) return false;
    ++pos;

    std::string raw;
    for (size_t i = pos; i < content.size(); ++i) {
        char c = content[i];
        if (c == '\\' && i + 1 < content.size()) {
            raw.push_back(content[++i]);
        } else if (c == '"') {
            break;
        } else {
            raw.push_back(c);
        }
    }
    if (raw.empty()) return false;

    std::wstring libWide = Utf8ToWide(raw);
    if (libWide.empty()) return false;

    bool isAbs = (libWide.size() >= 2 && libWide[1] == L':') ||
                 (libWide.size() >= 2 && libWide[0] == L'\\' && libWide[1] == L'\\');
    if (isAbs) {
        outDllPath = libWide;
        return true;
    }

    size_t slash = jsonPath.find_last_of(L"\\/");
    std::wstring dir = (slash != std::wstring::npos) ? jsonPath.substr(0, slash + 1) : L"";
    if (libWide.size() >= 2 && libWide[0] == L'.' && (libWide[1] == L'\\' || libWide[1] == L'/')) {
        libWide = libWide.substr(2);
    }
    outDllPath = dir + libWide;
    return true;
}

float ExtractOpenXRYaw(const XrQuaternionf& q) {
    float fwdX = -2.0f * (q.x * q.z + q.w * q.y);
    float fwdZ = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    if ((fwdX * fwdX + fwdZ * fwdZ) < 1e-4f) return 0.0f;
    return std::atan2(-fwdX, -fwdZ);
}

XrVector3f RotateVecXR(const XrQuaternionf& q, const XrVector3f& v) {
    float ux = q.x, uy = q.y, uz = q.z, w = q.w;
    float tx = 2.0f * (uy * v.z - uz * v.y);
    float ty = 2.0f * (uz * v.x - ux * v.z);
    float tz = 2.0f * (ux * v.y - uy * v.x);
    float cx = uy * tz - uz * ty;
    float cy = uz * tx - ux * tz;
    float cz = ux * ty - uy * tx;
    return {
        v.x + w * tx + cx,
        v.y + w * ty + cy,
        v.z + w * tz + cz
    };
}

float ApplyDeadzone(float v, float dz) {
    float a = std::fabs(v);
    if (a <= dz) return 0.0f;
    float sign = (v >= 0.0f) ? 1.0f : -1.0f;
    float denom = 1.0f - dz;
    if (denom < 1e-4f) return 0.0f;
    return sign * std::clamp((a - dz) / denom, 0.0f, 1.0f);
}

void SendMouseClickButton(bool down) {
    INPUT inp{};
    inp.type = INPUT_MOUSE;
    inp.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput(1, &inp, sizeof(INPUT));
}

D3D11_BLEND_DESC BuildTransmittanceUIBlendDesc(const D3D11_BLEND_DESC& src) {
    D3D11_BLEND_DESC d = src;
    d.IndependentBlendEnable = FALSE;
    D3D11_RENDER_TARGET_BLEND_DESC& rt = d.RenderTarget[0];
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    const bool isOpaque = (!rt.BlendEnable) ||
        (rt.SrcBlend == D3D11_BLEND_ONE && rt.DestBlend == D3D11_BLEND_ZERO && rt.BlendOp == D3D11_BLEND_OP_ADD);

    if (isOpaque) {
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D11_BLEND_ONE;
        rt.DestBlend = D3D11_BLEND_ZERO;
        rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
        rt.DestBlendAlpha = D3D11_BLEND_ZERO;
        rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        return d;
    }

    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (rt.DestBlend == D3D11_BLEND_INV_SRC_ALPHA) {
        rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    } else if (rt.DestBlend == D3D11_BLEND_ONE) {
        rt.DestBlendAlpha = D3D11_BLEND_ONE;
    } else if (rt.DestBlend == D3D11_BLEND_SRC_ALPHA) {
        rt.DestBlendAlpha = D3D11_BLEND_SRC_ALPHA;
    } else {
        rt.DestBlendAlpha = (rt.DestBlend == D3D11_BLEND_ZERO) ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
    }
    return d;
}

} // namespace

OpenXRManager& OpenXRManager::Get() {
    static OpenXRManager instance;
    return instance;
}

void OpenXRManager::SetGameSwapChain(IDXGISwapChain* swapChain, HWND hwnd) {
    m_gameSwapChain.store(swapChain, std::memory_order_release);
    if (hwnd) {
        m_gameHwnd.store(hwnd, std::memory_order_release);
    }
}

void OpenXRManager::NotifyWorldRendered() {
    m_worldRenderedThisFrame.store(true, std::memory_order_relaxed);
}

bool OpenXRManager::ShouldSeparateUI() const {
    return m_initialized.load(std::memory_order_relaxed) &&
           m_sessionRunning.load(std::memory_order_relaxed) &&
           m_stereoOverrideActive.load(std::memory_order_relaxed) &&
           m_worldRenderedThisFrame.load(std::memory_order_relaxed) &&
           (m_psUiBlit != nullptr) &&
           (m_psComposite != nullptr);
}

bool OpenXRManager::IsCapturingUIOnThisThread(ID3D11DeviceContext* ctx) const {
    return t_capturingUI && ctx && (ctx == t_captureCtx);
}

bool OpenXRManager::GetDesiredRenderSize(uint32_t& outW, uint32_t& outH) const {
    if (!m_initialized.load(std::memory_order_acquire) ||
        !m_nativeResRuntimeOk.load(std::memory_order_relaxed)) {
        return false;
    }
    const uint32_t recW = m_viewConfigs[0].recommendedImageRectWidth;
    const uint32_t recH = m_viewConfigs[0].recommendedImageRectHeight;
    if (recW < 640 || recH < 640) return false;

    bool enabled = true;
    float scale = 1.0f;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        const VRConfig& cfg = GetVRConfig();
        enabled = cfg.nativeVrResolution;
        scale = std::clamp(cfg.vrResolutionScale, 0.50f, 1.50f);
    }
    if (!enabled) return false;

    double recPixels = static_cast<double>(recW) * static_cast<double>(recH);
    double targetH = std::sqrt(recPixels * (9.0 / 16.0)) * 1.09 * static_cast<double>(scale);
    uint32_t mult = std::clamp(static_cast<uint32_t>(std::lround(targetH / 144.0)), 5u, 16u);
    outW = mult * 256u; // 1280..4096, exact multiple of 16
    outH = mult * 144u; // 720..2304, exact multiple of 16, exact 16:9
    return true;
}

bool OpenXRManager::ShouldPreventFullscreen() const {
    if (!m_nativeResRuntimeOk.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    return GetVRConfig().nativeVrResolution;
}

bool OpenXRManager::IsNativeVrResolutionActive() const {
    uint32_t w = 0, h = 0;
    return GetDesiredRenderSize(w, h);
}

void OpenXRManager::DisableNativeVrResolutionRuntime() {
    m_nativeResRuntimeOk.store(false, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    VRConfig& cfg = GetVRConfig();
    cfg.nativeVrResolution = false;
    SaveVRConfigUnlocked(cfg);
    LOG("WARNING: Fallback triggered - disabled nativeVrResolution after ResizeBuffers failure");
}

void OpenXRManager::NotifyFullscreenBlocked() {
    m_blockedFullscreen.store(true, std::memory_order_release);
}

void OpenXRManager::EnsureBorderlessWindowFit(HWND hwnd) {
    bool wasBlocked = m_blockedFullscreen.exchange(false, std::memory_order_acq_rel);
    if (!hwnd || !IsWindow(hwnd) || !IsNativeVrResolutionActive()) {
        return;
    }

    static ULONGLONG s_lastPeriodicFitMs = 0;
    const ULONGLONG now = GetTickCount64();
    const bool periodicDue = (now - s_lastPeriodicFitMs) >= 2000;
    if (!wasBlocked && m_borderlessApplied && m_borderlessRecheckFrames <= 0 && !periodicDue) {
        return;
    }
    if (m_borderlessRecheckFrames > 0) {
        --m_borderlessRecheckFrames;
    }
    s_lastPeriodicFitMs = now;

    HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMon, &mi)) return;

    RECT crc{};
    if (!GetClientRect(hwnd, &crc)) return;
    POINT tl{ crc.left, crc.top };
    POINT br{ crc.right, crc.bottom };
    if (!ClientToScreen(hwnd, &tl) || !ClientToScreen(hwnd, &br)) return;

    const LONG monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const LONG monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    const LONG curW = br.x - tl.x;
    const LONG curH = br.y - tl.y;
    const bool overflowsMonitor =
        (tl.x < mi.rcMonitor.left - 2) || (tl.y < mi.rcMonitor.top - 2) ||
        (br.x > mi.rcMonitor.right + 2) || (br.y > mi.rcMonitor.bottom + 2);

    LONG style = GetWindowLongA(hwnd, GWL_STYLE);
    const bool hasFrame = (style & (WS_CAPTION | WS_THICKFRAME)) != 0;
    const bool sizeMismatch = (std::abs(curW - monW) > 2) || (std::abs(curH - monH) > 2);

    if (overflowsMonitor || hasFrame || sizeMismatch) {
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
        style |= WS_POPUP;
        SetWindowLongA(hwnd, GWL_STYLE, style);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, monW, monH,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);

        RECT newCrc{};
        if (GetClientRect(hwnd, &newCrc)) {
            POINT ntl{ newCrc.left, newCrc.top };
            POINT nbr{ newCrc.right, newCrc.bottom };
            if (ClientToScreen(hwnd, &ntl) && ClientToScreen(hwnd, &nbr)) {
                tl = ntl;
                br = nbr;
            }
        }
        LOG("Adjusted game window to Borderless Fullscreen (client %ldx%ld -> %ldx%ld, monitor %ldx%ld at %ld,%ld)",
            curW, curH, br.x - tl.x, br.y - tl.y, monW, monH, mi.rcMonitor.left, mi.rcMonitor.top);
    }
    if (!m_loggedWindowClientRect) {
        m_loggedWindowClientRect = true;
        LOG("Verified game client rect for cursor mapping: %ldx%ld at (%ld,%ld)-(%ld,%ld) [monitor %ldx%ld]",
            br.x - tl.x, br.y - tl.y, tl.x, tl.y, br.x, br.y, monW, monH);
    }
    m_borderlessApplied = true;
}

void OpenXRManager::GetControllerInput(VRControllerInput& outInput) {
    std::lock_guard<std::mutex> lock(m_ctrlMutex);
    outInput = m_ctrlInput;
}

void OpenXRManager::SetGameVibration(float left, float right) {
    std::lock_guard<std::mutex> lock(m_vibMutex);
    m_gameVibLeft = std::clamp(left, 0.0f, 1.0f);
    m_gameVibRight = std::clamp(right, 0.0f, 1.0f);
    m_lastGameVibMs = GetTickCount64();
}

bool OpenXRManager::LoadOpenXRRuntime() {
    if (m_pfnGetInstanceProcAddr) return true;

    std::wstring runtimeJsonPath;
    wchar_t envBuf[MAX_PATH] = {};
    DWORD envLen = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", envBuf, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH) {
        runtimeJsonPath = envBuf;
    } else {
        wchar_t regBuf[MAX_PATH] = {};
        DWORD pathSize = sizeof(regBuf);
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            if (RegQueryValueExW(hKey, L"ActiveRuntime", nullptr, nullptr, reinterpret_cast<LPBYTE>(regBuf), &pathSize) == ERROR_SUCCESS) {
                runtimeJsonPath = regBuf;
            }
            RegCloseKey(hKey);
        }
    }

    std::wstring dllPath;
    if (!runtimeJsonPath.empty()) {
        LOG("OpenXR ActiveRuntime JSON: %ls", runtimeJsonPath.c_str());
        if (!ExtractLibraryPathFromJson(runtimeJsonPath, dllPath)) {
            LOG("WARNING: Could not parse library_path from ActiveRuntime JSON");
        }
    }

    if (!dllPath.empty() && GetFileAttributesW(dllPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        LOG("Loading OpenXR runtime DLL: %ls", dllPath.c_str());
        m_runtimeModule = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!m_runtimeModule) {
            m_runtimeModule = LoadLibraryW(dllPath.c_str());
        }
    }

    if (!m_runtimeModule) {
        LOG("Trying fallback openxr_loader.dll...");
        m_runtimeModule = LoadLibraryW(L"openxr_loader.dll");
    }

    if (!m_runtimeModule) {
        LOG("ERROR: Failed to load any OpenXR runtime or loader DLL (err=%lu)", GetLastError());
        return false;
    }

    m_pfnGetInstanceProcAddr = reinterpret_cast<PFN_xrGetInstanceProcAddr>(
        GetProcAddress(m_runtimeModule, "xrGetInstanceProcAddr"));

    if (!m_pfnGetInstanceProcAddr) {
        auto pfnNegotiate = reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(
            GetProcAddress(m_runtimeModule, "xrNegotiateLoaderRuntimeInterface"));
        if (pfnNegotiate) {
            XrNegotiateLoaderInfo loaderInfo{};
            loaderInfo.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
            loaderInfo.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
            loaderInfo.structSize = sizeof(XrNegotiateLoaderInfo);
            loaderInfo.minInterfaceVersion = 1;
            loaderInfo.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
            loaderInfo.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
            loaderInfo.maxApiVersion = XR_MAKE_VERSION(1, 0xFFFF, 0xFFFFFFFF);

            XrNegotiateRuntimeRequest runtimeRequest{};
            runtimeRequest.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
            runtimeRequest.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
            runtimeRequest.structSize = sizeof(XrNegotiateRuntimeRequest);

            XrResult res = pfnNegotiate(&loaderInfo, &runtimeRequest);
            if (XR_SUCCEEDED(res) && runtimeRequest.getInstanceProcAddr) {
                m_pfnGetInstanceProcAddr = runtimeRequest.getInstanceProcAddr;
                LOG("Negotiated OpenXR runtime interface! getInstanceProcAddr=%p", m_pfnGetInstanceProcAddr);
            } else {
                LOG("ERROR: xrNegotiateLoaderRuntimeInterface failed: %d", res);
            }
        }
    }

    if (!m_pfnGetInstanceProcAddr) {
        LOG("ERROR: Failed to resolve xrGetInstanceProcAddr");
        FreeLibrary(m_runtimeModule);
        m_runtimeModule = nullptr;
        return false;
    }
    return true;
}

#define GET_XR_PROC(name) \
    if (XR_FAILED(m_pfnGetInstanceProcAddr(m_instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&m_##name)))) { \
        LOG("ERROR: Failed to resolve OpenXR proc: " #name); \
        return false; \
    }

#define GET_XR_PROC_OPT(name) \
    if (XR_FAILED(m_pfnGetInstanceProcAddr(m_instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&m_##name)))) { \
        m_##name = nullptr; \
    }

bool OpenXRManager::CreateInstance() {
    if (m_instance != XR_NULL_HANDLE) return true;

    PFN_xrCreateInstance pfnCreateInstance = nullptr;
    if (XR_FAILED(m_pfnGetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance",
            reinterpret_cast<PFN_xrVoidFunction*>(&pfnCreateInstance))) || !pfnCreateInstance) {
        LOG("ERROR: xrCreateInstance unavailable");
        return false;
    }
    m_xrCreateInstance = pfnCreateInstance;

    const char* extensions[] = {
        XR_KHR_D3D11_ENABLE_EXTENSION_NAME
    };

    XrInstanceCreateInfo createInfo{ XR_TYPE_INSTANCE_CREATE_INFO };
    strcpy_s(createInfo.applicationInfo.applicationName, "Trackmania 2 OpenXR VR");
    createInfo.applicationInfo.applicationVersion = 4;
    strcpy_s(createInfo.applicationInfo.engineName, "GameBox");
    createInfo.applicationInfo.engineVersion = 4;
    createInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    createInfo.enabledExtensionCount = 1;
    createInfo.enabledExtensionNames = extensions;

    XrResult res = m_xrCreateInstance(&createInfo, &m_instance);
    if (XR_FAILED(res)) {
        LOG("xrCreateInstance failed: %d", res);
        return false;
    }

    GET_XR_PROC(xrDestroyInstance);
    GET_XR_PROC(xrGetSystem);
    GET_XR_PROC(xrGetSystemProperties);
    GET_XR_PROC(xrCreateSession);
    GET_XR_PROC(xrDestroySession);
    GET_XR_PROC(xrBeginSession);
    GET_XR_PROC(xrEndSession);
    GET_XR_PROC(xrWaitFrame);
    GET_XR_PROC(xrBeginFrame);
    GET_XR_PROC(xrEndFrame);
    GET_XR_PROC(xrLocateViews);
    GET_XR_PROC(xrCreateReferenceSpace);
    GET_XR_PROC(xrDestroySpace);
    GET_XR_PROC(xrEnumerateViewConfigurationViews);
    GET_XR_PROC(xrEnumerateSwapchainFormats);
    GET_XR_PROC(xrCreateSwapchain);
    GET_XR_PROC(xrDestroySwapchain);
    GET_XR_PROC(xrEnumerateSwapchainImages);
    GET_XR_PROC(xrAcquireSwapchainImage);
    GET_XR_PROC(xrWaitSwapchainImage);
    GET_XR_PROC(xrReleaseSwapchainImage);
    GET_XR_PROC(xrPollEvent);
    GET_XR_PROC(xrGetD3D11GraphicsRequirementsKHR);

    GET_XR_PROC_OPT(xrStringToPath);
    GET_XR_PROC_OPT(xrCreateActionSet);
    GET_XR_PROC_OPT(xrDestroyActionSet);
    GET_XR_PROC_OPT(xrCreateAction);
    GET_XR_PROC_OPT(xrDestroyAction);
    GET_XR_PROC_OPT(xrSuggestInteractionProfileBindings);
    GET_XR_PROC_OPT(xrAttachSessionActionSets);
    GET_XR_PROC_OPT(xrCreateActionSpace);
    GET_XR_PROC_OPT(xrSyncActions);
    GET_XR_PROC_OPT(xrGetActionStateBoolean);
    GET_XR_PROC_OPT(xrGetActionStateFloat);
    GET_XR_PROC_OPT(xrGetActionStateVector2f);
    GET_XR_PROC_OPT(xrLocateSpace);
    GET_XR_PROC_OPT(xrApplyHapticFeedback);

    if (m_getSystemFailCount == 0) {
        LOG("OpenXR instance created successfully (%p)", m_instance);
    }
    return true;
}

bool OpenXRManager::CreateSession(ID3D11Device* device) {
    XrSystemGetInfo systemInfo{ XR_TYPE_SYSTEM_GET_INFO };
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;

    XrResult res = m_xrGetSystem(m_instance, &systemInfo, &m_systemId);
    if (XR_FAILED(res)) {
        if (m_getSystemFailCount == 0 || (m_getSystemFailCount % 10) == 0) {
            LOG("xrGetSystem returned %d (HMD not ready yet, attempt=%u)", res, m_getSystemFailCount + 1);
        }
        ++m_getSystemFailCount;
        return false;
    }
    m_getSystemFailCount = 0;

    XrSystemProperties sysProps{ XR_TYPE_SYSTEM_PROPERTIES };
    if (XR_SUCCEEDED(m_xrGetSystemProperties(m_instance, m_systemId, &sysProps))) {
        LOG("OpenXR System: %s (systemId=%llu)", sysProps.systemName, static_cast<unsigned long long>(m_systemId));
    }

    uint32_t viewCount = 0;
    m_xrEnumerateViewConfigurationViews(m_instance, m_systemId,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr);
    if (viewCount >= 2) {
        std::vector<XrViewConfigurationView> configs(viewCount, { XR_TYPE_VIEW_CONFIGURATION_VIEW });
        m_xrEnumerateViewConfigurationViews(m_instance, m_systemId,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, viewCount, &viewCount, configs.data());
        m_viewConfigs[0] = configs[0];
        m_viewConfigs[1] = configs[1];
        LOG("Recommended per-eye resolution: %ux%u",
            m_viewConfigs[0].recommendedImageRectWidth, m_viewConfigs[0].recommendedImageRectHeight);
    }

    XrGraphicsRequirementsD3D11KHR req{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    res = m_xrGetD3D11GraphicsRequirementsKHR(m_instance, m_systemId, &req);
    if (XR_FAILED(res)) {
        LOG("ERROR: xrGetD3D11GraphicsRequirementsKHR failed: %d", res);
        return false;
    }

    XrGraphicsBindingD3D11KHR binding{ XR_TYPE_GRAPHICS_BINDING_D3D11_KHR };
    binding.device = device;

    XrSessionCreateInfo sessionInfo{ XR_TYPE_SESSION_CREATE_INFO };
    sessionInfo.next = &binding;
    sessionInfo.systemId = m_systemId;

    res = m_xrCreateSession(m_instance, &sessionInfo, &m_session);
    if (XR_FAILED(res)) {
        LOG("ERROR: xrCreateSession failed: %d", res);
        return false;
    }

    XrReferenceSpaceCreateInfo spaceInfo{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    res = m_xrCreateReferenceSpace(m_session, &spaceInfo, &m_localSpace);
    if (XR_FAILED(res)) {
        LOG("ERROR: xrCreateReferenceSpace(LOCAL) failed: %d", res);
        return false;
    }

    XrReferenceSpaceCreateInfo viewSpaceInfo{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    viewSpaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    viewSpaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    if (XR_FAILED(m_xrCreateReferenceSpace(m_session, &viewSpaceInfo, &m_viewSpace))) {
        LOG("WARNING: xrCreateReferenceSpace(VIEW) unavailable; head-locked HUD disabled");
        m_viewSpace = XR_NULL_HANDLE;
    }

    uint32_t fmtCount = 0;
    m_xrEnumerateSwapchainFormats(m_session, 0, &fmtCount, nullptr);
    if (fmtCount > 0) {
        std::vector<int64_t> fmts(fmtCount);
        m_xrEnumerateSwapchainFormats(m_session, fmtCount, &fmtCount, fmts.data());
        const DXGI_FORMAT preferred[] = {
            DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
            DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
            DXGI_FORMAT_R8G8B8A8_UNORM,
            DXGI_FORMAT_B8G8R8A8_UNORM
        };
        bool picked = false;
        for (DXGI_FORMAT pref : preferred) {
            for (int64_t f : fmts) {
                if (static_cast<DXGI_FORMAT>(f) == pref) {
                    m_swapchainFormat = pref;
                    picked = true;
                    break;
                }
            }
            if (picked) break;
        }
        if (!picked) {
            m_swapchainFormat = static_cast<DXGI_FORMAT>(fmts[0]);
        }
        LOG("Selected OpenXR swapchain format: %d", static_cast<int>(m_swapchainFormat));
    }

    if (!InitActions()) {
        LOG("WARNING: OpenXR Actions initialization failed; VR controller support unavailable");
    }

    return true;
}

bool OpenXRManager::InitActions() {
    if (m_actionsInitialized) return true;
    if (!m_xrStringToPath || !m_xrCreateActionSet || !m_xrCreateAction ||
        !m_xrSuggestInteractionProfileBindings || !m_xrAttachSessionActionSets ||
        !m_xrCreateActionSpace || !m_xrSyncActions || !m_xrGetActionStateBoolean ||
        !m_xrGetActionStateFloat || !m_xrGetActionStateVector2f || !m_xrLocateSpace) {
        return false;
    }

    if (XR_FAILED(m_xrStringToPath(m_instance, "/user/hand/left", &m_handPaths[0])) ||
        XR_FAILED(m_xrStringToPath(m_instance, "/user/hand/right", &m_handPaths[1]))) {
        return false;
    }

    XrActionSetCreateInfo asInfo{ XR_TYPE_ACTION_SET_CREATE_INFO };
    strcpy_s(asInfo.actionSetName, "tm2_gameplay");
    strcpy_s(asInfo.localizedActionSetName, "Trackmania 2 VR Controls");
    asInfo.priority = 0;
    if (XR_FAILED(m_xrCreateActionSet(m_instance, &asInfo, &m_actionSet))) {
        DestroyActions();
        return false;
    }

    auto createAct = [&](const char* name, const char* locName, XrActionType type, uint32_t subCount, XrAction& outAct) -> bool {
        XrActionCreateInfo info{ XR_TYPE_ACTION_CREATE_INFO };
        strcpy_s(info.actionName, name);
        strcpy_s(info.localizedActionName, locName);
        info.actionType = type;
        info.countSubactionPaths = subCount;
        info.subactionPaths = (subCount > 0) ? m_handPaths : nullptr;
        return XR_SUCCEEDED(m_xrCreateAction(m_actionSet, &info, &outAct));
    };

    if (!createAct("aim_pose",   "Aim Pose",        XR_ACTION_TYPE_POSE_INPUT,        2, m_actAimPose) ||
        !createAct("grip_pose",  "Grip Pose",       XR_ACTION_TYPE_POSE_INPUT,        2, m_actGripPose) ||
        !createAct("trigger",    "Trigger",         XR_ACTION_TYPE_FLOAT_INPUT,       2, m_actTrigger) ||
        !createAct("grip",       "Grip",            XR_ACTION_TYPE_FLOAT_INPUT,       2, m_actGrip) ||
        !createAct("thumbstick", "Thumbstick",      XR_ACTION_TYPE_VECTOR2F_INPUT,    2, m_actThumbstick) ||
        !createAct("stick_clk",  "ThumbstickClick", XR_ACTION_TYPE_BOOLEAN_INPUT,     2, m_actThumbstickClick) ||
        !createAct("btn_a",      "Button A",        XR_ACTION_TYPE_BOOLEAN_INPUT,     0, m_actBtnA) ||
        !createAct("btn_b",      "Button B",        XR_ACTION_TYPE_BOOLEAN_INPUT,     0, m_actBtnB) ||
        !createAct("btn_x",      "Button X",        XR_ACTION_TYPE_BOOLEAN_INPUT,     0, m_actBtnX) ||
        !createAct("btn_y",      "Button Y",        XR_ACTION_TYPE_BOOLEAN_INPUT,     0, m_actBtnY) ||
        !createAct("btn_menu",   "Button Menu",     XR_ACTION_TYPE_BOOLEAN_INPUT,     0, m_actBtnMenu) ||
        !createAct("haptic",     "Haptics",         XR_ACTION_TYPE_VIBRATION_OUTPUT,  2, m_actHaptic)) {
        DestroyActions();
        return false;
    }

    auto toPath = [&](const char* str) -> XrPath {
        XrPath p = XR_NULL_PATH;
        if (XR_FAILED(m_xrStringToPath(m_instance, str, &p))) return XR_NULL_PATH;
        return p;
    };

    // Primary profile: Oculus Touch (Virtual Desktop / Pico 4 / Quest Touch emulation)
    {
        std::vector<XrActionSuggestedBinding> bindings;
        auto pushB = [&](XrAction act, const char* pathStr) {
            XrPath p = toPath(pathStr);
            if (act != XR_NULL_HANDLE && p != XR_NULL_PATH) {
                bindings.push_back({ act, p });
            }
        };

        pushB(m_actAimPose,         "/user/hand/left/input/aim/pose");
        pushB(m_actAimPose,         "/user/hand/right/input/aim/pose");
        pushB(m_actGripPose,        "/user/hand/left/input/grip/pose");
        pushB(m_actGripPose,        "/user/hand/right/input/grip/pose");
        pushB(m_actTrigger,         "/user/hand/left/input/trigger/value");
        pushB(m_actTrigger,         "/user/hand/right/input/trigger/value");
        pushB(m_actGrip,            "/user/hand/left/input/squeeze/value");
        pushB(m_actGrip,            "/user/hand/right/input/squeeze/value");
        pushB(m_actThumbstick,      "/user/hand/left/input/thumbstick");
        pushB(m_actThumbstick,      "/user/hand/right/input/thumbstick");
        pushB(m_actThumbstickClick, "/user/hand/left/input/thumbstick/click");
        pushB(m_actThumbstickClick, "/user/hand/right/input/thumbstick/click");
        pushB(m_actBtnA,            "/user/hand/right/input/a/click");
        pushB(m_actBtnB,            "/user/hand/right/input/b/click");
        pushB(m_actBtnX,            "/user/hand/left/input/x/click");
        pushB(m_actBtnY,            "/user/hand/left/input/y/click");
        pushB(m_actBtnMenu,         "/user/hand/left/input/menu/click");
        pushB(m_actHaptic,          "/user/hand/left/output/haptic");
        pushB(m_actHaptic,          "/user/hand/right/output/haptic");

        XrPath touchProfile = toPath("/interaction_profiles/oculus/touch_controller");
        if (touchProfile != XR_NULL_PATH && !bindings.empty()) {
            XrInteractionProfileSuggestedBinding sb{ XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
            sb.interactionProfile = touchProfile;
            sb.suggestedBindings = bindings.data();
            sb.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
            XrResult bRes = m_xrSuggestInteractionProfileBindings(m_instance, &sb);
            LOG("OpenXR Oculus Touch bindings suggested (%zu bindings, res=%d)", bindings.size(), bRes);
        }
    }

    // Fallback generic KHR simple controller bindings
    {
        std::vector<XrActionSuggestedBinding> bindings;
        auto pushB = [&](XrAction act, const char* pathStr) {
            XrPath p = toPath(pathStr);
            if (act != XR_NULL_HANDLE && p != XR_NULL_PATH) {
                bindings.push_back({ act, p });
            }
        };
        pushB(m_actAimPose,  "/user/hand/left/input/aim/pose");
        pushB(m_actAimPose,  "/user/hand/right/input/aim/pose");
        pushB(m_actGripPose, "/user/hand/left/input/grip/pose");
        pushB(m_actGripPose, "/user/hand/right/input/grip/pose");
        pushB(m_actTrigger,  "/user/hand/left/input/select/click");
        pushB(m_actTrigger, "/user/hand/right/input/select/click");
        pushB(m_actBtnMenu, "/user/hand/left/input/menu/click");
        pushB(m_actHaptic,  "/user/hand/left/output/haptic");
        pushB(m_actHaptic,  "/user/hand/right/output/haptic");

        XrPath simpleProfile = toPath("/interaction_profiles/khr/simple_controller");
        if (simpleProfile != XR_NULL_PATH && !bindings.empty()) {
            XrInteractionProfileSuggestedBinding sb{ XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
            sb.interactionProfile = simpleProfile;
            sb.suggestedBindings = bindings.data();
            sb.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
            m_xrSuggestInteractionProfileBindings(m_instance, &sb);
        }
    }

    XrSessionActionSetsAttachInfo attachInfo{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &m_actionSet;
    XrResult attRes = m_xrAttachSessionActionSets(m_session, &attachInfo);
    if (XR_FAILED(attRes)) {
        LOG("ERROR: xrAttachSessionActionSets failed: %d", attRes);
        DestroyActions();
        return false;
    }

    for (int h = 0; h < 2; ++h) {
        XrActionSpaceCreateInfo spInfo{ XR_TYPE_ACTION_SPACE_CREATE_INFO };
        spInfo.action = m_actAimPose;
        spInfo.subactionPath = m_handPaths[h];
        spInfo.poseInActionSpace.orientation.w = 1.0f;
        if (XR_FAILED(m_xrCreateActionSpace(m_session, &spInfo, &m_aimSpace[h]))) {
            LOG("WARNING: xrCreateActionSpace(aim) failed for hand %d", h);
            m_aimSpace[h] = XR_NULL_HANDLE;
        }

        XrActionSpaceCreateInfo gripSpInfo{ XR_TYPE_ACTION_SPACE_CREATE_INFO };
        gripSpInfo.action = m_actGripPose;
        gripSpInfo.subactionPath = m_handPaths[h];
        gripSpInfo.poseInActionSpace.orientation.w = 1.0f;
        if (XR_FAILED(m_xrCreateActionSpace(m_session, &gripSpInfo, &m_gripSpace[h]))) {
            LOG("WARNING: xrCreateActionSpace(grip) failed for hand %d", h);
            m_gripSpace[h] = XR_NULL_HANDLE;
        }
    }

    m_actionsInitialized = true;
    LOG("OpenXR controller actions & aim/grip spaces initialized successfully!");
    return true;
}

void OpenXRManager::DestroyActions() {
    ReleaseLaserMouseIfHeld();
    {
        std::lock_guard<std::mutex> lock(m_ctrlMutex);
        m_ctrlInput = {};
    }
    m_ctrlSyncedThisFrame = false;
    m_lastTrigL = 0.0f;
    m_lastTrigR = 0.0f;
    m_prevBtnL3 = false;
    m_prevBtnR3 = false;
    m_prevBtnY = false;
    m_handHadHit[0] = m_handHadHit[1] = false;
    m_handLastU[0] = m_handLastU[1] = 0.5f;
    m_handLastV[0] = m_handLastV[1] = 0.5f;
    m_handHitDist[0] = m_handHitDist[1] = 0.0f;
    m_ctrlVisuals[0] = {};
    m_ctrlVisuals[1] = {};
    m_handLastMoveMs[0] = m_handLastMoveMs[1] = 0;
    m_activeOffQuadSinceMs = 0;
    m_laserHitValid = false;
    m_hasPrevLaserUV = false;

    for (int h = 0; h < 2; ++h) {
        if (m_aimSpace[h] != XR_NULL_HANDLE && m_xrDestroySpace) {
            m_xrDestroySpace(m_aimSpace[h]);
            m_aimSpace[h] = XR_NULL_HANDLE;
        }
        if (m_gripSpace[h] != XR_NULL_HANDLE && m_xrDestroySpace) {
            m_xrDestroySpace(m_gripSpace[h]);
            m_gripSpace[h] = XR_NULL_HANDLE;
        }
    }

    auto destroyAct = [&](XrAction& a) {
        if (a != XR_NULL_HANDLE && m_xrDestroyAction) {
            m_xrDestroyAction(a);
            a = XR_NULL_HANDLE;
        }
    };
    destroyAct(m_actAimPose);
    destroyAct(m_actGripPose);
    destroyAct(m_actTrigger);
    destroyAct(m_actGrip);
    destroyAct(m_actThumbstick);
    destroyAct(m_actThumbstickClick);
    destroyAct(m_actBtnA);
    destroyAct(m_actBtnB);
    destroyAct(m_actBtnX);
    destroyAct(m_actBtnY);
    destroyAct(m_actBtnMenu);
    destroyAct(m_actHaptic);

    if (m_actionSet != XR_NULL_HANDLE && m_xrDestroyActionSet) {
        m_xrDestroyActionSet(m_actionSet);
        m_actionSet = XR_NULL_HANDLE;
    }

    m_handPaths[0] = XR_NULL_PATH;
    m_handPaths[1] = XR_NULL_PATH;
    m_actionsInitialized = false;
}

bool OpenXRManager::InitBlitResources() {
    if (m_vs) return true;

    auto compileShader = [](const char* src, const char* dbgName, const char* target, ID3DBlob** outBlob) -> bool {
        ID3DBlob* errBlob = nullptr;
        HRESULT hr = D3DCompile(src, strlen(src), dbgName, nullptr, nullptr,
                                "main", target, 0, 0, outBlob, &errBlob);
        if (FAILED(hr)) {
            LOG("ERROR: %s compile failed: %s", dbgName,
                errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
            if (errBlob) errBlob->Release();
            return false;
        }
        if (errBlob) errBlob->Release();
        return true;
    };

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* uiPsBlob = nullptr;
    ID3DBlob* compPsBlob = nullptr;

    if (!compileShader(g_blitVS, "TM2VR_BlitVS", "vs_5_0", &vsBlob)) return false;
    if (!compileShader(g_blitPS, "TM2VR_BlitPS", "ps_5_0", &psBlob)) {
        vsBlob->Release();
        return false;
    }
    if (!compileShader(g_uiBlitPS, "TM2VR_UIBlitPS", "ps_5_0", &uiPsBlob)) {
        vsBlob->Release();
        psBlob->Release();
        return false;
    }
    if (!compileShader(g_compositePS, "TM2VR_CompositePS", "ps_5_0", &compPsBlob)) {
        vsBlob->Release();
        psBlob->Release();
        uiPsBlob->Release();
        return false;
    }

    HRESULT hr = m_d3d11Device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vs);
    vsBlob->Release();
    if (FAILED(hr)) {
        psBlob->Release(); uiPsBlob->Release(); compPsBlob->Release();
        return false;
    }

    hr = m_d3d11Device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_ps);
    psBlob->Release();
    if (FAILED(hr)) {
        uiPsBlob->Release(); compPsBlob->Release();
        ReleaseBlitResources();
        return false;
    }

    hr = m_d3d11Device->CreatePixelShader(uiPsBlob->GetBufferPointer(), uiPsBlob->GetBufferSize(), nullptr, &m_psUiBlit);
    uiPsBlob->Release();
    if (FAILED(hr)) {
        compPsBlob->Release();
        ReleaseBlitResources();
        return false;
    }

    hr = m_d3d11Device->CreatePixelShader(compPsBlob->GetBufferPointer(), compPsBlob->GetBufferSize(), nullptr, &m_psComposite);
    compPsBlob->Release();
    if (FAILED(hr)) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_d3d11Device->CreateSamplerState(&sampDesc, &m_sampler))) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_RASTERIZER_DESC rsDesc{};
    rsDesc.FillMode = D3D11_FILL_SOLID;
    rsDesc.CullMode = D3D11_CULL_NONE;
    rsDesc.ScissorEnable = FALSE;
    rsDesc.DepthClipEnable = FALSE;
    if (FAILED(m_d3d11Device->CreateRasterizerState(&rsDesc, &m_rsState))) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC dsDesc{};
    dsDesc.DepthEnable = FALSE;
    dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsDesc.StencilEnable = FALSE;
    if (FAILED(m_d3d11Device->CreateDepthStencilState(&dsDesc, &m_dsState))) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = FALSE;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_d3d11Device->CreateBlendState(&blendDesc, &m_blendState))) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(BlitParams);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_d3d11Device->CreateBuffer(&cbDesc, nullptr, &m_cbParams))) {
        ReleaseBlitResources();
        return false;
    }

    D3D11_BUFFER_DESC cbUiDesc{};
    cbUiDesc.ByteWidth = sizeof(UIBlitParams);
    cbUiDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbUiDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbUiDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_d3d11Device->CreateBuffer(&cbUiDesc, nullptr, &m_cbUiParams))) {
        ReleaseBlitResources();
        return false;
    }

    if (!m_ctrlRenderer.Initialize(m_d3d11Device, m_d3d11Context)) {
        LOG("WARNING: VRControllerRenderer initialization failed; menu 3D controllers disabled");
    }

    LOG("D3D11 blit & 2-layer UI composite shader pipeline initialized");
    return true;
}

void OpenXRManager::ReleaseCopyTexture() {
    if (m_copySRV) { m_copySRV->Release(); m_copySRV = nullptr; }
    if (m_copyTex) { m_copyTex->Release(); m_copyTex = nullptr; }
    m_copyW = 0;
    m_copyH = 0;
    m_copySrcFmt = DXGI_FORMAT_UNKNOWN;
    m_copySrvFmt = DXGI_FORMAT_UNKNOWN;
}

void OpenXRManager::ReleaseOverlayTextures() {
    if (m_uiMirrorSRV) { m_uiMirrorSRV->Release(); m_uiMirrorSRV = nullptr; }
    if (m_uiCleanSRV) { m_uiCleanSRV->Release(); m_uiCleanSRV = nullptr; }
    if (m_uiCleanTex) { m_uiCleanTex->Release(); m_uiCleanTex = nullptr; }
    if (m_worldMirrorSRV) { m_worldMirrorSRV->Release(); m_worldMirrorSRV = nullptr; }
    if (m_worldCleanSRV) { m_worldCleanSRV->Release(); m_worldCleanSRV = nullptr; }
    if (m_worldCleanTex) { m_worldCleanTex->Release(); m_worldCleanTex = nullptr; }
    m_ovW = 0;
    m_ovH = 0;
    m_ovBbFmt = DXGI_FORMAT_UNKNOWN;
    m_ovXrSrvFmt = DXGI_FORMAT_UNKNOWN;
    m_ovMirrorSrvFmt = DXGI_FORMAT_UNKNOWN;
    m_uiCapturedThisFrame.store(false, std::memory_order_relaxed);
}

void OpenXRManager::ReleaseUIBlendCache() {
    std::lock_guard<std::mutex> lock(m_blendCacheMutex);
    for (auto& kv : m_uiBlendCache) {
        if (kv.second) kv.second->Release();
    }
    m_uiBlendCache.clear();
}

void OpenXRManager::ReleaseBlitResources() {
    m_ctrlRenderer.Shutdown();
    ReleaseCopyTexture();
    ReleaseOverlayTextures();
    ReleaseUIBlendCache();
    if (m_cbUiParams) { m_cbUiParams->Release(); m_cbUiParams = nullptr; }
    if (m_cbParams) { m_cbParams->Release(); m_cbParams = nullptr; }
    if (m_blendState) { m_blendState->Release(); m_blendState = nullptr; }
    if (m_dsState) { m_dsState->Release(); m_dsState = nullptr; }
    if (m_rsState) { m_rsState->Release(); m_rsState = nullptr; }
    if (m_sampler) { m_sampler->Release(); m_sampler = nullptr; }
    if (m_psComposite) { m_psComposite->Release(); m_psComposite = nullptr; }
    if (m_psUiBlit) { m_psUiBlit->Release(); m_psUiBlit = nullptr; }
    if (m_ps) { m_ps->Release(); m_ps = nullptr; }
    if (m_vs) { m_vs->Release(); m_vs = nullptr; }
}

bool OpenXRManager::EnsureCopyTexture(const D3D11_TEXTURE2D_DESC& bbDesc) {
    DXGI_FORMAT targetSrvFmt = ChooseSrvFormat(bbDesc.Format, m_swapchainFormat);
    if (m_copyTex && m_copySRV &&
        m_copyW == bbDesc.Width && m_copyH == bbDesc.Height &&
        m_copySrcFmt == bbDesc.Format && m_copySrvFmt == targetSrvFmt) {
        return true;
    }

    ReleaseCopyTexture();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = bbDesc.Width;
    desc.Height = bbDesc.Height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = ToTypeless8Bit(bbDesc.Format);
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = m_d3d11Device->CreateTexture2D(&desc, nullptr, &m_copyTex);
    if (FAILED(hr)) {
        LOG("ERROR: CreateTexture2D for copyTex failed (hr=0x%08X, fmt=%d)", hr, desc.Format);
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = targetSrvFmt;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    srvDesc.Texture2D.MostDetailedMip = 0;

    hr = m_d3d11Device->CreateShaderResourceView(m_copyTex, &srvDesc, &m_copySRV);
    if (FAILED(hr)) {
        LOG("ERROR: CreateShaderResourceView failed (hr=0x%08X, srvFmt=%d)", hr, targetSrvFmt);
        ReleaseCopyTexture();
        return false;
    }

    m_copyW = bbDesc.Width;
    m_copyH = bbDesc.Height;
    m_copySrcFmt = bbDesc.Format;
    m_copySrvFmt = targetSrvFmt;
    LOG("Copy texture ready: %ux%u (bbFmt=%d, texFmt=%d, srvFmt=%d, msaa=%u)",
        m_copyW, m_copyH, bbDesc.Format, desc.Format, targetSrvFmt, bbDesc.SampleDesc.Count);
    return true;
}

bool OpenXRManager::EnsureOverlayTextures(const D3D11_TEXTURE2D_DESC& bbDesc, DXGI_FORMAT rtvFmt) {
    DXGI_FORMAT effectiveRtvFmt = (rtvFmt != DXGI_FORMAT_UNKNOWN) ? rtvFmt : bbDesc.Format;
    DXGI_FORMAT xrSrvFmt = ChooseSrvFormat(bbDesc.Format, m_swapchainFormat);
    DXGI_FORMAT mirrorSrvFmt = ChooseSrvFormat(bbDesc.Format, effectiveRtvFmt);

    if (m_worldCleanTex && m_worldCleanSRV && m_worldMirrorSRV &&
        m_uiCleanTex && m_uiCleanSRV && m_uiMirrorSRV &&
        m_ovW == bbDesc.Width && m_ovH == bbDesc.Height &&
        m_ovBbFmt == bbDesc.Format && m_ovXrSrvFmt == xrSrvFmt && m_ovMirrorSrvFmt == mirrorSrvFmt) {
        return true;
    }

    ReleaseOverlayTextures();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = bbDesc.Width;
    desc.Height = bbDesc.Height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = ToTypeless8Bit(bbDesc.Format);
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(m_d3d11Device->CreateTexture2D(&desc, nullptr, &m_worldCleanTex)) ||
        FAILED(m_d3d11Device->CreateTexture2D(&desc, nullptr, &m_uiCleanTex))) {
        LOG("ERROR: Failed to create overlay separation textures (%ux%u fmt=%d)", bbDesc.Width, bbDesc.Height, desc.Format);
        ReleaseOverlayTextures();
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = xrSrvFmt;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    srvDesc.Texture2D.MostDetailedMip = 0;

    if (FAILED(m_d3d11Device->CreateShaderResourceView(m_worldCleanTex, &srvDesc, &m_worldCleanSRV)) ||
        FAILED(m_d3d11Device->CreateShaderResourceView(m_uiCleanTex, &srvDesc, &m_uiCleanSRV))) {
        LOG("ERROR: Failed to create XR overlay SRVs (fmt=%d)", xrSrvFmt);
        ReleaseOverlayTextures();
        return false;
    }

    if (mirrorSrvFmt == xrSrvFmt) {
        m_worldMirrorSRV = m_worldCleanSRV;
        m_worldMirrorSRV->AddRef();
        m_uiMirrorSRV = m_uiCleanSRV;
        m_uiMirrorSRV->AddRef();
    } else {
        srvDesc.Format = mirrorSrvFmt;
        if (FAILED(m_d3d11Device->CreateShaderResourceView(m_worldCleanTex, &srvDesc, &m_worldMirrorSRV)) ||
            FAILED(m_d3d11Device->CreateShaderResourceView(m_uiCleanTex, &srvDesc, &m_uiMirrorSRV))) {
            LOG("ERROR: Failed to create mirror overlay SRVs (fmt=%d)", mirrorSrvFmt);
            ReleaseOverlayTextures();
            return false;
        }
    }

    m_ovW = bbDesc.Width;
    m_ovH = bbDesc.Height;
    m_ovBbFmt = bbDesc.Format;
    m_ovXrSrvFmt = xrSrvFmt;
    m_ovMirrorSrvFmt = mirrorSrvFmt;
    LOG("UI separation textures ready: %ux%u (bbFmt=%d, xrSrvFmt=%d, mirrorSrvFmt=%d)",
        m_ovW, m_ovH, bbDesc.Format, xrSrvFmt, mirrorSrvFmt);
    return true;
}

ID3D11BlendState* OpenXRManager::GetUIBlendState(ID3D11BlendState* orig) {
    if (!m_d3d11Device || !t_captureCtx) return nullptr;

    ID3D11RenderTargetView* curRTV = nullptr;
    t_captureCtx->OMGetRenderTargets(1, &curRTV, nullptr);
    if (curRTV) curRTV->Release();
    if (curRTV != nullptr && curRTV != t_capturedGameRTV) {
        return nullptr;
    }

    D3D11_BLEND_DESC origDesc{};
    if (orig) {
        orig->GetDesc(&origDesc);
    } else {
        origDesc.AlphaToCoverageEnable = FALSE;
        origDesc.IndependentBlendEnable = FALSE;
        origDesc.RenderTarget[0].BlendEnable = FALSE;
        origDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        origDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
        origDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        origDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        origDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        origDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        origDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    }

    D3D11_BLEND_DESC uiDesc = BuildTransmittanceUIBlendDesc(origDesc);

    std::lock_guard<std::mutex> lock(m_blendCacheMutex);
    for (const auto& entry : m_uiBlendCache) {
        if (memcmp(&entry.first, &uiDesc, sizeof(D3D11_BLEND_DESC)) == 0) {
            return entry.second;
        }
    }

    ID3D11BlendState* created = nullptr;
    if (FAILED(m_d3d11Device->CreateBlendState(&uiDesc, &created)) || !created) {
        return nullptr;
    }
    m_uiBlendCache.push_back({ uiDesc, created });
    return created;
}

bool OpenXRManager::BeginUIOverlayCapture(UIOverlayCaptureState& outState) {
    outState = {};
    if (!m_d3d11Context || !m_d3d11Device) return false;

    IDXGISwapChain* sc = m_gameSwapChain.load(std::memory_order_acquire);
    if (!sc) return false;

    ID3D11RenderTargetView* gameRTV = nullptr;
    m_d3d11Context->OMGetRenderTargets(1, &gameRTV, nullptr);
    if (!gameRTV) return false;

    ID3D11Resource* rtRes = nullptr;
    gameRTV->GetResource(&rtRes);
    ID3D11Texture2D* rtTex = nullptr;
    if (rtRes) {
        rtRes->QueryInterface(IID_PPV_ARGS(&rtTex));
        rtRes->Release();
    }

    ID3D11Texture2D* bbTex = nullptr;
    if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&bbTex))) || !bbTex || rtTex != bbTex) {
        if (bbTex) bbTex->Release();
        if (rtTex) rtTex->Release();
        gameRTV->Release();
        return false;
    }
    rtTex->Release();

    D3D11_TEXTURE2D_DESC bbDesc{};
    bbTex->GetDesc(&bbDesc);
    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    gameRTV->GetDesc(&rtvDesc);

    if (!EnsureOverlayTextures(bbDesc, rtvDesc.Format)) {
        bbTex->Release();
        gameRTV->Release();
        return false;
    }

    if (!m_uiCapturedThisFrame.load(std::memory_order_acquire)) {
        if (bbDesc.SampleDesc.Count > 1) {
            m_d3d11Context->ResolveSubresource(m_worldCleanTex, 0, bbTex, 0, bbDesc.Format);
        } else {
            m_d3d11Context->CopyResource(m_worldCleanTex, bbTex);
        }
        const float clearUi[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        m_d3d11Context->ClearRenderTargetView(gameRTV, clearUi);
    } else {
        if (bbDesc.SampleDesc.Count > 1) {
            BlitSRVToRTV(gameRTV, m_uiMirrorSRV, bbDesc.Width, bbDesc.Height);
        } else {
            m_d3d11Context->CopyResource(bbTex, m_uiCleanTex);
        }
    }

    m_d3d11Context->OMGetBlendState(&outState.prevBlend, outState.prevFactor, &outState.prevMask);
    outState.gameRTV = gameRTV;
    outState.gameBB = bbTex;

    t_capturingUI = true;
    t_captureCtx = m_d3d11Context;
    t_capturedGameRTV = gameRTV;

    ID3D11BlendState* initState = GetUIBlendState(outState.prevBlend);
    if (initState) {
        D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, initState, outState.prevFactor, outState.prevMask);
    }

    return true;
}

void OpenXRManager::EndUIOverlayCapture(UIOverlayCaptureState& state) {
    t_capturingUI = false;
    t_captureCtx = nullptr;
    t_capturedGameRTV = nullptr;

    if (m_d3d11Context) {
        D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, state.prevBlend, state.prevFactor, state.prevMask);
    }
    if (state.prevBlend) {
        state.prevBlend->Release();
        state.prevBlend = nullptr;
    }

    if (m_d3d11Context && state.gameBB && state.gameRTV && m_uiCleanTex) {
        D3D11_TEXTURE2D_DESC bbDesc{};
        state.gameBB->GetDesc(&bbDesc);
        if (bbDesc.SampleDesc.Count > 1) {
            m_d3d11Context->ResolveSubresource(m_uiCleanTex, 0, state.gameBB, 0, bbDesc.Format);
        } else {
            m_d3d11Context->CopyResource(m_uiCleanTex, state.gameBB);
        }

        m_uiCapturedThisFrame.store(true, std::memory_order_release);
        if (!m_loggedFirstUICapture.exchange(true, std::memory_order_relaxed)) {
            LOG("First separated 3D World + transparent UI frame captured!");
        }

        CompositeWorldAndUIToRTV(state.gameRTV, bbDesc.Width, bbDesc.Height);
    }

    if (state.gameBB) {
        state.gameBB->Release();
        state.gameBB = nullptr;
    }
    if (state.gameRTV) {
        state.gameRTV->Release();
        state.gameRTV = nullptr;
    }
}

void OpenXRManager::CompositeWorldAndUIToRTV(ID3D11RenderTargetView* targetRTV, uint32_t width, uint32_t height) {
    if (!m_d3d11Context || !targetRTV || !m_psComposite || !m_worldMirrorSRV || !m_uiMirrorSRV) return;

    D3D11StateBackup guard(m_d3d11Context);

    m_d3d11Context->OMSetRenderTargets(1, &targetRTV, nullptr);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_d3d11Context->RSSetViewports(1, &vp);
    m_d3d11Context->RSSetState(m_rsState);

    const float bf[4] = { 0, 0, 0, 0 };
    D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, m_blendState, bf, 0xFFFFFFFFu);
    m_d3d11Context->OMSetDepthStencilState(m_dsState, 0);

    m_d3d11Context->IASetInputLayout(nullptr);
    m_d3d11Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_d3d11Context->VSSetShader(m_vs, nullptr, 0);
    m_d3d11Context->PSSetShader(m_psComposite, nullptr, 0);
    m_d3d11Context->GSSetShader(nullptr, nullptr, 0);
    m_d3d11Context->HSSetShader(nullptr, nullptr, 0);
    m_d3d11Context->DSSetShader(nullptr, nullptr, 0);

    ID3D11ShaderResourceView* srvs[2] = { m_worldMirrorSRV, m_uiMirrorSRV };
    m_d3d11Context->PSSetShaderResources(0, 2, srvs);
    m_d3d11Context->PSSetSamplers(0, 1, &m_sampler);

    m_d3d11Context->Draw(3, 0);
}

void OpenXRManager::BlitSRVToRTV(ID3D11RenderTargetView* targetRTV, ID3D11ShaderResourceView* srcSRV,
                                 uint32_t width, uint32_t height) {
    if (!m_d3d11Context || !targetRTV || !srcSRV || !m_ps) return;

    D3D11StateBackup guard(m_d3d11Context);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_d3d11Context->Map(m_cbParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* p = static_cast<BlitParams*>(mapped.pData);
        p->uMin = 0.0f;
        p->vMin = 0.0f;
        p->uSize = 1.0f;
        p->vSize = 1.0f;
        m_d3d11Context->Unmap(m_cbParams, 0);
    }

    m_d3d11Context->OMSetRenderTargets(1, &targetRTV, nullptr);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_d3d11Context->RSSetViewports(1, &vp);
    m_d3d11Context->RSSetState(m_rsState);

    const float bf[4] = { 0, 0, 0, 0 };
    D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, m_blendState, bf, 0xFFFFFFFFu);
    m_d3d11Context->OMSetDepthStencilState(m_dsState, 0);

    m_d3d11Context->IASetInputLayout(nullptr);
    m_d3d11Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_d3d11Context->VSSetShader(m_vs, nullptr, 0);
    m_d3d11Context->PSSetShader(m_ps, nullptr, 0);
    m_d3d11Context->GSSetShader(nullptr, nullptr, 0);
    m_d3d11Context->HSSetShader(nullptr, nullptr, 0);
    m_d3d11Context->DSSetShader(nullptr, nullptr, 0);

    m_d3d11Context->PSSetShaderResources(0, 1, &srcSRV);
    m_d3d11Context->PSSetSamplers(0, 1, &m_sampler);
    m_d3d11Context->PSSetConstantBuffers(0, 1, &m_cbParams);

    m_d3d11Context->Draw(3, 0);
}

void OpenXRManager::DestroySwapchain(OpenXRSwapchain& sc) {
    for (auto* rtv : sc.rtvs) {
        if (rtv) rtv->Release();
    }
    sc.rtvs.clear();
    sc.images.clear();
    if (sc.handle != XR_NULL_HANDLE && m_xrDestroySwapchain) {
        m_xrDestroySwapchain(sc.handle);
        sc.handle = XR_NULL_HANDLE;
    }
    sc.width = 0;
    sc.height = 0;
    sc.format = DXGI_FORMAT_UNKNOWN;
}

void OpenXRManager::DestroyAllSwapchains() {
    DestroySwapchain(m_eyeSwapchains[0]);
    DestroySwapchain(m_eyeSwapchains[1]);
    DestroySwapchain(m_ctrlEyeSwapchains[0]);
    DestroySwapchain(m_ctrlEyeSwapchains[1]);
    DestroySwapchain(m_quadSwapchain);
}

bool OpenXRManager::EnsureSwapchain(OpenXRSwapchain& sc, uint32_t width, uint32_t height, DXGI_FORMAT format) {
    if (sc.handle != XR_NULL_HANDLE && sc.width == width && sc.height == height && sc.format == format) {
        return true;
    }

    DestroySwapchain(sc);

    XrSwapchainCreateInfo info{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    info.format = format;
    info.sampleCount = 1;
    info.width = width;
    info.height = height;
    info.faceCount = 1;
    info.arraySize = 1;
    info.mipCount = 1;

    XrResult res = m_xrCreateSwapchain(m_session, &info, &sc.handle);
    if (XR_FAILED(res)) {
        LOG("ERROR: xrCreateSwapchain (%ux%u fmt=%d) failed: %d", width, height, format, res);
        return false;
    }

    uint32_t count = 0;
    m_xrEnumerateSwapchainImages(sc.handle, 0, &count, nullptr);
    sc.images.resize(count, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
    m_xrEnumerateSwapchainImages(sc.handle, count, &count,
                                 reinterpret_cast<XrSwapchainImageBaseHeader*>(sc.images.data()));

    sc.rtvs.resize(count, nullptr);
    for (uint32_t i = 0; i < count; ++i) {
        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = format;
        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        HRESULT hr = m_d3d11Device->CreateRenderTargetView(sc.images[i].texture, &rtvDesc, &sc.rtvs[i]);
        if (FAILED(hr)) {
            LOG("ERROR: CreateRenderTargetView failed for swapchain image %u (hr=0x%08X)", i, hr);
            DestroySwapchain(sc);
            return false;
        }
    }

    sc.width = width;
    sc.height = height;
    sc.format = format;
    LOG("Swapchain created: %ux%u fmt=%d (%u images)", width, height, format, count);
    return true;
}

bool OpenXRManager::BlitSRVToSwapchain(OpenXRSwapchain& sc, ID3D11ShaderResourceView* srcSRV,
                                       float uMin, float vMin, float uSize, float vSize) {
    if (!srcSRV) return false;

    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(m_xrAcquireSwapchainImage(sc.handle, &acquireInfo, &imageIndex))) {
        return false;
    }

    XrSwapchainImageWaitInfo waitImageInfo{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    waitImageInfo.timeout = XR_INFINITE_DURATION;
    if (XR_FAILED(m_xrWaitSwapchainImage(sc.handle, &waitImageInfo))) {
        XrSwapchainImageReleaseInfo relInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        m_xrReleaseSwapchainImage(sc.handle, &relInfo);
        return false;
    }

    {
        D3D11StateBackup guard(m_d3d11Context);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_d3d11Context->Map(m_cbParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* p = static_cast<BlitParams*>(mapped.pData);
            p->uMin = uMin;
            p->vMin = vMin;
            p->uSize = uSize;
            p->vSize = vSize;
            m_d3d11Context->Unmap(m_cbParams, 0);
        }

        ID3D11RenderTargetView* rtv = sc.rtvs[imageIndex];
        m_d3d11Context->OMSetRenderTargets(1, &rtv, nullptr);

        D3D11_VIEWPORT vp{};
        vp.TopLeftX = 0.0f;
        vp.TopLeftY = 0.0f;
        vp.Width = static_cast<float>(sc.width);
        vp.Height = static_cast<float>(sc.height);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        m_d3d11Context->RSSetViewports(1, &vp);
        m_d3d11Context->RSSetState(m_rsState);

        const float bf[4] = { 0, 0, 0, 0 };
        D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, m_blendState, bf, 0xFFFFFFFFu);
        m_d3d11Context->OMSetDepthStencilState(m_dsState, 0);

        m_d3d11Context->IASetInputLayout(nullptr);
        m_d3d11Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_d3d11Context->VSSetShader(m_vs, nullptr, 0);
        m_d3d11Context->PSSetShader(m_ps, nullptr, 0);
        m_d3d11Context->GSSetShader(nullptr, nullptr, 0);
        m_d3d11Context->HSSetShader(nullptr, nullptr, 0);
        m_d3d11Context->DSSetShader(nullptr, nullptr, 0);

        m_d3d11Context->PSSetShaderResources(0, 1, &srcSRV);
        m_d3d11Context->PSSetSamplers(0, 1, &m_sampler);
        m_d3d11Context->PSSetConstantBuffers(0, 1, &m_cbParams);

        m_d3d11Context->Draw(3, 0);
    }

    XrSwapchainImageReleaseInfo releaseInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    m_xrReleaseSwapchainImage(sc.handle, &releaseInfo);
    return true;
}

bool OpenXRManager::BlitToSwapchain(OpenXRSwapchain& sc, ID3D11Texture2D* gameBackBuffer,
                                    float uMin, float vMin, float uSize, float vSize) {
    D3D11_TEXTURE2D_DESC bbDesc{};
    gameBackBuffer->GetDesc(&bbDesc);
    if (!EnsureCopyTexture(bbDesc)) return false;

    if (bbDesc.SampleDesc.Count > 1) {
        m_d3d11Context->ResolveSubresource(m_copyTex, 0, gameBackBuffer, 0, bbDesc.Format);
    } else {
        m_d3d11Context->CopyResource(m_copyTex, gameBackBuffer);
    }

    return BlitSRVToSwapchain(sc, m_copySRV, uMin, vMin, uSize, vSize);
}

bool OpenXRManager::BlitUIQuadToSwapchain(OpenXRSwapchain& sc, ID3D11ShaderResourceView* uiSRV,
                                          uint32_t texW, uint32_t texH,
                                          float cursorU, float cursorV, bool cursorVisible,
                                          bool isOpaqueMode, bool isLaser) {
    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(m_xrAcquireSwapchainImage(sc.handle, &acquireInfo, &imageIndex))) {
        return false;
    }

    XrSwapchainImageWaitInfo waitImageInfo{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    waitImageInfo.timeout = XR_INFINITE_DURATION;
    if (XR_FAILED(m_xrWaitSwapchainImage(sc.handle, &waitImageInfo))) {
        XrSwapchainImageReleaseInfo relInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        m_xrReleaseSwapchainImage(sc.handle, &relInfo);
        return false;
    }

    {
        D3D11StateBackup guard(m_d3d11Context);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_d3d11Context->Map(m_cbUiParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* p = static_cast<UIBlitParams*>(mapped.pData);
            p->uMin = 0.0f;
            p->vMin = 0.0f;
            p->uSize = 1.0f;
            p->vSize = 1.0f;
            p->cursorU = cursorU;
            p->cursorV = cursorV;
            p->cursorVisible = cursorVisible ? 1.0f : 0.0f;
            p->isOpaqueMode = isOpaqueMode ? 1.0f : 0.0f;
            p->texW = static_cast<float>(texW > 0 ? texW : sc.width);
            p->texH = static_cast<float>(texH > 0 ? texH : sc.height);
            p->hasUiTex = (uiSRV != nullptr) ? 1.0f : 0.0f;
            p->isLaserPointer = isLaser ? 1.0f : 0.0f;
            m_d3d11Context->Unmap(m_cbUiParams, 0);
        }

        ID3D11RenderTargetView* rtv = sc.rtvs[imageIndex];
        m_d3d11Context->OMSetRenderTargets(1, &rtv, nullptr);

        D3D11_VIEWPORT vp{};
        vp.TopLeftX = 0.0f;
        vp.TopLeftY = 0.0f;
        vp.Width = static_cast<float>(sc.width);
        vp.Height = static_cast<float>(sc.height);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        m_d3d11Context->RSSetViewports(1, &vp);
        m_d3d11Context->RSSetState(m_rsState);

        const float bf[4] = { 0, 0, 0, 0 };
        D3D11Hook::CallOriginalOMSetBlendState(m_d3d11Context, m_blendState, bf, 0xFFFFFFFFu);
        m_d3d11Context->OMSetDepthStencilState(m_dsState, 0);

        m_d3d11Context->IASetInputLayout(nullptr);
        m_d3d11Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_d3d11Context->VSSetShader(m_vs, nullptr, 0);
        m_d3d11Context->PSSetShader(m_psUiBlit, nullptr, 0);
        m_d3d11Context->GSSetShader(nullptr, nullptr, 0);
        m_d3d11Context->HSSetShader(nullptr, nullptr, 0);
        m_d3d11Context->DSSetShader(nullptr, nullptr, 0);

        ID3D11ShaderResourceView* srvs[1] = { uiSRV };
        m_d3d11Context->PSSetShaderResources(0, 1, srvs);
        m_d3d11Context->PSSetSamplers(0, 1, &m_sampler);
        m_d3d11Context->PSSetConstantBuffers(0, 1, &m_cbUiParams);

        m_d3d11Context->Draw(3, 0);
    }

    XrSwapchainImageReleaseInfo releaseInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    m_xrReleaseSwapchainImage(sc.handle, &releaseInfo);
    return true;
}

bool OpenXRManager::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (m_initialized.load()) return true;
    if (!device || !context) return false;

    m_d3d11Device = device;
    m_d3d11Context = context;

    if (!LoadOpenXRRuntime()) return false;
    if (!CreateInstance()) {
        ResetOpenXRResources(false);
        return false;
    }
    if (!CreateSession(device)) {
        ResetOpenXRResources(false);
        return false;
    }
    if (!InitBlitResources()) {
        ResetOpenXRResources(false);
        return false;
    }

    m_initialized.store(true, std::memory_order_release);
    LOG("OpenXRManager initialized successfully!");
    return true;
}

void OpenXRManager::OnResizeBuffers() {
    ReleaseCopyTexture();
    ReleaseOverlayTextures();
    m_borderlessApplied = false;
    m_borderlessRecheckFrames = 120;
}

void OpenXRManager::ResetOpenXRResources(bool unloadRuntime) {
    m_stereoOverrideActive.store(false);
    if (m_frameActive && m_session != XR_NULL_HANDLE && m_xrEndFrame) {
        EndXRFrameEmpty();
    }

    DestroyActions();
    DestroyAllSwapchains();
    ReleaseBlitResources();

    if (m_viewSpace != XR_NULL_HANDLE && m_xrDestroySpace) {
        m_xrDestroySpace(m_viewSpace);
        m_viewSpace = XR_NULL_HANDLE;
    }
    if (m_localSpace != XR_NULL_HANDLE && m_xrDestroySpace) {
        m_xrDestroySpace(m_localSpace);
        m_localSpace = XR_NULL_HANDLE;
    }
    if (m_session != XR_NULL_HANDLE && m_xrDestroySession) {
        m_xrDestroySession(m_session);
        m_session = XR_NULL_HANDLE;
    }
    if (m_instance != XR_NULL_HANDLE && m_xrDestroyInstance) {
        m_xrDestroyInstance(m_instance);
        m_instance = XR_NULL_HANDLE;
    }
    m_systemId = XR_NULL_SYSTEM_ID;

    if (unloadRuntime) {
        if (m_runtimeModule) {
            FreeLibrary(m_runtimeModule);
            m_runtimeModule = nullptr;
        }
        m_pfnGetInstanceProcAddr = nullptr;
        m_getSystemFailCount = 0;
    }

    m_initialized.store(false, std::memory_order_release);
    m_sessionRunning.store(false, std::memory_order_release);
    m_sessionState = XR_SESSION_STATE_UNKNOWN;
    m_frameActive = false;
    m_aerCaptured[0] = m_aerCaptured[1] = false;
    m_aerStaleCount = 0;
    m_aerHadUI = false;
    m_worldRenderedThisFrame.store(false, std::memory_order_relaxed);
    m_uiCapturedThisFrame.store(false, std::memory_order_relaxed);
    m_loggedFirstUICapture.store(false, std::memory_order_relaxed);
    m_noWorldFrameCount = 0;
    m_endFrameFailCount = 0;
    m_lastLoggedVrMode = -1;
    m_quadAnchorInitialized = false;
    m_quadAnchorPose = { {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -2.2f} };
    m_hasLastCursorPt = false;
    m_blockedFullscreen.store(false, std::memory_order_relaxed);
    m_borderlessApplied = false;
    m_borderlessRecheckFrames = 120;
    m_loggedFullscreenExitAttempt = false;
    m_loggedFirstLaserHit = false;
    m_loggedFocusWarning = false;
    m_loggedWindowClientRect = false;
    m_modePollCounter = 0;
    m_prevInRaceForProfile = false;
    m_prevHapticActive[0] = m_prevHapticActive[1] = false;
    m_pulseEndMs[0] = m_pulseEndMs[1] = 0;
    m_pulseAmp[0] = m_pulseAmp[1] = 0.0f;

    {
        std::lock_guard<std::mutex> lock(m_vibMutex);
        m_gameVibLeft = 0.0f;
        m_gameVibRight = 0.0f;
        m_lastGameVibMs = 0;
    }

    {
        std::lock_guard<std::mutex> lock(m_poseMutex);
        m_hasValidPose = false;
        m_hasRecentered = false;
        m_targetEye = 0;
        m_appliedEye = 0xFFFFFFFFu;
        m_menuFrustumValid = false;
        m_loggedMenuFrustum = false;
        m_lastLoggedMenuSpanX = 0.0f;
        m_lastLoggedMenuSpanY = 0.0f;
        m_lastLoggedMenuMidX = 0.0f;
        m_lastLoggedMenuMidY = 0.0f;
    }
}

void OpenXRManager::Shutdown() {
    ResetOpenXRResources(true);
    LOG("OpenXRManager shut down.");
}

bool OpenXRManager::GetEyeRenderData(uint32_t& outEyeIdx, XrPosef& outPose, XrFovf& outFov,
                                     XrVector3f& outHeadPos, XrVector3f& outRecenterPos, float& outRecenterYaw) {
    std::lock_guard<std::mutex> lock(m_poseMutex);
    if (!m_hasValidPose) return false;
    outEyeIdx = (m_targetEye <= 1) ? m_targetEye : 0;
    outPose = m_latchedViews[outEyeIdx].pose;
    outFov = m_latchedViews[outEyeIdx].fov;
    outHeadPos = m_headPos;
    outRecenterPos = m_recenterPos;
    outRecenterYaw = m_recenterYaw;
    return true;
}

void OpenXRManager::NotifyEyeRendered(uint32_t eyeIdx) {
    std::lock_guard<std::mutex> lock(m_poseMutex);
    m_appliedEye = eyeIdx;
}

void OpenXRManager::UpdateMenuCameraFrustum(float tanLeft, float tanRight, float tanBottom, float tanTop) {
    if (!std::isfinite(tanLeft) || !std::isfinite(tanRight) ||
        !std::isfinite(tanBottom) || !std::isfinite(tanTop)) {
        return;
    }
    const float spanX = tanRight - tanLeft;
    const float spanY = tanTop - tanBottom;
    if (spanX <= 0.1f || spanY <= 0.1f) return;
    const float aspect = spanX / spanY;
    if (aspect < 1.2f || aspect > 2.4f) return;

    const float midX = 0.5f * (tanLeft + tanRight);
    const float midY = 0.5f * (tanBottom + tanTop);

    std::lock_guard<std::mutex> lock(m_poseMutex);
    m_menuTanLeft = tanLeft;
    m_menuTanRight = tanRight;
    m_menuTanBottom = tanBottom;
    m_menuTanTop = tanTop;
    m_menuFrustumValid = true;

    if (!m_loggedMenuFrustum ||
        std::fabs(spanX - m_lastLoggedMenuSpanX) > 0.08f ||
        std::fabs(spanY - m_lastLoggedMenuSpanY) > 0.08f ||
        std::fabs(midX - m_lastLoggedMenuMidX) > 0.05f ||
        std::fabs(midY - m_lastLoggedMenuMidY) > 0.05f) {
        m_loggedMenuFrustum = true;
        m_lastLoggedMenuSpanX = spanX;
        m_lastLoggedMenuSpanY = spanY;
        m_lastLoggedMenuMidX = midX;
        m_lastLoggedMenuMidY = midY;
        const float vFovDeg = (std::atan(tanTop) - std::atan(tanBottom)) * 57.2957795f;
        LOG("Captured ManiaPlanet Menu frustum: tanL=%.3f tanR=%.3f tanB=%.3f tanT=%.3f (vFOV=%.1f deg, aspect=%.3f)",
            tanLeft, tanRight, tanBottom, tanTop, vFovDeg, aspect);
    }
}

void OpenXRManager::ComputeMenuQuadGeometry(float fallbackW, float fallbackH,
                                            XrPosef& outPose, float& outW, float& outH) {
    bool valid = false;
    bool hasRecentered = false;
    XrVector3f hPos{};
    float rYaw = 0.0f;
    float menuTanL = -0.7f, menuTanR = 0.7f, menuTanB = -0.4f, menuTanT = 0.4f;
    {
        std::lock_guard<std::mutex> lock(m_poseMutex);
        valid = m_menuFrustumValid;
        hasRecentered = m_hasRecentered && m_hasValidPose;
        hPos = m_headPos;
        rYaw = m_recenterYaw;
        menuTanL = m_menuTanLeft;
        menuTanR = m_menuTanRight;
        menuTanB = m_menuTanBottom;
        menuTanT = m_menuTanTop;
    }

    if (!valid || !hasRecentered) {
        outPose = m_quadAnchorPose;
        outW = fallbackW;
        outH = fallbackH;
        return;
    }

    float quadDistance = 2.2f;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        quadDistance = GetVRConfig().quadDistance;
    }
    const float D = (std::max)(std::clamp(quadDistance, 0.8f, 6.0f), 3.6f);

    float tanL = menuTanL;
    float tanR = menuTanR;
    float tanB = menuTanB;
    float tanT = menuTanT;
    float spanX = tanR - tanL;
    float spanY = tanT - tanB;
    if (spanY > 3.0f || spanY < 0.40f) {
        const float targetY = std::clamp(spanY, 0.40f, 3.0f);
        const float scale = targetY / spanY;
        const float midX = 0.5f * (tanL + tanR);
        const float midY = 0.5f * (tanB + tanT);
        tanL = midX - 0.5f * spanX * scale;
        tanR = midX + 0.5f * spanX * scale;
        tanB = midY - 0.5f * spanY * scale;
        tanT = midY + 0.5f * spanY * scale;
        spanX = tanR - tanL;
        spanY = tanT - tanB;
    }

    const float fwdX   = -std::sin(rYaw);
    const float fwdZ   = -std::cos(rYaw);
    const float rightX =  std::cos(rYaw);
    const float rightZ = -std::sin(rYaw);
    // GameBox frustum +X = Left, OpenXR rightX/rightZ = +X Right
    const float offX   = -D * 0.5f * (tanL + tanR);
    const float offY   = D * 0.5f * (tanB + tanT);

    // Anchor UI quad position to current head position hPos along fixed world yaw rYaw,
    // matching layers[0] (whose menu camera center is pinned to origLoc.t) with zero parallax drift.
    outPose.orientation = { 0.0f, std::sin(0.5f * rYaw), 0.0f, std::cos(0.5f * rYaw) };
    outPose.position = {
        hPos.x + rightX * offX + fwdX * D,
        hPos.y + offY,
        hPos.z + rightZ * offX + fwdZ * D
    };
    outW = D * spanX;
    outH = D * spanY;
}

void OpenXRManager::RecenterQuadUnlocked(const XrVector3f& hp, const XrQuaternionf& q) {
    float dist, heightOff;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        const VRConfig& cfg = GetVRConfig();
        dist = std::clamp(cfg.quadDistance, 0.8f, 6.0f);
        heightOff = std::clamp(cfg.quadHeightOffset, -1.5f, 1.5f);
    }

    float fwdX = -2.0f * (q.x * q.z + q.w * q.y);
    float fwdZ = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    float len = std::sqrt(fwdX * fwdX + fwdZ * fwdZ);
    if (len < 1e-4f) {
        fwdX = 0.0f;
        fwdZ = -1.0f;
    } else {
        fwdX /= len;
        fwdZ /= len;
    }

    float yaw = std::atan2(-fwdX, -fwdZ);
    m_quadAnchorPose.orientation.x = 0.0f;
    m_quadAnchorPose.orientation.y = std::sin(yaw * 0.5f);
    m_quadAnchorPose.orientation.z = 0.0f;
    m_quadAnchorPose.orientation.w = std::cos(yaw * 0.5f);

    m_quadAnchorPose.position.x = hp.x + fwdX * dist;
    m_quadAnchorPose.position.y = hp.y + heightOff;
    m_quadAnchorPose.position.z = hp.z + fwdZ * dist;
    m_quadAnchorInitialized = true;
}

void OpenXRManager::RecenterAll() {
    std::lock_guard<std::mutex> lock(m_poseMutex);
    if (!m_hasValidPose) return;
    m_recenterPos = m_headPos;
    m_recenterYaw = ExtractOpenXRYaw(m_headQuat);
    m_hasRecentered = true;
    RecenterQuadUnlocked(m_headPos, m_headQuat);
}

void OpenXRManager::ReleaseLaserMouseIfHeld() {
    if (m_laserMouseDown) {
        SendMouseClickButton(false);
        m_laserMouseDown = false;
    }
}

void OpenXRManager::TriggerHapticPulse(int hand, float amplitude, int durationMs) {
    if (hand < 0 || hand > 1) return;
    ULONGLONG now = GetTickCount64();
    m_pulseAmp[hand] = std::clamp(amplitude, 0.0f, 1.0f);
    m_pulseEndMs[hand] = now + static_cast<ULONGLONG>((std::max)(durationMs, 10));
}

void OpenXRManager::FlushHaptics(bool inRace) {
    if (!m_actionsInitialized || !m_xrApplyHapticFeedback || m_actHaptic == XR_NULL_HANDLE) return;

    ULONGLONG now = GetTickCount64();
    float vib[2] = { 0.0f, 0.0f };
    if (inRace) {
        std::lock_guard<std::mutex> lock(m_vibMutex);
        if ((now - m_lastGameVibMs) <= 150) {
            vib[0] = m_gameVibLeft;
            vib[1] = m_gameVibRight;
        }
    }

    for (int h = 0; h < 2; ++h) {
        float amp = vib[h];
        if (now < m_pulseEndMs[h]) {
            amp = (std::max)(amp, m_pulseAmp[h]);
        }
        if (amp > 0.02f) {
            XrHapticActionInfo hInfo{ XR_TYPE_HAPTIC_ACTION_INFO };
            hInfo.action = m_actHaptic;
            hInfo.subactionPath = m_handPaths[h];
            XrHapticVibration hVib{ XR_TYPE_HAPTIC_VIBRATION };
            hVib.duration = 40 * 1000000LL; // 40ms
            hVib.frequency = XR_FREQUENCY_UNSPECIFIED;
            hVib.amplitude = std::clamp(amp, 0.0f, 1.0f);
            m_xrApplyHapticFeedback(m_session, &hInfo, reinterpret_cast<const XrHapticBaseHeader*>(&hVib));
            m_prevHapticActive[h] = true;
        } else {
            m_prevHapticActive[h] = false;
        }
    }
}

void OpenXRManager::UpdateControllers(bool inRace, bool quadInteractive, const XrPosef& quadPose, float quadW, float quadH) {
    bool enableCtrl = true;
    float deadzone = 0.06f;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        const VRConfig& cfg = GetVRConfig();
        enableCtrl = cfg.enableControllers;
        deadzone = std::clamp(cfg.stickDeadzone, 0.0f, 0.35f);
    }

    if (!m_actionsInitialized || !enableCtrl ||
        !m_sessionRunning.load(std::memory_order_acquire) ||
        m_sessionState != XR_SESSION_STATE_FOCUSED) {
        {
            std::lock_guard<std::mutex> lock(m_ctrlMutex);
            m_ctrlInput = {};
        }
        m_lastTrigL = 0.0f;
        m_lastTrigR = 0.0f;
        m_laserHitValid = false;
        m_prevBtnL3 = false;
        m_prevBtnR3 = false;
        m_prevBtnY = false;
        m_handHadHit[0] = m_handHadHit[1] = false;
        m_handHitDist[0] = m_handHitDist[1] = 0.0f;
        m_ctrlVisuals[0] = {};
        m_ctrlVisuals[1] = {};
        m_activeOffQuadSinceMs = 0;
        ReleaseLaserMouseIfHeld();
        return;
    }

    XrActiveActionSet activeSet{};
    activeSet.actionSet = m_actionSet;
    activeSet.subactionPath = XR_NULL_PATH;
    XrActionsSyncInfo syncInfo{ XR_TYPE_ACTIONS_SYNC_INFO };
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets = &activeSet;
    if (XR_FAILED(m_xrSyncActions(m_session, &syncInfo))) {
        return;
    }

    auto readFloat = [&](XrAction act, XrPath sub) -> float {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = act;
        gi.subactionPath = sub;
        XrActionStateFloat st{ XR_TYPE_ACTION_STATE_FLOAT };
        if (XR_SUCCEEDED(m_xrGetActionStateFloat(m_session, &gi, &st)) && st.isActive) {
            return std::clamp(st.currentState, 0.0f, 1.0f);
        }
        return 0.0f;
    };

    auto readVec2 = [&](XrAction act, XrPath sub) -> XrVector2f {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = act;
        gi.subactionPath = sub;
        XrActionStateVector2f st{ XR_TYPE_ACTION_STATE_VECTOR2F };
        if (XR_SUCCEEDED(m_xrGetActionStateVector2f(m_session, &gi, &st)) && st.isActive) {
            return st.currentState;
        }
        return { 0.0f, 0.0f };
    };

    auto readBool = [&](XrAction act, XrPath sub) -> bool {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = act;
        gi.subactionPath = sub;
        XrActionStateBoolean st{ XR_TYPE_ACTION_STATE_BOOLEAN };
        if (XR_SUCCEEDED(m_xrGetActionStateBoolean(m_session, &gi, &st)) && st.isActive) {
            return (st.currentState == XR_TRUE);
        }
        return false;
    };

    float trigL = readFloat(m_actTrigger, m_handPaths[0]);
    float trigR = readFloat(m_actTrigger, m_handPaths[1]);
    float gripL = readFloat(m_actGrip,    m_handPaths[0]);
    float gripR = readFloat(m_actGrip,    m_handPaths[1]);
    XrVector2f stickL = readVec2(m_actThumbstick, m_handPaths[0]);
    XrVector2f stickR = readVec2(m_actThumbstick, m_handPaths[1]);
    bool clickL = readBool(m_actThumbstickClick, m_handPaths[0]);
    bool clickR = readBool(m_actThumbstickClick, m_handPaths[1]);
    bool btnA   = readBool(m_actBtnA, XR_NULL_PATH);
    bool btnB   = readBool(m_actBtnB, XR_NULL_PATH);
    bool btnX   = readBool(m_actBtnX, XR_NULL_PATH);
    bool btnY   = readBool(m_actBtnY, XR_NULL_PATH);
    bool btnMenu= readBool(m_actBtnMenu, XR_NULL_PATH);

    // VR mod controller shortcuts (non-interfering with game/keyboard)
    if (clickL && !m_prevBtnL3) {
        RecenterAll();
        TriggerHapticPulse(0, 0.45f, 35);
        LOG("VR Controller L3: Recentered VR pose, Menu Quad & HUD");
    }
    if (btnY && !m_prevBtnY) {
        const char* name = ToggleCockpitHandedness();
        TriggerHapticPulse(0, 0.50f, 40);
        LOG("VR Controller Y: Cockpit -> %s", name);
    }
    if (clickR && !m_prevBtnR3) {
        int nextPreset = 0;
        {
            std::lock_guard<std::mutex> lock(GetVRConfigMutex());
            nextPreset = (GetVRConfig().presetIndex + 1) % 5;
        }
        const char* name = ApplySeatPreset(nextPreset);
        TriggerHapticPulse(1, 0.50f, 40);
        LOG("VR Controller R3: Preset -> %s", name);
    }
    m_prevBtnL3 = clickL;
    m_prevBtnR3 = clickR;
    m_prevBtnY  = btnY;

    VRControllerInput nextIn{};
    nextIn.active = true;
    nextIn.inRace = inRace && !quadInteractive;
    nextIn.steerX = ApplyDeadzone(stickL.x, deadzone);
    nextIn.leftStickY = ApplyDeadzone(stickL.y, deadzone);
    nextIn.rightStickX = ApplyDeadzone(stickR.x, deadzone);
    nextIn.rightStickY = ApplyDeadzone(stickR.y, deadzone);
    nextIn.gasTrigger = trigR;
    nextIn.brakeTrigger = trigL;
    nextIn.leftGrip = gripL;
    nextIn.rightGrip = gripR;
    nextIn.btnA = btnA;
    nextIn.btnB = btnB;
    nextIn.btnX = btnX;
    nextIn.btnY = btnY;
    nextIn.btnMenu = btnMenu;

    {
        std::lock_guard<std::mutex> lock(m_ctrlMutex);
        m_ctrlInput = nextIn;
    }

    const float trigs[2]      = { trigL, trigR };
    const float grips[2]      = { gripL, gripR };
    const XrVector2f sticks[2]= { stickL, stickR };
    const bool primBtns[2]    = { btnX, btnA };
    const bool secBtns[2]     = { btnY, btnB };
    const XrSpaceLocationFlags needPoseFlags =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;

    for (int h = 0; h < 2; ++h) {
        VRControllerHandVisual& vis = m_ctrlVisuals[h];
        vis = {};
        vis.trigger = trigs[h];
        vis.grip = grips[h];
        vis.stickX = sticks[h].x;
        vis.stickY = sticks[h].y;
        vis.btnPrimary = primBtns[h];
        vis.btnSecondary = secBtns[h];
        vis.btnMenu = (h == 0) ? btnMenu : false;

        if (m_frameState.predictedDisplayTime != 0 && m_localSpace != XR_NULL_HANDLE) {
            if (m_aimSpace[h] != XR_NULL_HANDLE) {
                XrSpaceLocation aimLoc{ XR_TYPE_SPACE_LOCATION };
                if (XR_SUCCEEDED(m_xrLocateSpace(m_aimSpace[h], m_localSpace, m_frameState.predictedDisplayTime, &aimLoc)) &&
                    (aimLoc.locationFlags & needPoseFlags) == needPoseFlags) {
                    vis.aimValid = true;
                    vis.aimPose = aimLoc.pose;
                }
            }
            if (m_gripSpace[h] != XR_NULL_HANDLE) {
                XrSpaceLocation gripLoc{ XR_TYPE_SPACE_LOCATION };
                if (XR_SUCCEEDED(m_xrLocateSpace(m_gripSpace[h], m_localSpace, m_frameState.predictedDisplayTime, &gripLoc)) &&
                    (gripLoc.locationFlags & needPoseFlags) == needPoseFlags) {
                    vis.valid = true;
                    vis.gripPose = gripLoc.pose;
                }
            }
            if (!vis.valid && vis.aimValid) {
                vis.valid = true;
                vis.gripPose = vis.aimPose;
            }
        }
    }

    m_lastTrigL = trigL;
    m_lastTrigR = trigR;
    UpdateLaserPointer(quadInteractive, quadPose, quadW, quadH, trigL, trigR);
    FlushHaptics(inRace && !quadInteractive);
}

void OpenXRManager::UpdateLaserPointer(bool quadInteractive, const XrPosef& quadPose, float quadW, float quadH, float trigL, float trigR) {
    m_laserHitValid = false;
    if (!quadInteractive || !m_actionsInitialized ||
        m_sessionState != XR_SESSION_STATE_FOCUSED ||
        !m_quadAnchorInitialized ||
        m_localSpace == XR_NULL_HANDLE ||
        m_frameState.predictedDisplayTime == 0 ||
        quadW <= 0.1f || quadH <= 0.1f) {
        m_hasPrevLaserUV = false;
        m_handHadHit[0] = m_handHadHit[1] = false;
        m_handHitDist[0] = m_handHitDist[1] = 0.0f;
        for (int h = 0; h < 2; ++h) {
            m_ctrlVisuals[h].isActivePointer = false;
            m_ctrlVisuals[h].laserHit = false;
            m_ctrlVisuals[h].laserDist = 0.0f;
        }
        m_activeOffQuadSinceMs = 0;
        ReleaseLaserMouseIfHeld();
        return;
    }

    const XrVector3f qCenter = quadPose.position;
    const XrVector3f qRight  = RotateVecXR(quadPose.orientation, { 1.0f, 0.0f, 0.0f });
    const XrVector3f qUp     = RotateVecXR(quadPose.orientation, { 0.0f, 1.0f, 0.0f });
    const XrVector3f qNormal = RotateVecXR(quadPose.orientation, { 0.0f, 0.0f, 1.0f });

    bool hitValid[2] = { false, false };
    float hitU[2] = { 0.5f, 0.5f };
    float hitV[2] = { 0.5f, 0.5f };
    float hitDist[2] = { 0.0f, 0.0f };
    float trigVal[2] = { trigL, trigR };

    for (int h = 0; h < 2; ++h) {
        if (m_aimSpace[h] == XR_NULL_HANDLE) continue;
        XrSpaceLocation loc{ XR_TYPE_SPACE_LOCATION };
        if (XR_FAILED(m_xrLocateSpace(m_aimSpace[h], m_localSpace, m_frameState.predictedDisplayTime, &loc))) {
            continue;
        }
        const XrSpaceLocationFlags needFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
        if ((loc.locationFlags & needFlags) != needFlags) continue;

        m_ctrlVisuals[h].aimValid = true;
        m_ctrlVisuals[h].aimPose = loc.pose;

        XrVector3f orig = loc.pose.position;
        XrVector3f dir  = RotateVecXR(loc.pose.orientation, { 0.0f, 0.0f, -1.0f });

        float denom = dir.x * qNormal.x + dir.y * qNormal.y + dir.z * qNormal.z;
        if (denom >= -1e-4f) continue; // Only hit front side of quad

        XrVector3f oc{ qCenter.x - orig.x, qCenter.y - orig.y, qCenter.z - orig.z };
        float t = (oc.x * qNormal.x + oc.y * qNormal.y + oc.z * qNormal.z) / denom;
        if (t <= 0.05f || t >= 25.0f) continue;

        XrVector3f hit{ orig.x + dir.x * t, orig.y + dir.y * t, orig.z + dir.z * t };
        XrVector3f rel{ hit.x - qCenter.x, hit.y - qCenter.y, hit.z - qCenter.z };
        float localX = rel.x * qRight.x + rel.y * qRight.y + rel.z * qRight.z;
        float localY = rel.x * qUp.x    + rel.y * qUp.y    + rel.z * qUp.z;
        float u = 0.5f + localX / quadW;
        float v = 0.5f - localY / quadH;
        if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f) {
            hitValid[h] = true;
            hitU[h] = u;
            hitV[h] = v;
            hitDist[h] = t;
        }
    }

    const ULONGLONG now = GetTickCount64();
    for (int h = 0; h < 2; ++h) {
        if (hitValid[h]) {
            if (!m_handHadHit[h] ||
                std::fabs(hitU[h] - m_handLastU[h]) > 0.004f ||
                std::fabs(hitV[h] - m_handLastV[h]) > 0.004f ||
                trigVal[h] > 0.35f) {
                m_handLastU[h] = hitU[h];
                m_handLastV[h] = hitV[h];
                m_handLastMoveMs[h] = now;
            }
            m_handHadHit[h] = true;
        } else {
            m_handHadHit[h] = false;
        }
    }

    if (hitValid[m_activePointerHand]) {
        m_activeOffQuadSinceMs = 0;
    } else if (m_activeOffQuadSinceMs == 0) {
        m_activeOffQuadSinceMs = now;
    }

    int other = 1 - m_activePointerHand;
    if (hitValid[other]) {
        const bool otherTriggerGrab = (trigVal[other] > 0.45f && trigVal[m_activePointerHand] < 0.30f);
        const bool otherMovingActiveIdle =
            ((now - m_handLastMoveMs[other]) < 250) &&
            ((now - m_handLastMoveMs[m_activePointerHand]) > 350);
        const bool activeGoneAndOtherReady =
            !hitValid[m_activePointerHand] &&
            (((now - m_handLastMoveMs[other]) < 1500) ||
             (m_activeOffQuadSinceMs != 0 && (now - m_activeOffQuadSinceMs) > 400));

        if (otherTriggerGrab || otherMovingActiveIdle || activeGoneAndOtherReady) {
            m_activePointerHand = other;
            m_hasPrevLaserUV = false;
            m_activeOffQuadSinceMs = 0;
            LOG("UI Laser switched to %s controller", other == 1 ? "Right" : "Left");
        }
    }

    int curHand = m_activePointerHand;
    m_handHitDist[0] = hitDist[0];
    m_handHitDist[1] = hitDist[1];
    for (int h = 0; h < 2; ++h) {
        m_ctrlVisuals[h].isActivePointer = (h == curHand);
        m_ctrlVisuals[h].laserHit = (h == curHand) && hitValid[curHand];
        m_ctrlVisuals[h].laserDist = (h == curHand && hitValid[curHand]) ? hitDist[curHand] : 0.0f;
    }

    if (!hitValid[curHand]) {
        m_hasPrevLaserUV = false;
        ReleaseLaserMouseIfHeld();
        return;
    }

    m_laserHitValid = true;
    m_laserU = hitU[curHand];
    m_laserV = hitV[curHand];

    if (!m_loggedFirstLaserHit) {
        m_loggedFirstLaserHit = true;
        LOG("UI Laser pointer active on %s controller (uv=%.3f,%.3f)",
            curHand == 1 ? "Right" : "Left", m_laserU, m_laserV);
    }

    HWND hwnd = m_gameHwnd.load(std::memory_order_acquire);
    if (!hwnd || !IsWindow(hwnd)) {
        ReleaseLaserMouseIfHeld();
        return;
    }

    float tr = trigVal[curHand];
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != GetCurrentProcessId() && tr > 0.65f) {
        SetForegroundWindow(hwnd);
        fg = GetForegroundWindow();
        fgPid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fgPid);
    }

    if (fgPid != GetCurrentProcessId()) {
        if (!m_loggedFocusWarning) {
            m_loggedFocusWarning = true;
            LOG("UI Laser warning: ManiaPlanet window is not foreground; click blocked by Windows focus");
        }
        ReleaseLaserMouseIfHeld();
        return;
    }
    m_loggedFocusWarning = false;

    const bool clickPressEdge = (!m_laserMouseDown && tr > 0.65f);
    const bool movedEnough = !m_hasPrevLaserUV ||
                             std::fabs(m_laserU - m_prevLaserU) > 0.0008f ||
                             std::fabs(m_laserV - m_prevLaserV) > 0.0008f;

    if (movedEnough || clickPressEdge) {
        RECT rc{};
        if (GetClientRect(hwnd, &rc)) {
            int cw = rc.right - rc.left;
            int ch = rc.bottom - rc.top;
            if (cw > 1 && ch > 1) {
                POINT pt{
                    static_cast<LONG>(std::lround(m_laserU * static_cast<float>(cw - 1))),
                    static_cast<LONG>(std::lround(m_laserV * static_cast<float>(ch - 1)))
                };
                if (ClientToScreen(hwnd, &pt)) {
                    SetCursorPos(pt.x, pt.y);
                    m_prevLaserU = m_laserU;
                    m_prevLaserV = m_laserV;
                    m_hasPrevLaserUV = true;
                }
            }
        }
    }

    if (clickPressEdge) {
        SendMouseClickButton(true);
        m_laserMouseDown = true;
        TriggerHapticPulse(curHand, 0.35f, 18);
    } else if (m_laserMouseDown && tr < 0.45f) {
        SendMouseClickButton(false);
        m_laserMouseDown = false;
    }
}

bool OpenXRManager::BeginNextXRFrame() {
    if (!m_sessionRunning.load(std::memory_order_acquire) || m_frameActive) return false;

    m_ctrlSyncedThisFrame = false;

    XrFrameWaitInfo waitInfo{ XR_TYPE_FRAME_WAIT_INFO };
    m_frameState = { XR_TYPE_FRAME_STATE };
    XrResult res = m_xrWaitFrame(m_session, &waitInfo, &m_frameState);
    if (XR_FAILED(res)) {
        LOG("xrWaitFrame failed: %d", res);
        return false;
    }

    XrFrameBeginInfo beginInfo{ XR_TYPE_FRAME_BEGIN_INFO };
    res = m_xrBeginFrame(m_session, &beginInfo);
    if (XR_FAILED(res)) {
        LOG("xrBeginFrame failed: %d", res);
        return false;
    }

    XrViewLocateInfo locateInfo{ XR_TYPE_VIEW_LOCATE_INFO };
    locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locateInfo.displayTime = m_frameState.predictedDisplayTime;
    locateInfo.space = m_localSpace;

    uint32_t viewCount = 2;
    XrViewState viewState{ XR_TYPE_VIEW_STATE };
    m_views[0] = { XR_TYPE_VIEW };
    m_views[1] = { XR_TYPE_VIEW };
    res = m_xrLocateViews(m_session, &locateInfo, &viewState, 2, &viewCount, m_views);
    if (XR_SUCCEEDED(res) && viewCount >= 2 &&
        (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
        std::lock_guard<std::mutex> lock(m_poseMutex);
        m_latchedViews[0] = m_views[0];
        m_latchedViews[1] = m_views[1];
        m_headPos.x = 0.5f * (m_views[0].pose.position.x + m_views[1].pose.position.x);
        m_headPos.y = 0.5f * (m_views[0].pose.position.y + m_views[1].pose.position.y);
        m_headPos.z = 0.5f * (m_views[0].pose.position.z + m_views[1].pose.position.z);
        m_headQuat = m_views[0].pose.orientation;
        m_hasValidPose = true;

        if (!m_hasRecentered) {
            m_recenterPos = m_headPos;
            m_recenterYaw = ExtractOpenXRYaw(m_headQuat);
            m_hasRecentered = true;
        }
        if (!m_quadAnchorInitialized) {
            RecenterQuadUnlocked(m_headPos, m_headQuat);
        }
    }

    m_frameActive = true;
    return true;
}

void OpenXRManager::SubmitEndFrame(const XrFrameEndInfo& endInfo) {
    XrResult res = m_xrEndFrame(m_session, &endInfo);
    if (XR_FAILED(res)) {
        if (m_endFrameFailCount == 0 || (m_endFrameFailCount % 120) == 0) {
            LOG("ERROR: xrEndFrame failed: %d (count=%u)", res, m_endFrameFailCount + 1);
        }
        ++m_endFrameFailCount;
    } else {
        m_endFrameFailCount = 0;
    }
    m_frameActive = false;
}

void OpenXRManager::EndXRFrameEmpty() {
    if (!m_frameActive) return;
    XrFrameEndInfo endInfo{ XR_TYPE_FRAME_END_INFO };
    endInfo.displayTime = m_frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    endInfo.layerCount = 0;
    endInfo.layers = nullptr;
    SubmitEndFrame(endInfo);
}

void OpenXRManager::QueryCursorState(bool inRace, float& outU, float& outV, bool& outVisible) {
    outU = 0.5f;
    outV = 0.5f;
    outVisible = false;

    bool showCursor = true;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        showCursor = GetVRConfig().showCursor;
    }
    if (!showCursor) return;

    HWND hwnd = m_gameHwnd.load(std::memory_order_acquire);
    if (!hwnd || !IsWindow(hwnd)) {
        hwnd = GetForegroundWindow();
    }
    if (!hwnd) return;

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0) {
        return;
    }

    POINT clientPt = ci.ptScreenPos;
    if (!ScreenToClient(hwnd, &clientPt)) return;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return;
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return;

    float u = static_cast<float>(clientPt.x) / static_cast<float>(cw);
    float v = static_cast<float>(clientPt.y) / static_cast<float>(ch);
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) {
        return;
    }

    ULONGLONG now = GetTickCount64();
    if (!m_hasLastCursorPt || ci.ptScreenPos.x != m_lastCursorPt.x || ci.ptScreenPos.y != m_lastCursorPt.y) {
        m_lastCursorPt = ci.ptScreenPos;
        m_lastCursorMoveMs = now;
        m_hasLastCursorPt = true;
    }

    if (inRace && (now - m_lastCursorMoveMs) >= 3000) {
        return;
    }

    outU = u;
    outV = v;
    outVisible = true;
}

void OpenXRManager::PollHotkeys() {
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != GetCurrentProcessId()) return;

    const int vks[16] = {
        VK_F8, VK_F9, VK_F10, VK_F11,
        VK_NUMPAD4, VK_NUMPAD6, VK_NUMPAD8, VK_NUMPAD2,
        VK_ADD, VK_SUBTRACT, VK_NUMPAD5, VK_F12,
        VK_F6, VK_F7, 0, 0
    };

    bool pressed[16] = {};
    for (int i = 0; i < 14; ++i) {
        bool down = (GetAsyncKeyState(vks[i]) & 0x8000) != 0;
        pressed[i] = down && !m_prevKeyState[i];
        m_prevKeyState[i] = down;
    }

    if (pressed[12]) { // F6: Cycle Native 16:9 VR Resolution (3072x1728 -> 3840x2160 -> 2560x1440 -> Desktop)
        bool active = false;
        float newScale = 1.0f;
        {
            std::lock_guard<std::mutex> lock(GetVRConfigMutex());
            VRConfig& cfg = GetVRConfig();
            if (!cfg.nativeVrResolution) {
                cfg.nativeVrResolution = true;
                cfg.vrResolutionScale = 1.00f;
                m_nativeResRuntimeOk.store(true, std::memory_order_relaxed);
            } else if (cfg.vrResolutionScale >= 0.92f && cfg.vrResolutionScale <= 1.12f) {
                cfg.vrResolutionScale = 1.25f;
            } else if (cfg.vrResolutionScale > 1.12f) {
                cfg.vrResolutionScale = 0.85f;
            } else {
                cfg.nativeVrResolution = false;
            }
            active = cfg.nativeVrResolution;
            newScale = cfg.vrResolutionScale;
            SaveVRConfigUnlocked(cfg);
        }
        uint32_t targetW = 0, targetH = 0;
        if (active && GetDesiredRenderSize(targetW, targetH)) {
            LOG("Hotkey F6: Native VR Resolution -> ON (scale=%.2f, target=%ux%u)", newScale, targetW, targetH);
        } else {
            LOG("Hotkey F6: Native VR Resolution -> OFF (Desktop / 1080p)");
        }
    }
    if (pressed[13]) { // F7: Toggle Cockpit LHD <-> RHD
        const char* name = ToggleCockpitHandedness();
        LOG("Hotkey F7: Cockpit -> %s", name);
    }
    if (pressed[0]) { // F8: Recenter
        RecenterAll();
        LOG("Hotkey F8: Recentered VR pose, Menu Quad & HUD");
    }
    if (pressed[1]) { // F9: Toggle Auto / Quad
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        cfg.forceMode = (cfg.forceMode == VR_FORCE_QUAD) ? VR_FORCE_AUTO : VR_FORCE_QUAD;
        SaveVRConfigUnlocked(cfg);
        LOG("Hotkey F9: VR mode -> %s", cfg.forceMode == VR_FORCE_QUAD ? "Quad (Cinema)" : "Auto (Full 6DoF + UI Layer)");
    }
    if (pressed[2]) { // F10: Cycle seat preset (0..4)
        int nextPreset = 0;
        {
            std::lock_guard<std::mutex> lock(GetVRConfigMutex());
            nextPreset = (GetVRConfig().presetIndex + 1) % 5;
        }
        const char* name = ApplySeatPreset(nextPreset);
        LOG("Hotkey F10: Preset -> %s", name);
    }
    if (pressed[3]) { // F11: Cycle horizon lock
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        if (cfg.horizonLock < 0.25f) cfg.horizonLock = 0.35f;
        else if (cfg.horizonLock < 0.55f) cfg.horizonLock = 0.70f;
        else if (cfg.horizonLock < 0.85f) cfg.horizonLock = 1.00f;
        else cfg.horizonLock = 0.00f;
        SyncActiveProfileFromConfigUnlocked(cfg);
        SaveVRConfigUnlocked(cfg);
        LOG("Hotkey F11 [%s]: Horizon Lock -> %.2f", cfg.activeProfileKey.c_str(), cfg.horizonLock);
    }
    if (pressed[11]) { // F12: Toggle HUD Anchor (Cockpit-Fixed vs Head-Locked)
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        cfg.hudHeadLocked = !cfg.hudHeadLocked;
        SaveVRConfigUnlocked(cfg);
        LOG("Hotkey F12: Race HUD -> %s", cfg.hudHeadLocked ? "Head-Locked (View Space)" : "Cockpit-Fixed (Local Space)");
    }

    bool adjSeat = false;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        if (pressed[4]) { cfg.offsetX = std::clamp(cfg.offsetX - 0.05f, -2.5f, 2.5f); adjSeat = true; }
        if (pressed[5]) { cfg.offsetX = std::clamp(cfg.offsetX + 0.05f, -2.5f, 2.5f); adjSeat = true; }
        if (pressed[6]) { cfg.offsetY = std::clamp(cfg.offsetY + 0.05f, -2.0f, 5.0f); adjSeat = true; }
        if (pressed[7]) { cfg.offsetY = std::clamp(cfg.offsetY - 0.05f, -2.0f, 5.0f); adjSeat = true; }
        if (pressed[8]) { cfg.offsetZ = std::clamp(cfg.offsetZ + 0.05f, -10.0f, 5.0f); adjSeat = true; }
        if (pressed[9]) { cfg.offsetZ = std::clamp(cfg.offsetZ - 0.05f, -10.0f, 5.0f); adjSeat = true; }
        if (pressed[10]) {
            cfg.offsetX = cfg.offsetY = cfg.offsetZ = 0.0f;
            adjSeat = true;
        }
        if (adjSeat) {
            SyncActiveProfileFromConfigUnlocked(cfg);
            SaveVRConfigUnlocked(cfg);
            if (pressed[10]) {
                LOG("[%s] Seat offset reset for preset=%d -> (0.00, 0.00, 0.00)",
                    cfg.activeProfileKey.c_str(), cfg.presetIndex);
            } else {
                LOG("[%s] Seat offset -> (X=%.2f, Y=%.2f, Z=%.2f)",
                    cfg.activeProfileKey.c_str(), cfg.offsetX, cfg.offsetY, cfg.offsetZ);
            }
        }
    }
}

bool OpenXRManager::RenderControllerOverlayLayer(const XrView views[2],
                                                 XrCompositionLayerProjection& outLayer,
                                                 XrCompositionLayerProjectionView outProjViews[2]) {
    if (!m_initialized.load(std::memory_order_relaxed) ||
        !m_sessionRunning.load(std::memory_order_acquire) ||
        m_localSpace == XR_NULL_HANDLE ||
        !m_ctrlVisuals[0].valid && !m_ctrlVisuals[1].valid) {
        return false;
    }

    const uint32_t recW = (m_viewConfigs[0].recommendedImageRectWidth >= 640u)
        ? m_viewConfigs[0].recommendedImageRectWidth : 1536u;
    const uint32_t recH = (m_viewConfigs[0].recommendedImageRectHeight >= 640u)
        ? m_viewConfigs[0].recommendedImageRectHeight : 1536u;
    const uint32_t ctrlW = std::clamp(((recW * 2u) / 3u + 15u) & ~15u, 1024u, 1536u);
    const uint32_t ctrlH = std::clamp(((recH * 2u) / 3u + 15u) & ~15u, 1024u, 1536u);

    for (int e = 0; e < 2; ++e) {
        if (views[e].fov.angleRight <= views[e].fov.angleLeft ||
            views[e].fov.angleUp    <= views[e].fov.angleDown) {
            return false;
        }
        OpenXRSwapchain& sc = m_ctrlEyeSwapchains[e];
        if (!EnsureSwapchain(sc, ctrlW, ctrlH, m_swapchainFormat)) {
            return false;
        }

        uint32_t imageIndex = 0;
        XrSwapchainImageAcquireInfo acquireInfo{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
        if (XR_FAILED(m_xrAcquireSwapchainImage(sc.handle, &acquireInfo, &imageIndex))) {
            return false;
        }

        XrSwapchainImageWaitInfo waitInfo{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
        waitInfo.timeout = XR_INFINITE_DURATION;
        if (XR_FAILED(m_xrWaitSwapchainImage(sc.handle, &waitInfo))) {
            XrSwapchainImageReleaseInfo relInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
            m_xrReleaseSwapchainImage(sc.handle, &relInfo);
            return false;
        }

        const bool rendered = m_ctrlRenderer.RenderEye(sc.rtvs[imageIndex], sc.width, sc.height, views[e], m_ctrlVisuals);

        XrSwapchainImageReleaseInfo releaseInfo{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        m_xrReleaseSwapchainImage(sc.handle, &releaseInfo);
        if (!rendered) {
            return false;
        }

        outProjViews[e] = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW };
        outProjViews[e].pose = views[e].pose;
        outProjViews[e].fov  = views[e].fov;
        outProjViews[e].subImage.swapchain = sc.handle;
        outProjViews[e].subImage.imageRect.offset = { 0, 0 };
        outProjViews[e].subImage.imageRect.extent = {
            static_cast<int32_t>(ctrlW),
            static_cast<int32_t>(ctrlH)
        };
    }

    outLayer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    outLayer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    outLayer.space = m_localSpace;
    outLayer.viewCount = 2;
    outLayer.views = outProjViews;
    return true;
}

void OpenXRManager::OnPresent(ID3D11Texture2D* gameBackBuffer, bool& outDisableVsync) {
    outDisableVsync = false;
    GameHooks::OnFrameEnd();
    if (!m_initialized.load() || !gameBackBuffer) return;

    XrEventDataBuffer ev{ XR_TYPE_EVENT_DATA_BUFFER };
    while (m_xrPollEvent(m_instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            m_sessionState = sc->state;
            LOG("OpenXR SessionState -> %d", static_cast<int>(m_sessionState));
            if (m_sessionState == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo beginInfo{ XR_TYPE_SESSION_BEGIN_INFO };
                beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_SUCCEEDED(m_xrBeginSession(m_session, &beginInfo))) {
                    m_sessionRunning.store(true, std::memory_order_release);
                    LOG("OpenXR Session Started!");
                }
            } else if (m_sessionState == XR_SESSION_STATE_STOPPING) {
                m_stereoOverrideActive.store(false);
                if (m_frameActive) EndXRFrameEmpty();
                m_xrEndSession(m_session);
                m_sessionRunning.store(false, std::memory_order_release);
                LOG("OpenXR Session Stopped.");
            } else if (m_sessionState == XR_SESSION_STATE_EXITING ||
                       m_sessionState == XR_SESSION_STATE_LOSS_PENDING) {
                Shutdown();
                return;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            std::lock_guard<std::mutex> lock(m_poseMutex);
            m_hasRecentered = false;
            m_quadAnchorInitialized = false;
            LOG("OpenXR reference space changed; auto-recentering pose & menu quad");
        }
        ev.type = XR_TYPE_EVENT_DATA_BUFFER;
    }

    if (!m_sessionRunning.load(std::memory_order_acquire)) {
        m_stereoOverrideActive.store(false);
        ReleaseLaserMouseIfHeld();
        {
            std::lock_guard<std::mutex> lock(m_ctrlMutex);
            m_ctrlInput = {};
        }
        return;
    }

    // Ensure Borderless Windowed when native VR resolution is active
    if (!m_loggedFullscreenExitAttempt && IsNativeVrResolutionActive()) {
        IDXGISwapChain* sc = m_gameSwapChain.load(std::memory_order_acquire);
        if (sc) {
            BOOL isFs = FALSE;
            if (SUCCEEDED(sc->GetFullscreenState(&isFs, nullptr)) && isFs) {
                m_loggedFullscreenExitAttempt = true;
                LOG("Exiting exclusive fullscreen so swapchain can resize cleanly to VR resolution");
                sc->SetFullscreenState(FALSE, nullptr);
                NotifyFullscreenBlocked();
            }
        }
    }
    EnsureBorderlessWindowFit(m_gameHwnd.load(std::memory_order_acquire));

    PollHotkeys();

    int forceMode = VR_FORCE_AUTO;
    float quadWidth = 2.6f;
    float hudDistance = 1.85f;
    float hudWidth = 1.85f;
    float hudHeightOffset = -0.04f;
    bool hudHeadLocked = false;
    bool disableVsync = true;
    bool enableControllers = true;
    bool showControllersInMenu = true;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        const VRConfig& cfg = GetVRConfig();
        forceMode = cfg.forceMode;
        quadWidth = cfg.quadWidth;
        hudDistance = cfg.hudDistance;
        hudWidth = cfg.hudWidth;
        hudHeightOffset = cfg.hudHeightOffset;
        hudHeadLocked = cfg.hudHeadLocked;
        disableVsync = cfg.disableVsync;
        enableControllers = cfg.enableControllers;
        showControllersInMenu = cfg.showControllersInMenu;
    }

    outDisableVsync = disableVsync;

    D3D11_TEXTURE2D_DESC bbDesc{};
    gameBackBuffer->GetDesc(&bbDesc);
    if (bbDesc.Width == 0 || bbDesc.Height == 0) return;

    const bool hooksReady = GameHooks::IsInstalled();
    const bool inRace = hooksReady && GameHooks::IsInRace();
    const bool allowCtrlOverlay =
        !inRace && showControllersInMenu && enableControllers &&
        m_actionsInitialized && (m_sessionState == XR_SESSION_STATE_FOCUSED);
    if (hooksReady && ((inRace != m_prevInRaceForProfile) || (++m_modePollCounter >= 15u))) {
        m_modePollCounter = 0;
        m_prevInRaceForProfile = inRace;
        char modeBuf[128] = {};
        if (GameHooks::GetActiveModeKey(modeBuf, sizeof(modeBuf))) {
            SwitchActiveModeProfile(modeBuf);
        }
    }

    const bool worldRendered = m_worldRenderedThisFrame.exchange(false, std::memory_order_relaxed);
    if (worldRendered) {
        m_noWorldFrameCount = 0;
    } else if (m_noWorldFrameCount < 1000) {
        ++m_noWorldFrameCount;
    }

    bool wantFullVR = false;
    if (forceMode == VR_FORCE_QUAD) {
        wantFullVR = false;
    } else if (forceMode == VR_FORCE_AER) {
        wantFullVR = hooksReady;
    } else {
        wantFullVR = hooksReady && (m_noWorldFrameCount <= 20);
    }

    m_stereoOverrideActive.store(wantFullVR, std::memory_order_relaxed);

    const int activeMode = wantFullVR ? (inRace ? 2 : 1) : 0;
    if (activeMode != m_lastLoggedVrMode) {
        m_lastLoggedVrMode = activeMode;
        LOG("VR mode -> %s (forceMode=%d, inRace=%d, noWorld=%u, bb=%ux%u)",
            activeMode == 2 ? "Race 6DoF Stereo + HUD Quad" :
            (activeMode == 1 ? "Menu 3D Stereo + UI Quad" : "Fallback Cinema Quad"),
            forceMode, inRace ? 1 : 0, m_noWorldFrameCount, bbDesc.Width, bbDesc.Height);
    }

    float aspect = static_cast<float>(bbDesc.Width) / static_cast<float>(bbDesc.Height);
    float qw = std::clamp(quadWidth, 0.6f, 8.0f);
    float qh = qw / aspect;

    float cursorU = 0.5f, cursorV = 0.5f;
    bool cursorVisible = false;
    QueryCursorState(inRace, cursorU, cursorV, cursorVisible);

    const bool hasUI = m_uiCapturedThisFrame.exchange(false, std::memory_order_relaxed);

    // ------------------------------------------------------------------------
    // MODE 0: Opaque Cinema Quad Fallback (Splash / No 3D World / Forced F9)
    // ------------------------------------------------------------------------
    if (!wantFullVR) {
        if (m_frameActive) {
            EndXRFrameEmpty();
            m_aerCaptured[0] = m_aerCaptured[1] = false;
            m_aerStaleCount = 0;
            m_aerHadUI = false;
        }

        if (!BeginNextXRFrame()) return;

        if (!m_ctrlSyncedThisFrame) {
            UpdateControllers(inRace, true, m_quadAnchorPose, qw, qh);
            m_ctrlSyncedThisFrame = true;
        }

        if (!EnsureSwapchain(m_quadSwapchain, bbDesc.Width, bbDesc.Height, m_swapchainFormat)) {
            EndXRFrameEmpty();
            return;
        }

        XrCompositionLayerQuad quadLayer{ XR_TYPE_COMPOSITION_LAYER_QUAD };
        XrCompositionLayerProjection ctrlProjLayer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
        XrCompositionLayerProjectionView ctrlProjViews[2] = {};
        const XrCompositionLayerBaseHeader* layers[2] = {};
        uint32_t layerCount = 0;

        const bool effCursorVis = cursorVisible || m_laserHitValid;
        const float effCursorU = m_laserHitValid ? m_laserU : cursorU;
        const float effCursorV = m_laserHitValid ? m_laserV : cursorV;

        if (m_frameState.shouldRender && EnsureCopyTexture(bbDesc)) {
            if (bbDesc.SampleDesc.Count > 1) {
                m_d3d11Context->ResolveSubresource(m_copyTex, 0, gameBackBuffer, 0, bbDesc.Format);
            } else {
                m_d3d11Context->CopyResource(m_copyTex, gameBackBuffer);
            }
            if (BlitUIQuadToSwapchain(m_quadSwapchain, m_copySRV, bbDesc.Width, bbDesc.Height,
                                      effCursorU, effCursorV, effCursorVis, true, m_laserHitValid)) {
                quadLayer.layerFlags = 0;
                quadLayer.space = m_localSpace;
                quadLayer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quadLayer.subImage.swapchain = m_quadSwapchain.handle;
                quadLayer.subImage.imageRect.offset = { 0, 0 };
                quadLayer.subImage.imageRect.extent = {
                    static_cast<int32_t>(m_quadSwapchain.width),
                    static_cast<int32_t>(m_quadSwapchain.height)
                };
                quadLayer.pose = m_quadAnchorPose;
                quadLayer.size = { qw, qh };
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quadLayer);
            }

            if (allowCtrlOverlay) {
                XrView latched[2] = {};
                bool havePose = false;
                {
                    std::lock_guard<std::mutex> lock(m_poseMutex);
                    havePose = m_hasValidPose;
                    latched[0] = m_latchedViews[0];
                    latched[1] = m_latchedViews[1];
                }
                if (havePose && RenderControllerOverlayLayer(latched, ctrlProjLayer, ctrlProjViews)) {
                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&ctrlProjLayer);
                }
            }
        }

        XrFrameEndInfo endInfo{ XR_TYPE_FRAME_END_INFO };
        endInfo.displayTime = m_frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = layerCount;
        endInfo.layers = layers;
        SubmitEndFrame(endInfo);
        return;
    }

    // ------------------------------------------------------------------------
    // MODE 1 & 2: Full 6DoF 3D Stereo Projection + Separated Transparent UI Quad
    // ------------------------------------------------------------------------
    if (m_frameActive &&
        (m_eyeSwapchains[0].width != bbDesc.Width || m_eyeSwapchains[0].height != bbDesc.Height)) {
        EndXRFrameEmpty();
        m_aerCaptured[0] = m_aerCaptured[1] = false;
        m_aerStaleCount = 0;
        m_aerHadUI = false;
    }

    if (!EnsureSwapchain(m_eyeSwapchains[0], bbDesc.Width, bbDesc.Height, m_swapchainFormat) ||
        !EnsureSwapchain(m_eyeSwapchains[1], bbDesc.Width, bbDesc.Height, m_swapchainFormat)) {
        if (m_frameActive) EndXRFrameEmpty();
        return;
    }

    if (!m_frameActive) {
        if (!BeginNextXRFrame()) return;
        {
            std::lock_guard<std::mutex> lock(m_poseMutex);
            m_targetEye = 0;
            m_appliedEye = 0xFFFFFFFFu;
        }
        m_aerCaptured[0] = m_aerCaptured[1] = false;
        m_aerStaleCount = 0;
        m_aerHadUI = false;
    }

    XrPosef menuQuadPose = m_quadAnchorPose;
    float menuQuadW = qw;
    float menuQuadH = qh;
    if (!inRace) {
        ComputeMenuQuadGeometry(qw, qh, menuQuadPose, menuQuadW, menuQuadH);
    }

    if (!m_ctrlSyncedThisFrame) {
        UpdateControllers(inRace, !inRace, menuQuadPose, menuQuadW, menuQuadH);
        m_ctrlSyncedThisFrame = true;
    }

    uint32_t eye = 0;
    XrView currentView{};
    {
        std::lock_guard<std::mutex> lock(m_poseMutex);
        if (m_appliedEye <= 1) {
            eye = m_appliedEye;
        } else {
            eye = (m_targetEye <= 1) ? m_targetEye : 0;
        }
        currentView = m_latchedViews[eye];
        m_appliedEye = 0xFFFFFFFFu;
    }

    ID3D11ShaderResourceView* worldEyeSRV = nullptr;
    if (m_frameState.shouldRender) {
        if (hasUI && m_worldCleanSRV) {
            worldEyeSRV = m_worldCleanSRV;
        } else if (EnsureCopyTexture(bbDesc)) {
            if (bbDesc.SampleDesc.Count > 1) {
                m_d3d11Context->ResolveSubresource(m_copyTex, 0, gameBackBuffer, 0, bbDesc.Format);
            } else {
                m_d3d11Context->CopyResource(m_copyTex, gameBackBuffer);
            }
            worldEyeSRV = m_copySRV;
        }

        if (worldEyeSRV && BlitSRVToSwapchain(m_eyeSwapchains[eye], worldEyeSRV, 0.0f, 0.0f, 1.0f, 1.0f)) {
            m_aerViews[eye] = currentView;
            m_aerCaptured[eye] = true;
        }
    }

    m_aerHadUI = m_aerHadUI || (hasUI && m_uiCleanSRV != nullptr);
    ++m_aerStaleCount;

    if ((m_aerCaptured[0] && m_aerCaptured[1]) || !m_frameState.shouldRender || m_aerStaleCount >= 2) {
        XrCompositionLayerProjectionView projViews[2] = {};
        XrCompositionLayerProjection projLayer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
        XrCompositionLayerQuad quadLayer{ XR_TYPE_COMPOSITION_LAYER_QUAD };
        XrCompositionLayerProjection ctrlProjLayer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
        XrCompositionLayerProjectionView ctrlProjViews[2] = {};
        const XrCompositionLayerBaseHeader* layers[3] = {};
        uint32_t layerCount = 0;

        if (m_frameState.shouldRender) {
            for (int e = 0; e < 2; ++e) {
                if (!m_aerCaptured[e]) {
                    if (worldEyeSRV) {
                        BlitSRVToSwapchain(m_eyeSwapchains[e], worldEyeSRV, 0.0f, 0.0f, 1.0f, 1.0f);
                    }
                    std::lock_guard<std::mutex> lock(m_poseMutex);
                    m_aerViews[e] = m_latchedViews[e];
                }
                projViews[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                projViews[e].pose = m_aerViews[e].pose;
                projViews[e].fov = m_aerViews[e].fov;
                projViews[e].subImage.swapchain = m_eyeSwapchains[e].handle;
                projViews[e].subImage.imageRect.offset = { 0, 0 };
                projViews[e].subImage.imageRect.extent = {
                    static_cast<int32_t>(bbDesc.Width),
                    static_cast<int32_t>(bbDesc.Height)
                };
            }
            projLayer.space = m_localSpace;
            projLayer.viewCount = 2;
            projLayer.views = projViews;
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projLayer);

            if (!inRace) {
                ComputeMenuQuadGeometry(qw, qh, menuQuadPose, menuQuadW, menuQuadH);
            }

            if (!inRace && m_actionsInitialized && m_sessionState == XR_SESSION_STATE_FOCUSED) {
                bool enableCtrl = true;
                {
                    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
                    enableCtrl = GetVRConfig().enableControllers;
                }
                if (enableCtrl) {
                    UpdateLaserPointer(true, menuQuadPose, menuQuadW, menuQuadH, m_lastTrigL, m_lastTrigR);
                }
            }

            const bool effCursorVis = cursorVisible || (!inRace && m_laserHitValid);
            const float effCursorU = (!inRace && m_laserHitValid) ? m_laserU : cursorU;
            const float effCursorV = (!inRace && m_laserHitValid) ? m_laserV : cursorV;
            const bool effIsLaser = (!inRace && m_laserHitValid);

            const bool submitUiQuad = (m_aerHadUI && m_uiCleanSRV != nullptr) || effCursorVis;
            if (submitUiQuad && EnsureSwapchain(m_quadSwapchain, bbDesc.Width, bbDesc.Height, m_swapchainFormat)) {
                ID3D11ShaderResourceView* uiSrc = m_aerHadUI ? m_uiCleanSRV : nullptr;
                if (BlitUIQuadToSwapchain(m_quadSwapchain, uiSrc, bbDesc.Width, bbDesc.Height,
                                          effCursorU, effCursorV, effCursorVis, false, effIsLaser)) {
                    quadLayer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    quadLayer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    quadLayer.subImage.swapchain = m_quadSwapchain.handle;
                    quadLayer.subImage.imageRect.offset = { 0, 0 };
                    quadLayer.subImage.imageRect.extent = {
                        static_cast<int32_t>(m_quadSwapchain.width),
                        static_cast<int32_t>(m_quadSwapchain.height)
                    };

                    if (!inRace) {
                        quadLayer.space = m_localSpace;
                        quadLayer.pose = menuQuadPose;
                        quadLayer.size = { menuQuadW, menuQuadH };
                    } else if (hudHeadLocked && m_viewSpace != XR_NULL_HANDLE) {
                        float hw = std::clamp(hudWidth, 0.6f, 5.0f);
                        float hDist = std::clamp(hudDistance, 0.8f, 5.0f);
                        float hOffY = std::clamp(hudHeightOffset, -1.0f, 1.0f);
                        quadLayer.space = m_viewSpace;
                        quadLayer.pose = { {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, hOffY, -hDist} };
                        quadLayer.size = { hw, hw / aspect };
                    } else {
                        XrVector3f rPos{};
                        float rYaw = 0.0f;
                        {
                            std::lock_guard<std::mutex> lock(m_poseMutex);
                            rPos = m_recenterPos;
                            rYaw = m_recenterYaw;
                        }
                        float hw = std::clamp(hudWidth, 0.6f, 5.0f);
                        float hDist = std::clamp(hudDistance, 0.8f, 5.0f);
                        float hOffY = std::clamp(hudHeightOffset, -1.0f, 1.0f);
                        float fwdX = -std::sin(rYaw);
                        float fwdZ = -std::cos(rYaw);

                        quadLayer.space = m_localSpace;
                        quadLayer.pose.orientation = { 0.0f, std::sin(rYaw * 0.5f), 0.0f, std::cos(rYaw * 0.5f) };
                        quadLayer.pose.position = { rPos.x + fwdX * hDist, rPos.y + hOffY, rPos.z + fwdZ * hDist };
                        quadLayer.size = { hw, hw / aspect };
                    }

                    layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quadLayer);
                }
            }

            if (allowCtrlOverlay && RenderControllerOverlayLayer(m_aerViews, ctrlProjLayer, ctrlProjViews)) {
                layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&ctrlProjLayer);
            }
        }

        XrFrameEndInfo endInfo{ XR_TYPE_FRAME_END_INFO };
        endInfo.displayTime = m_frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        endInfo.layerCount = layerCount;
        endInfo.layers = layers;
        SubmitEndFrame(endInfo);
        m_aerHadUI = false;

        if (BeginNextXRFrame()) {
            std::lock_guard<std::mutex> lock(m_poseMutex);
            m_targetEye = 0;
            m_appliedEye = 0xFFFFFFFFu;
            m_aerCaptured[0] = m_aerCaptured[1] = false;
            m_aerStaleCount = 0;
        }
    } else {
        std::lock_guard<std::mutex> lock(m_poseMutex);
        m_targetEye = 1u - eye;
    }
}
