#include "vr_cockpit_overlay.h"
#include "vr_config.h"
#include "d3d11_hook.h"
#include "log.h"

static_assert(VRCockpitOverlay::kSlotCount >= HUD_PANEL_COUNT + 1, "Overlay slot count too small");

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

const char* g_overlayVS = R"(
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

const char* g_overlayPS = R"(
Texture2D overlayTex : register(t0);
SamplerState linSamp : register(s0);
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return overlayTex.Sample(linSamp, uv);
}
)";

namespace {

class OverlayStateBackup {
public:
    explicit OverlayStateBackup(ID3D11DeviceContext* ctx) : m_ctx(ctx) {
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
        m_ctx->PSGetShaderResources(0, 1, &m_psSrv);
        m_ctx->PSGetSamplers(0, 1, &m_psSampler);
    }

    ~OverlayStateBackup() {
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

        m_ctx->PSSetShaderResources(0, 1, &m_psSrv);
        if (m_psSrv) m_psSrv->Release();
        m_ctx->PSSetSamplers(0, 1, &m_psSampler);
        if (m_psSampler) m_psSampler->Release();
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
    ID3D11ShaderResourceView* m_psSrv = nullptr;
    ID3D11SamplerState* m_psSampler = nullptr;
};

void DrawBox(HDC hdc, const RECT& r, COLORREF fill, COLORREF border, int radius = 8) {
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(DC_BRUSH));
    SetDCPenColor(hdc, border);
    SetDCBrushColor(hdc, fill);
    if (radius > 0) {
        RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
    } else {
        Rectangle(hdc, r.left, r.top, r.right, r.bottom);
    }
    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
}

void DrawStr(HDC hdc, HFONT font, const RECT& r, const wchar_t* text, COLORREF color, UINT fmt) {
    if (!text) return;
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    RECT rr = r;
    DrawTextW(hdc, text, -1, &rr, fmt | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, oldFont);
}

void DrawStrOpt(HDC hdc, HFONT font, const RECT& r, const wchar_t* text, COLORREF color, UINT fmt, bool withShadow) {
    if (!text) return;
    if (withShadow) {
        RECT rs{ r.left + 2, r.top + 2, r.right + 2, r.bottom + 2 };
        DrawStr(hdc, font, rs, text, RGB(2, 4, 8), fmt);
    }
    DrawStr(hdc, font, r, text, color, fmt);
}

const wchar_t* GetSurfaceNameW(uint32_t mat, bool ru) {
    if (mat == 0xFFFFu) return ru ? L"ВОЗДУХ" : L"AIRBORNE";
    switch (mat) {
        case 0:  return ru ? L"БЕТОН" : L"CONCRETE";
        case 1:  return ru ? L"ПЛИТКА" : L"PAVEMENT";
        case 2:  return ru ? L"ТРАВА" : L"GRASS";
        case 3:  return ru ? L"ЛЁД" : L"ICE";
        case 4:  return ru ? L"МЕТАЛЛ" : L"METAL";
        case 5:  return ru ? L"ПЕСОК" : L"SAND";
        case 6:  return ru ? L"ГРЯЗЬ" : L"DIRT";
        case 7:
        case 26:
        case 30: return L"TURBO";
        case 8:  return ru ? L"ГРУНТ" : L"DIRT ROAD";
        case 9:
        case 10: return ru ? L"РЕЗИНА" : L"RUBBER";
        case 12: return ru ? L"КАМЕНЬ" : L"ROCK";
        case 13: return ru ? L"ВОДА" : L"WATER";
        case 14:
        case 37: return ru ? L"ДЕРЕВО" : L"WOOD";
        case 16: return ru ? L"АСФАЛЬТ" : L"ASPHALT";
        case 17: return ru ? L"МОКР.ГРУНТ" : L"WET DIRT";
        case 18: return ru ? L"МОКР.АСФ." : L"WET ASPHALT";
        case 19: return ru ? L"МОКР.ПЛИТ." : L"WET PAVEMENT";
        case 20: return ru ? L"МОКР.ТРАВА" : L"WET GRASS";
        case 21: return ru ? L"СНЕГ" : L"SNOW";
        case 22:
        case 32: return ru ? L"МЕТАЛЛ" : L"METAL";
        case 29: return ru ? L"НАКАТ" : L"FREEWHEEL";
        case 33: return ru ? L"КАМЕНЬ" : L"STONE";
        case 49: return ru ? L"ЛЕС" : L"FOREST";
        case 50: return ru ? L"ПШЕНИЦА" : L"WHEAT";
        case 55:
        case 62:
        case 64: return ru ? L"МАГНИТ" : L"MAGNETIC";
        default: return ru ? L"ТРАССА" : L"TRACK";
    }
}

void FormatRaceTimeW(int32_t ms, wchar_t* out, size_t cap) {
    if (!out || cap == 0) return;
    if (ms < 0) {
        wcscpy_s(out, cap, L"--:--.--");
        return;
    }
    const int64_t totalCs = static_cast<int64_t>(ms) / 10;
    const int cs = static_cast<int>(totalCs % 100);
    const int64_t totalSec = totalCs / 100;
    const int sec = static_cast<int>(totalSec % 60);
    const int64_t min = totalSec / 60;
    if (min >= 60) {
        const int hr = static_cast<int>(min / 60);
        const int m = static_cast<int>(min % 60);
        swprintf_s(out, cap, L"%d:%02d:%02d.%02d", hr, m, sec, cs);
    } else {
        swprintf_s(out, cap, L"%02d:%02d.%02d", static_cast<int>(min), sec, cs);
    }
}

void FormatSplitDeltaW(int32_t deltaMs, wchar_t* out, size_t cap) {
    if (!out || cap == 0) return;
    const wchar_t sign = (deltaMs > 0) ? L'+' : L'-';
    const int64_t absMs = (deltaMs >= 0) ? static_cast<int64_t>(deltaMs) : -static_cast<int64_t>(deltaMs);
    const int wholeSec = static_cast<int>(absMs / 1000);
    const int cs = static_cast<int>((absMs % 1000) / 10);
    swprintf_s(out, cap, L"%c%d.%02d", sign, wholeSec, cs);
}

} // namespace

VRCockpitOverlay& VRCockpitOverlay::Get() {
    static VRCockpitOverlay inst;
    return inst;
}

bool VRCockpitOverlay::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (!device || !context) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_device == device && m_context == context && m_vs && m_ps && m_slots[0].tex) {
        return true;
    }

    ReleaseD3DResources();
    m_device = device;
    m_context = context;
    m_device->AddRef();
    m_context->AddRef();

    if (!InitGdiResources() || !InitD3DResources()) {
        ReleaseD3DResources();
        if (m_context) { m_context->Release(); m_context = nullptr; }
        if (m_device)  { m_device->Release();  m_device = nullptr; }
        return false;
    }

    for (auto& s : m_slots) {
        s.lastMode = 0;
        s.lastRedrawMs = 0;
    }
    return true;
}

void VRCockpitOverlay::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& s : m_slots) {
        s.lastMode = 0;
        s.lastRedrawMs = 0;
    }
    ReleaseD3DResources();
    ReleaseGdiResources();
    if (m_context) { m_context->Release(); m_context = nullptr; }
    if (m_device)  { m_device->Release();  m_device = nullptr; }
}

bool VRCockpitOverlay::InitGdiResources() {
    if (m_dibDC && m_dibBitmap && m_dibPixels) return true;
    ReleaseGdiResources();

    m_dibDC = CreateCompatibleDC(nullptr);
    if (!m_dibDC) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(kWidth);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(kHeight);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    m_dibBitmap = CreateDIBSection(m_dibDC, &bmi, DIB_RGB_COLORS, &m_dibPixels, nullptr, 0);
    if (!m_dibBitmap || !m_dibPixels) {
        ReleaseGdiResources();
        return false;
    }
    m_oldBitmap = SelectObject(m_dibDC, m_dibBitmap);

    auto makeFont = [](int height, int weight) -> HFONT {
        return CreateFontW(
            -height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    m_fontSpeed  = makeFont(74, FW_BOLD);
    m_fontGear   = makeFont(62, FW_BOLD);
    m_fontChrono = makeFont(64, FW_BOLD);
    m_fontMed    = makeFont(28, FW_BOLD);
    m_fontTitle  = makeFont(18, FW_BOLD);
    m_fontRow    = makeFont(15, FW_SEMIBOLD);
    m_fontSmall  = makeFont(13, FW_NORMAL);
    return true;
}

void VRCockpitOverlay::ReleaseGdiResources() {
    if (m_fontSmall)  { DeleteObject(m_fontSmall);  m_fontSmall = nullptr; }
    if (m_fontRow)    { DeleteObject(m_fontRow);    m_fontRow = nullptr; }
    if (m_fontTitle)  { DeleteObject(m_fontTitle);  m_fontTitle = nullptr; }
    if (m_fontMed)    { DeleteObject(m_fontMed);    m_fontMed = nullptr; }
    if (m_fontChrono) { DeleteObject(m_fontChrono); m_fontChrono = nullptr; }
    if (m_fontGear)   { DeleteObject(m_fontGear);   m_fontGear = nullptr; }
    if (m_fontSpeed)  { DeleteObject(m_fontSpeed);  m_fontSpeed = nullptr; }
    if (m_dibDC && m_oldBitmap) {
        SelectObject(m_dibDC, m_oldBitmap);
        m_oldBitmap = nullptr;
    }
    if (m_dibBitmap) {
        DeleteObject(m_dibBitmap);
        m_dibBitmap = nullptr;
    }
    if (m_dibDC) {
        DeleteDC(m_dibDC);
        m_dibDC = nullptr;
    }
    m_dibPixels = nullptr;
}

bool VRCockpitOverlay::InitD3DResources() {
    if (!m_device) return false;

    auto compile = [](const char* src, const char* dbg, const char* prof, ID3DBlob** outBlob) -> bool {
        ID3DBlob* err = nullptr;
        HRESULT hr = D3DCompile(src, strlen(src), dbg, nullptr, nullptr, "main", prof, 0, 0, outBlob, &err);
        if (FAILED(hr)) {
            LOG("ERROR: %s compile failed: %s", dbg,
                err ? static_cast<const char*>(err->GetBufferPointer()) : "unknown");
            if (err) err->Release();
            return false;
        }
        if (err) err->Release();
        return true;
    };

    ID3DBlob* vsB = nullptr;
    ID3DBlob* psB = nullptr;
    if (!compile(g_overlayVS, "TM2VR_OverlayVS", "vs_5_0", &vsB)) return false;
    if (!compile(g_overlayPS, "TM2VR_OverlayPS", "ps_5_0", &psB)) {
        vsB->Release();
        return false;
    }

    HRESULT hr = m_device->CreateVertexShader(vsB->GetBufferPointer(), vsB->GetBufferSize(), nullptr, &m_vs);
    vsB->Release();
    if (FAILED(hr)) { psB->Release(); return false; }

    hr = m_device->CreatePixelShader(psB->GetBufferPointer(), psB->GetBufferSize(), nullptr, &m_ps);
    psB->Release();
    if (FAILED(hr)) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_sampler))) return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = FALSE;
    rd.DepthClipEnable = FALSE;
    if (FAILED(m_device->CreateRasterizerState(&rd, &m_rs))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.StencilEnable = FALSE;
    if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dss))) return false;

    D3D11_BLEND_DESC bdRep{};
    bdRep.RenderTarget[0].BlendEnable = FALSE;
    bdRep.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&bdRep, &m_blendReplace))) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = kWidth;
    td.Height = kHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;

    for (int i = 0; i < kSlotCount; ++i) {
        if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_slots[i].tex))) return false;
        srvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        if (FAILED(m_device->CreateShaderResourceView(m_slots[i].tex, &srvd, &m_slots[i].srvSrgb))) return false;
        srvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        if (FAILED(m_device->CreateShaderResourceView(m_slots[i].tex, &srvd, &m_slots[i].srvUnorm))) return false;
    }

    return true;
}

void VRCockpitOverlay::ReleaseD3DResources() {
    for (int i = 0; i < kSlotCount; ++i) {
        if (m_slots[i].srvUnorm) { m_slots[i].srvUnorm->Release(); m_slots[i].srvUnorm = nullptr; }
        if (m_slots[i].srvSrgb)  { m_slots[i].srvSrgb->Release();  m_slots[i].srvSrgb = nullptr; }
        if (m_slots[i].tex)      { m_slots[i].tex->Release();      m_slots[i].tex = nullptr; }
    }
    if (m_blendReplace) { m_blendReplace->Release(); m_blendReplace = nullptr; }
    if (m_dss)          { m_dss->Release(); m_dss = nullptr; }
    if (m_rs)           { m_rs->Release(); m_rs = nullptr; }
    if (m_sampler)      { m_sampler->Release(); m_sampler = nullptr; }
    if (m_ps)           { m_ps->Release(); m_ps = nullptr; }
    if (m_vs)           { m_vs->Release(); m_vs = nullptr; }
}

void VRCockpitOverlay::ApplyRoundedCardAlphaAndUploadLocked(int slot, float bgOpacity, bool minimalStyle, bool slimBanner) {
    if (slot < 0 || slot >= kSlotCount) return;
    if (!m_dibPixels || !m_slots[slot].tex || !m_context) return;

    auto* pixels = static_cast<uint32_t*>(m_dibPixels);
    const float kRad = slimBanner ? 22.0f : 14.0f;
    const float kCenterX = static_cast<float>(kWidth) * 0.5f;
    const float kCenterY = static_cast<float>(kHeight) * 0.5f;
    const float kHalfW = (slimBanner ? (kCenterX - 24.0f) : kCenterX) - kRad;
    const float kHalfH = (slimBanner ? 64.0f : kCenterY) - kRad;
    const uint32_t bgAlpha = static_cast<uint32_t>(std::lround(232.0f * std::clamp(bgOpacity, 0.0f, 1.0f)));

    for (uint32_t y = 0; y < kHeight; ++y) {
        const float dy = std::fabs((static_cast<float>(y) + 0.5f) - kCenterY) - kHalfH;
        const bool midY = (dy <= 0.0f);
        uint32_t* row = pixels + y * kWidth;
        for (uint32_t x = 0; x < kWidth; ++x) {
            uint32_t cov = 255u;
            const float dx = std::fabs((static_cast<float>(x) + 0.5f) - kCenterX) - kHalfW;
            if (!midY || dx > 0.0f) {
                const float ox = (dx > 0.0f) ? dx : 0.0f;
                const float oy = (dy > 0.0f) ? dy : 0.0f;
                const float dist = std::sqrt(ox * ox + oy * oy) + (std::min)((std::max)(dx, dy), 0.0f) - kRad;
                const float fCov = std::clamp(0.5f - dist, 0.0f, 1.0f);
                cov = static_cast<uint32_t>(fCov * 255.0f + 0.5f);
            }
            if (cov == 0u) {
                row[x] = 0u;
                continue;
            }
            const uint32_t c = row[x];
            uint32_t r = (c >> 16) & 0xFFu;
            uint32_t g = (c >> 8) & 0xFFu;
            uint32_t b = c & 0xFFu;
            uint32_t baseA = 232u;

            if (minimalStyle) {
                if (r <= 2u && g <= 3u && b <= 4u) {
                    row[x] = 0u;
                    continue;
                }
                if (r <= 6u && g <= 8u && b <= 12u) {
                    // Text drop shadow
                    baseA = 190u;
                    r = 0u; g = 0u; b = 0u;
                } else {
                    baseA = 255u;
                }
            } else {
                // Dark background card fills scale smoothly with bgOpacity
                const bool isDarkCard = (r <= 22u && g <= 34u && b <= 50u);
                if (isDarkCard) {
                    baseA = bgAlpha;
                    if (bgAlpha == 0u) {
                        row[x] = 0u;
                        continue;
                    }
                }
            }

            const uint32_t a = (cov * baseA + 127u) / 255u;
            const uint32_t pr = (r * a + 127u) / 255u;
            const uint32_t pg = (g * a + 127u) / 255u;
            const uint32_t pb = (b * a + 127u) / 255u;
            row[x] = (a << 24) | (pr << 16) | (pg << 8) | pb;
        }
    }

    m_context->UpdateSubresource(m_slots[slot].tex, 0, nullptr, m_dibPixels, kWidth * 4u, 0);
}

void VRCockpitOverlay::DrawRacePanelCanvasLocked(int panelId,
                                                   const VehicleTelemetry& tel,
                                                   const RaceHudData& hud,
                                                   bool ru, bool showPerfStats, float fps, float frameMs,
                                                   bool repositioning,
                                                   float bgOpacity, bool minimalStyle) {
    RECT fullRc{ 0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight) };
    HBRUSH bgBr = CreateSolidBrush(minimalStyle ? RGB(1, 2, 3) : RGB(12, 18, 28));
    FillRect(m_dibDC, &fullRc, bgBr);
    DeleteObject(bgBr);

    auto drawCardBox = [&](const RECT& r, COLORREF fill, COLORREF bdr, int rad) {
        if (!minimalStyle) {
            DrawBox(m_dibDC, r, fill, bdr, rad);
        }
    };
    auto drawTxt = [&](HFONT font, const RECT& r, const wchar_t* txt, COLORREF col, UINT fmt) {
        DrawStrOpt(m_dibDC, font, r, txt, col, fmt, minimalStyle);
    };

    auto drawReposBanner = [&]() {
        if (!repositioning) return;
        RECT repRc{ 18, 222, 494, 247 };
        DrawBox(m_dibDC, repRc, RGB(18, 68, 46), RGB(56, 240, 148), 6);
        DrawStr(m_dibDC, m_fontSmall, repRc,
                ru ? L"Grip: перенести • Стик: размер • X: выровнять • Курок / B: готово"
                   : L"Grip: Move • Stick: Size • X: Level • Trigger / B: Done",
                RGB(215, 255, 235), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };

    if (panelId == HUD_PANEL_SPEED) {

    COLORREF outerBorder = repositioning
        ? RGB(56, 240, 148)
        : (tel.isTurbo ? RGB(52, 212, 255) : RGB(44, 122, 182));
    if (!minimalStyle) {
        DrawBox(m_dibDC, { 1, 1, static_cast<LONG>(kWidth - 1), static_cast<LONG>(kHeight - 1) },
                RGB(12, 18, 28), outerBorder, 28);
    } else if (repositioning) {
        DrawBox(m_dibDC, { 2, 2, static_cast<LONG>(kWidth - 2), static_cast<LONG>(kHeight - 2) },
                RGB(1, 2, 3), RGB(56, 240, 148), 26);
    }

    // 1) Top 16-segment LED RPM shift strip (y = 14..32)
    if (tel.engineRpm > m_observedMaxRpm) {
        m_observedMaxRpm = std::clamp(tel.engineRpm, 7000.0f, 16000.0f);
    }
    const float rpmNorm = tel.valid
        ? std::clamp((tel.engineRpm - 900.0f) / (std::max)(m_observedMaxRpm - 900.0f, 3000.0f), 0.0f, 1.0f)
        : 0.0f;
    const int litSegs = static_cast<int>(std::lround(rpmNorm * 16.0f));
    for (int i = 0; i < 16; ++i) {
        int x0 = 18 + i * 30;
        RECT seg{ x0, 14, x0 + 24, 32 };
        COLORREF fill = RGB(24, 34, 48);
        COLORREF bdr  = RGB(38, 52, 72);
        if (i < litSegs) {
            if (i < 8) {
                fill = RGB(40, 218, 125);
                bdr  = RGB(95, 255, 165);
            } else if (i < 12) {
                fill = RGB(245, 198, 42);
                bdr  = RGB(255, 228, 95);
            } else {
                fill = RGB(245, 70, 52);
                bdr  = RGB(255, 125, 105);
            }
        }
        DrawBox(m_dibDC, seg, fill, bdr, 5);
    }

    // 2) Speed & Perf Readout (left panel y = 42..162)
    drawCardBox({ 18, 42, 314, 162 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
    wchar_t spdBuf[32] = {};
    if (tel.valid) {
        swprintf_s(spdBuf, L"%d", std::clamp(tel.displaySpeedKmh, 0, 999));
    } else {
        wcscpy_s(spdBuf, L"---");
    }
    drawTxt(m_fontSpeed, { 26, 44, 232, 134 }, spdBuf,
            tel.isTurbo ? RGB(105, 235, 255) : RGB(244, 249, 255),
            DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
    drawTxt(m_fontTitle, { 238, 66, 308, 96 }, ru ? L"КМ/Ч" : L"KM/H",
            RGB(145, 185, 215), DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    if (showPerfStats) {
        wchar_t perfBuf[48] = {};
        swprintf_s(perfBuf, L"%d FPS  •  %.1f ms",
                   static_cast<int>(std::lround((std::max)(fps, 0.0f))),
                   (std::max)(frameMs, 0.0f));
        COLORREF perfCol = (fps >= 70.0f) ? RGB(95, 238, 165)
                         : ((fps >= 45.0f) ? RGB(248, 206, 75) : RGB(255, 105, 95));
        drawTxt(m_fontSmall, { 30, 132, 304, 156 }, perfBuf,
                perfCol, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    } else if (tel.carModelName[0] != '\0') {
        std::wstring mW(tel.carModelName, tel.carModelName + strlen(tel.carModelName));
        drawTxt(m_fontSmall, { 30, 132, 304, 156 }, mW.c_str(),
                RGB(115, 165, 205), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    }

    // 3) Gear & RPM Box (right panel y = 42..162)
    drawCardBox({ 324, 42, 494, 162 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
    wchar_t gearBuf[16] = {};
    COLORREF gearCol = RGB(230, 244, 255);
    if (!tel.valid) {
        wcscpy_s(gearBuf, L"-");
        gearCol = RGB(120, 145, 170);
    } else if (tel.engineGear <= 0) {
        wcscpy_s(gearBuf, (tel.speedMs < -0.5f) ? L"R" : L"N");
        gearCol = (tel.speedMs < -0.5f) ? RGB(255, 155, 65) : RGB(150, 175, 205);
    } else {
        swprintf_s(gearBuf, L"%d", tel.engineGear);
        gearCol = (rpmNorm > 0.88f) ? RGB(255, 100, 82) : RGB(125, 224, 255);
    }
    drawTxt(m_fontGear, { 326, 44, 492, 126 }, gearBuf, gearCol,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    wchar_t rpmBuf[32] = {};
    swprintf_s(rpmBuf, L"%d RPM", tel.valid ? static_cast<int>(std::lround(tel.engineRpm)) : 0);
    drawTxt(m_fontSmall, { 330, 130, 488, 156 }, rpmBuf,
            RGB(155, 185, 215), DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    // 4) Bottom Strip: Steer bar, Gas/Brake bars, and Status Pills
    // Steer bar (y = 170..182)
    DrawBox(m_dibDC, { 18, 170, 494, 182 }, RGB(16, 24, 36), RGB(40, 58, 84), 4);
    const int midX = (18 + 494) / 2;
    if (tel.valid && std::fabs(tel.inputSteer) > 0.02f) {
        // ManiaPlanet InputSteer: -1 = left, +1 = right
        const int halfSpan = (494 - 18) / 2 - 4;
        const int dx = static_cast<int>(std::lround(std::clamp(tel.inputSteer, -1.0f, 1.0f) * static_cast<float>(halfSpan)));
        RECT stFill{ (dx < 0) ? (midX + dx) : midX, 172, (dx < 0) ? midX : (midX + dx), 180 };
        if (stFill.right > stFill.left) {
            DrawBox(m_dibDC, stFill, RGB(52, 205, 255), RGB(110, 232, 255), 3);
        }
    }
    DrawBox(m_dibDC, { midX - 2, 169, midX + 2, 183 }, RGB(220, 238, 255), RGB(220, 238, 255), 1);

    // Gas / Brake + Pills (y = 190..216 when repositioning, else 192..234)
    const int rowBot = repositioning ? 216 : 234;
    {
        RECT gasBg{ 18, 190, 146, (rowBot + 190) / 2 - 1 };
        RECT brkBg{ 18, (rowBot + 190) / 2 + 2, 146, rowBot };
        DrawBox(m_dibDC, gasBg, RGB(18, 28, 38), RGB(40, 62, 76), 4);
        DrawBox(m_dibDC, brkBg, RGB(28, 18, 24), RGB(76, 40, 48), 4);
        if (tel.valid && tel.inputGas > 0.02f) {
            int w = static_cast<int>(std::lround(static_cast<float>(gasBg.right - gasBg.left - 4) * tel.inputGas));
            if (w > 2) DrawBox(m_dibDC, { gasBg.left + 2, gasBg.top + 2, gasBg.left + 2 + w, gasBg.bottom - 2 },
                               RGB(48, 214, 118), RGB(92, 248, 158), 3);
        }
        if (tel.valid && tel.isBraking) {
            DrawBox(m_dibDC, { brkBg.left + 2, brkBg.top + 2, brkBg.right - 2, brkBg.bottom - 2 },
                    RGB(238, 62, 62), RGB(255, 118, 118), 3);
        }
    }

    auto drawPill = [&](int x0, int x1, const wchar_t* txt, bool active, COLORREF fillOn, COLORREF bdrOn) {
        RECT pr{ x0, 190, x1, rowBot };
        DrawBox(m_dibDC, pr, active ? fillOn : RGB(20, 29, 42), active ? bdrOn : RGB(42, 58, 78), 6);
        DrawStr(m_dibDC, m_fontSmall, pr, txt, active ? RGB(248, 252, 255) : RGB(92, 112, 136),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };
    const bool driftOn = tel.valid && (tel.isSliding || tel.wheelsSkidding >= 2);
    const bool turboOn = tel.valid && tel.isTurbo;
    const bool airOn   = tel.valid && (tel.wheelsContact == 0);
    const bool offOn   = tel.valid && tel.offRoadSurface && (tel.wheelsContact > 0);
    drawPill(156, 236, L"DRIFT", driftOn, RGB(196, 108, 24),  RGB(255, 168, 62));
    drawPill(242, 322, L"TURBO", turboOn, RGB(24, 136, 188),  RGB(85, 224, 255));
    drawPill(328, 408, L"AIR",   airOn,   RGB(88, 92, 198),   RGB(150, 156, 255));
    drawPill(414, 494, L"OFFRD", offOn,   RGB(132, 86, 44),   RGB(205, 148, 88));

    drawReposBanner();
    ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_SPEED, bgOpacity, minimalStyle, false);
    return;
    }

    const ULONGLONG nowMs = GetTickCount64();
    const COLORREF frameBdr = repositioning ? RGB(56, 240, 148) : RGB(44, 122, 182);
    if (!minimalStyle && panelId != HUD_PANEL_SPLIT_BAR) {
        DrawBox(m_dibDC, { 1, 1, static_cast<LONG>(kWidth - 1), static_cast<LONG>(kHeight - 1) },
                RGB(12, 18, 28), frameBdr, 28);
    } else if (minimalStyle && repositioning && panelId != HUD_PANEL_SPLIT_BAR) {
        DrawBox(m_dibDC, { 2, 2, static_cast<LONG>(kWidth - 2), static_cast<LONG>(kHeight - 2) },
                RGB(1, 2, 3), RGB(56, 240, 148), 26);
    }

    auto drawHeader = [&](const wchar_t* title, const wchar_t* badgeText, COLORREF badgeFill, COLORREF badgeBdr, COLORREF badgeFg) {
        if (!minimalStyle) {
            DrawBox(m_dibDC, { 14, 12, static_cast<LONG>(kWidth - 14), 44 }, RGB(20, 32, 48), RGB(40, 68, 98), 8);
            DrawStr(m_dibDC, m_fontTitle, { 26, 12, 336, 44 }, title, RGB(145, 224, 255),
                    DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            DrawBox(m_dibDC, { 344, 16, static_cast<LONG>(kWidth - 20), 40 }, badgeFill, badgeBdr, 6);
            DrawStr(m_dibDC, m_fontSmall, { 346, 16, static_cast<LONG>(kWidth - 22), 40 }, badgeText, badgeFg,
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        } else {
            drawTxt(m_fontSmall, { 22, 14, 336, 40 }, title, RGB(145, 224, 255),
                    DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            drawTxt(m_fontSmall, { 340, 14, static_cast<LONG>(kWidth - 20), 40 }, badgeText, badgeFg,
                    DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
        }
    };

    if (panelId == HUD_PANEL_TIMER) {
        const bool isCountdown = hud.valid && (hud.raceState == 0) && (hud.curRaceTimeMs < 0);
        const bool isGoFlash   = hud.valid && (hud.raceState == 1) && (hud.curRaceTimeMs >= 0 && hud.curRaceTimeMs < 950);
        const bool isFinished  = hud.valid && (hud.raceState >= 2);

        wchar_t badgeBuf[32] = {};
        COLORREF bFill = RGB(24, 48, 72), bBdr = RGB(62, 168, 228), bFg = RGB(195, 238, 255);
        if (!hud.valid) {
            wcscpy_s(badgeBuf, ru ? L"ОЖИДАНИЕ" : L"STANDBY");
            bFill = RGB(30, 36, 46); bBdr = RGB(68, 82, 102); bFg = RGB(150, 165, 185);
        } else if (isCountdown) {
            wcscpy_s(badgeBuf, ru ? L"ОТСЧЁТ" : L"COUNTDOWN");
            bFill = RGB(92, 56, 18); bBdr = RGB(245, 178, 52); bFg = RGB(255, 230, 150);
        } else if (isFinished) {
            wcscpy_s(badgeBuf, ru ? L"ФИНИШ" : L"FINISHED");
            bFill = RGB(18, 76, 44); bBdr = RGB(56, 240, 148); bFg = RGB(195, 255, 220);
        } else if (hud.isLapRace) {
            swprintf_s(badgeBuf, ru ? L"КРУГ %d / %d" : L"LAP %d / %d", hud.curLap, hud.totalLaps);
        } else {
            wcscpy_s(badgeBuf, ru ? L"ЗАЕЗД" : L"RACING");
        }
        drawHeader(ru ? L"ТАЙМЕР ЗАЕЗДА" : L"RACE TIMER", badgeBuf, bFill, bBdr, bFg);

        const int heroBot = 162;
        drawCardBox({ 18, 52, static_cast<LONG>(kWidth - 18), heroBot }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        if (isCountdown) {
            const int secLeft = (std::max)(1, (-hud.curRaceTimeMs + 999) / 1000);
            wchar_t cdBuf[16] = {};
            swprintf_s(cdBuf, L"%d", secLeft);
            COLORREF cdCol = (secLeft == 1) ? RGB(255, 105, 82) : RGB(255, 210, 68);
            drawTxt(m_fontSpeed, { 24, 54, static_cast<LONG>(kWidth - 24), 132 }, cdBuf, cdCol,
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            drawTxt(m_fontSmall, { 24, 132, static_cast<LONG>(kWidth - 24), 156 },
                    ru ? L"ПРИГОТОВЬТЕСЬ К СТАРТУ" : L"GET READY",
                    RGB(240, 215, 150), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        } else if (isGoFlash) {
            drawTxt(m_fontSpeed, { 24, 54, static_cast<LONG>(kWidth - 24), 132 }, L"GO!",
                    RGB(75, 245, 145), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            wchar_t tBuf[32] = {};
            FormatRaceTimeW(hud.curRaceTimeMs, tBuf, 32);
            drawTxt(m_fontSmall, { 24, 132, static_cast<LONG>(kWidth - 24), 156 }, tBuf,
                    RGB(175, 250, 210), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        } else {
            wchar_t tBuf[32] = {};
            FormatRaceTimeW(hud.valid ? hud.curRaceTimeMs : -1, tBuf, 32);
            drawTxt(m_fontChrono, { 24, 58, static_cast<LONG>(kWidth - 24), 130 }, tBuf,
                    isFinished ? RGB(85, 248, 158) : RGB(244, 249, 255),
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);

            wchar_t subBuf[64] = {};
            COLORREF subCol = RGB(135, 175, 210);
            if (hud.valid && hud.isLapRace && hud.curLap > 1 && hud.curLapTimeMs >= 0) {
                wchar_t lapBuf[32] = {};
                FormatRaceTimeW(hud.curLapTimeMs, lapBuf, 32);
                swprintf_s(subBuf, ru ? L"ТЕКУЩИЙ КРУГ: %s" : L"CURRENT LAP: %s", lapBuf);
                subCol = RGB(95, 224, 255);
            } else if (hud.valid && hud.bestRaceTimeMs > 0) {
                wchar_t pbBuf[32] = {};
                FormatRaceTimeW(hud.bestRaceTimeMs, pbBuf, 32);
                swprintf_s(subBuf, ru ? L"ЛИЧНЫЙ РЕКОРД: %s" : L"PERSONAL BEST: %s", pbBuf);
                subCol = RGB(125, 215, 255);
            } else {
                wcscpy_s(subBuf, ru ? L"РЕКОРД ТРАССЫ: --:--.--" : L"PERSONAL BEST: --:--.--");
            }
            drawTxt(m_fontSmall, { 24, 132, static_cast<LONG>(kWidth - 24), 156 }, subBuf,
                    subCol, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        const int botY0 = 170;
        const int botY1 = repositioning ? 214 : 238;
        const int colW = 152;
        for (int i = 0; i < 3; ++i) {
            const int x0 = 18 + i * (colW + 10);
            RECT r{ x0, botY0, x0 + colW, botY1 };
            drawCardBox(r, RGB(17, 26, 40), RGB(34, 54, 80), 8);
            wchar_t lbl[24] = {};
            wchar_t val[32] = {};
            COLORREF valCol = RGB(230, 242, 255);
            if (i == 0) {
                wcscpy_s(lbl, ru ? L"КРУГ" : L"LAP");
                if (!hud.valid) wcscpy_s(val, L"-");
                else if (hud.isLapRace) swprintf_s(val, L"%d / %d", hud.curLap, hud.totalLaps);
                else wcscpy_s(val, ru ? L"1 / 1" : L"SPRINT");
            } else if (i == 1) {
                wcscpy_s(lbl, ru ? L"РЕКОРД" : L"BEST");
                FormatRaceTimeW(hud.valid ? hud.bestRaceTimeMs : -1, val, 32);
                valCol = (hud.bestRaceTimeMs > 0) ? RGB(95, 224, 255) : RGB(130, 150, 175);
            } else {
                wcscpy_s(lbl, ru ? L"РЕСПАВН" : L"RESPAWN");
                swprintf_s(val, L"%d", hud.valid ? hud.nbRespawns : 0);
                valCol = (hud.valid && hud.nbRespawns > 0) ? RGB(255, 185, 85) : RGB(150, 225, 175);
            }
            const int mid = (botY0 + botY1) / 2;
            drawTxt(m_fontSmall, { r.left + 6, botY0 + 2, r.right - 6, mid }, lbl,
                    RGB(125, 158, 192), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            drawTxt(m_fontRow, { r.left + 6, mid - 2, r.right - 6, botY1 - 2 }, val,
                    valCol, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        drawReposBanner();
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_TIMER, bgOpacity, minimalStyle, false);
        return;
    }

    if (panelId == HUD_PANEL_CHECKPOINTS) {
        const bool flashActive = hud.valid && (hud.lastCpCrossMs != 0) && ((nowMs - hud.lastCpCrossMs) < 3000ULL);
        const bool faster = hud.hasSplitDelta && (hud.lastCpDeltaMs <= 0);

        wchar_t badgeBuf[32] = {};
        COLORREF bFill = RGB(24, 48, 72), bBdr = RGB(62, 168, 228), bFg = RGB(195, 238, 255);
        if (flashActive) {
            wcscpy_s(badgeBuf, ru ? L"НОВЫЙ СПЛИТ" : L"SPLIT");
            if (hud.hasSplitDelta) {
                bFill = faster ? RGB(14, 74, 88) : RGB(96, 26, 32);
                bBdr  = faster ? RGB(56, 232, 255) : RGB(255, 88, 88);
                bFg   = faster ? RGB(195, 252, 255) : RGB(255, 200, 200);
            }
        } else if (hud.valid && hud.totalCheckpoints > 0) {
            const int pct = std::clamp((hud.curCpIndex * 100) / hud.totalCheckpoints, 0, 100);
            swprintf_s(badgeBuf, L"%d%%", pct);
        } else {
            wcscpy_s(badgeBuf, L"CP");
        }
        drawHeader(ru ? L"ЧЕКПОИНТЫ И СПЛИТ" : L"CHECKPOINTS & SPLIT", badgeBuf, bFill, bBdr, bFg);

        // Left: CP Counter
        drawCardBox({ 18, 52, 240, 158 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        wchar_t cpBuf[32] = {};
        if (!hud.valid) {
            wcscpy_s(cpBuf, L"-- / --");
        } else if (hud.totalCheckpoints > 0) {
            swprintf_s(cpBuf, L"%d / %d", hud.curCpIndex, hud.totalCheckpoints);
        } else {
            swprintf_s(cpBuf, L"%d / --", hud.curCpIndex);
        }
        drawTxt(m_fontSmall, { 24, 56, 234, 78 },
                ru ? L"ПРОЙДЕНО CP" : L"CHECKPOINT", RGB(135, 175, 210),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        drawTxt(m_fontChrono, { 24, 76, 234, 152 }, cpBuf, RGB(244, 249, 255),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        // Right: Split Delta & Last CP Time
        COLORREF splitFill = RGB(17, 26, 40);
        COLORREF splitBdr  = RGB(34, 54, 80);
        if (flashActive && hud.hasSplitDelta) {
            splitFill = faster ? RGB(16, 48, 62) : RGB(56, 20, 26);
            splitBdr  = faster ? RGB(56, 232, 255) : RGB(255, 88, 88);
        }
        if (!minimalStyle || (flashActive && hud.hasSplitDelta)) {
            DrawBox(m_dibDC, { 250, 52, static_cast<LONG>(kWidth - 18), 158 }, splitFill, splitBdr, 12);
        }

        wchar_t deltaBuf[32] = {};
        COLORREF deltaCol = RGB(145, 170, 195);
        if (hud.valid && hud.hasSplitDelta) {
            FormatSplitDeltaW(hud.lastCpDeltaMs, deltaBuf, 32);
            deltaCol = faster ? RGB(68, 242, 255) : RGB(255, 102, 102);
        } else {
            wcscpy_s(deltaBuf, L"--.--");
        }
        drawTxt(m_fontSmall, { 256, 56, static_cast<LONG>(kWidth - 24), 78 },
                ru ? L"РАЗНИЦА С PB" : L"SPLIT DELTA", RGB(135, 175, 210),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        drawTxt(m_fontChrono, { 256, 74, static_cast<LONG>(kWidth - 24), 132 }, deltaBuf, deltaCol,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        wchar_t cpTimeBuf[48] = {};
        if (hud.valid && hud.lastCpTimeMs >= 0) {
            wchar_t tStr[32] = {};
            FormatRaceTimeW(hud.lastCpTimeMs, tStr, 32);
            swprintf_s(cpTimeBuf, L"CP: %s", tStr);
        } else {
            wcscpy_s(cpTimeBuf, L"CP: --:--.--");
        }
        drawTxt(m_fontSmall, { 256, 132, static_cast<LONG>(kWidth - 24), 154 }, cpTimeBuf,
                RGB(185, 212, 238), DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        // Progress Bar (y = 168..212 or 168..236)
        const int barY0 = 168;
        const int barY1 = repositioning ? 212 : 236;
        drawCardBox({ 18, barY0, static_cast<LONG>(kWidth - 18), barY1 }, RGB(17, 26, 40), RGB(34, 54, 80), 8);
        if (hud.valid && hud.totalCheckpoints > 0) {
            const int segs = (std::min)(hud.totalCheckpoints, 20);
            const int availW = static_cast<int>(kWidth) - 52;
            const int gap = 4;
            const int segW = (std::max)(6, (availW - (segs - 1) * gap) / segs);
            const int startX = 26 + (availW - (segs * segW + (segs - 1) * gap)) / 2;
            const int filled = std::clamp(
                (hud.curCpIndex * segs + hud.totalCheckpoints / 2) / hud.totalCheckpoints,
                (hud.curCpIndex > 0) ? 1 : 0, segs);
            for (int s = 0; s < segs; ++s) {
                const int sx0 = startX + s * (segW + gap);
                RECT sr{ sx0, barY0 + 9, sx0 + segW, barY1 - 9 };
                const bool on = (s < filled);
                DrawBox(m_dibDC, sr,
                        on ? RGB(42, 208, 138) : RGB(28, 40, 58),
                        on ? RGB(95, 252, 182) : RGB(46, 66, 92), 4);
            }
        } else {
            drawTxt(m_fontSmall, { 24, barY0, static_cast<LONG>(kWidth - 24), barY1 },
                    ru ? L"ОЖИДАНИЕ ЧЕКПОИНТА..." : L"AWAITING CHECKPOINT...",
                    RGB(120, 150, 182), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        drawReposBanner();
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_CHECKPOINTS, bgOpacity, minimalStyle, false);
        return;
    }

    // HUD_PANEL_RANK: Rank, Personal Best, Prev Race & Medal Targets
    if (panelId == HUD_PANEL_RANK) {
        const bool isOnline = hud.valid && (hud.playerCount > 1);
        drawHeader(ru ? L"МЕСТО И МЕДАЛИ" : L"RANK & MEDALS",
                   isOnline ? (ru ? L"ОНЛАЙН" : L"ONLINE") : (ru ? L"СОЛО" : L"SOLO"),
                   RGB(24, 48, 72), RGB(62, 168, 228), RGB(195, 238, 255));

        // Left: Live Position
        drawCardBox({ 18, 52, 198, 162 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        drawTxt(m_fontSmall, { 24, 56, 192, 76 },
                ru ? L"ПОЗИЦИЯ" : L"POSITION", RGB(135, 175, 210),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        wchar_t rankBuf[24] = {};
        COLORREF rankCol = RGB(230, 242, 255);
        if (hud.valid && hud.rank > 0) {
            swprintf_s(rankBuf, L"#%d", hud.rank);
            if (hud.rank == 1) rankCol = RGB(255, 214, 72);
            else if (hud.rank <= 3) rankCol = RGB(125, 232, 255);
        } else {
            wcscpy_s(rankBuf, L"--");
            rankCol = RGB(125, 148, 176);
        }
        drawTxt(m_fontGear, { 24, 74, 192, 134 }, rankBuf, rankCol,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        wchar_t cntBuf[32] = {};
        if (hud.valid && hud.playerCount > 0) {
            swprintf_s(cntBuf, ru ? L"ИЗ %d" : L"OF %d", hud.playerCount);
        } else {
            wcscpy_s(cntBuf, L"---");
        }
        drawTxt(m_fontSmall, { 24, 134, 192, 156 }, cntBuf, RGB(145, 180, 212),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        // Right: Best PB & Prev Race
        drawCardBox({ 208, 52, static_cast<LONG>(kWidth - 18), 162 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        wchar_t pbStr[32] = {}, prevStr[32] = {};
        FormatRaceTimeW(hud.valid ? hud.bestRaceTimeMs : -1, pbStr, 32);
        FormatRaceTimeW(hud.valid ? hud.prevRaceTimeMs : -1, prevStr, 32);

        drawTxt(m_fontSmall, { 222, 62, 340, 86 },
                ru ? L"ЛУЧШЕЕ (PB):" : L"BEST (PB):", RGB(135, 175, 210),
                DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        drawTxt(m_fontMed, { 222, 82, static_cast<LONG>(kWidth - 28), 114 }, pbStr,
                (hud.bestRaceTimeMs > 0) ? RGB(95, 232, 255) : RGB(135, 155, 180),
                DT_SINGLELINE | DT_RIGHT | DT_VCENTER);

        if (!minimalStyle) {
            DrawBox(m_dibDC, { 222, 118, static_cast<LONG>(kWidth - 28), 119 }, RGB(36, 54, 78), RGB(36, 54, 78), 0);
        }

        drawTxt(m_fontSmall, { 222, 126, 340, 154 },
                ru ? L"ПРОШЛЫЙ:" : L"PREVIOUS:", RGB(135, 175, 210),
                DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        drawTxt(m_fontTitle, { 340, 126, static_cast<LONG>(kWidth - 28), 154 }, prevStr,
                RGB(210, 226, 244), DT_SINGLELINE | DT_RIGHT | DT_VCENTER);

        // Bottom 4 Medal Pills (y = 170..214 or 170..236)
        const int medY0 = 170;
        const int medY1 = repositioning ? 214 : 236;
        struct MedalDef { const wchar_t* tag; int32_t targetMs; COLORREF fillOn; COLORREF bdrOn; COLORREF fgOn; };
        const MedalDef medals[4] = {
            { ru ? L"АВТОР"  : L"AUTHOR", hud.authorTimeMs, RGB(18, 86, 52),  RGB(65, 245, 152), RGB(195, 255, 222) },
            { ru ? L"ЗОЛОТО" : L"GOLD",   hud.goldTimeMs,   RGB(108, 82, 18), RGB(255, 210, 62), RGB(255, 244, 188) },
            { ru ? L"СЕРЕБ." : L"SILVER", hud.silverTimeMs, RGB(58, 72, 88),  RGB(185, 208, 230),RGB(235, 246, 255) },
            { ru ? L"БРОНЗА" : L"BRONZE", hud.bronzeTimeMs, RGB(88, 52, 28),  RGB(214, 138, 82), RGB(255, 222, 195) },
        };
        const int medW = 113;
        const int medMid = (medY0 + medY1) / 2;
        for (int i = 0; i < 4; ++i) {
            const int mx0 = 18 + i * (medW + 10);
            RECT mr{ mx0, medY0, mx0 + medW, medY1 };
            const bool unlocked = hud.valid && (hud.bestRaceTimeMs > 0) &&
                                  (medals[i].targetMs > 0) && (hud.bestRaceTimeMs <= medals[i].targetMs);
            if (!minimalStyle || unlocked) {
                DrawBox(m_dibDC, mr,
                        unlocked ? medals[i].fillOn : RGB(17, 26, 40),
                        unlocked ? medals[i].bdrOn  : RGB(38, 56, 78), 8);
            }
            drawTxt(m_fontSmall, { mr.left + 4, medY0 + 2, mr.right - 4, medMid }, medals[i].tag,
                    unlocked ? medals[i].fgOn : RGB(120, 148, 178),
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            wchar_t mtStr[24] = {};
            FormatRaceTimeW((hud.valid && medals[i].targetMs > 0) ? medals[i].targetMs : -1, mtStr, 24);
            drawTxt(m_fontSmall, { mr.left + 4, medMid - 2, mr.right - 4, medY1 - 2 }, mtStr,
                    unlocked ? RGB(248, 252, 255) : RGB(155, 178, 204),
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        drawReposBanner();
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_RANK, bgOpacity, minimalStyle, false);
        return;
    }

    if (panelId == HUD_PANEL_WHEELS) {
        const wchar_t* surfW = tel.valid ? GetSurfaceNameW(tel.primarySurfaceMat, ru) : (ru ? L"ОЖИДАНИЕ" : L"STANDBY");
        const bool airborne = tel.valid && (tel.wheelsContact == 0);
        const bool skidding = tel.valid && (tel.wheelsSkidding > 0 || tel.maxWheelSlip > 0.25f);
        drawHeader(ru ? L"КОЛЁСА И СЦЕПЛЕНИЕ" : L"WHEELS & GRIP", surfW,
                   airborne ? RGB(64, 68, 138) : (skidding ? RGB(132, 68, 20) : RGB(20, 62, 48)),
                   airborne ? RGB(145, 152, 255) : (skidding ? RGB(255, 168, 62) : RGB(62, 224, 145)),
                   RGB(235, 248, 255));

        // Left: Top-down chassis + 4 tires (FL, FR, RL, RR)
        drawCardBox({ 18, 52, 254, 184 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        DrawBox(m_dibDC, { 112, 66, 160, 170 }, RGB(26, 40, 58), RGB(54, 84, 118), 10);
        const wchar_t* posLbl[4] = {
            ru ? L"ЛП" : L"FL", ru ? L"ПП" : L"FR",
            ru ? L"ЛЗ" : L"RL", ru ? L"ПЗ" : L"RR"
        };
        const RECT tireRc[4] = {
            { 34, 60, 102, 112 }, { 170, 60, 238, 112 },
            { 34, 124, 102, 176 }, { 170, 124, 238, 176 }
        };
        for (int wi = 0; wi < 4; ++wi) {
            const WheelTelemetry& w = tel.wheels[wi];
            COLORREF tFill = RGB(22, 30, 42);
            COLORREF tBdr  = RGB(68, 86, 112);
            COLORREF tFg   = RGB(130, 152, 176);
            wchar_t stateStr[16] = {};
            if (!tel.valid || !w.contact) {
                wcscpy_s(stateStr, L"AIR");
            } else if (w.slipCoef > 0.45f || w.skidding) {
                tFill = RGB(148, 28, 32);
                tBdr  = RGB(255, 92, 85);
                tFg   = RGB(255, 228, 228);
                swprintf_s(stateStr, L"%.0f%%", (std::min)(99.0f, w.slipCoef * 100.0f));
            } else if (w.slipCoef > 0.08f) {
                tFill = RGB(154, 96, 18);
                tBdr  = RGB(255, 198, 62);
                tFg   = RGB(255, 242, 200);
                swprintf_s(stateStr, L"%.0f%%", w.slipCoef * 100.0f);
            } else {
                tFill = RGB(18, 112, 64);
                tBdr  = RGB(65, 240, 148);
                tFg   = RGB(215, 255, 232);
                wcscpy_s(stateStr, L"OK");
            }
            DrawBox(m_dibDC, tireRc[wi], tFill, tBdr, 8);
            DrawStr(m_dibDC, m_fontSmall, { tireRc[wi].left + 4, tireRc[wi].top + 2, tireRc[wi].right - 4, tireRc[wi].top + 24 },
                    posLbl[wi], tFg, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            DrawStr(m_dibDC, m_fontSmall, { tireRc[wi].left + 4, tireRc[wi].top + 22, tireRc[wi].right - 4, tireRc[wi].bottom - 2 },
                    stateStr, RGB(248, 252, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        // Right: Surface & Contact Summary
        drawCardBox({ 264, 52, static_cast<LONG>(kWidth - 18), 184 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        wchar_t contactBuf[32] = {};
        swprintf_s(contactBuf, ru ? L"КОНТАКТ: %d / 4" : L"CONTACT: %d / 4", tel.valid ? tel.wheelsContact : 0);
        drawTxt(m_fontSmall, { 276, 62, static_cast<LONG>(kWidth - 28), 86 }, contactBuf,
                RGB(145, 185, 218), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        drawTxt(m_fontTitle, { 274, 88, static_cast<LONG>(kWidth - 26), 124 }, surfW,
                RGB(242, 249, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        wchar_t slipBuf[32] = {};
        const int slipPct = tel.valid ? std::clamp(static_cast<int>(std::lround(tel.maxWheelSlip * 100.0f)), 0, 100) : 0;
        swprintf_s(slipBuf, ru ? L"ПРОБУКСОВКА: %d%%" : L"PEAK SLIP: %d%%", slipPct);
        COLORREF slipCol = (slipPct > 45) ? RGB(255, 105, 95)
                         : ((slipPct > 12) ? RGB(255, 206, 72) : RGB(88, 238, 156));
        drawTxt(m_fontSmall, { 276, 134, static_cast<LONG>(kWidth - 28), 166 }, slipBuf,
                slipCol, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        // Bottom slip gauge (y = 192..214 or 192..234)
        const int gY1 = repositioning ? 214 : 234;
        DrawBox(m_dibDC, { 18, 192, static_cast<LONG>(kWidth - 18), gY1 }, RGB(16, 24, 36), RGB(40, 58, 84), 6);
        const float slipFrac = std::clamp(tel.valid ? tel.maxWheelSlip : 0.0f, 0.0f, 1.0f);
        const int gw = static_cast<int>(std::lround(static_cast<float>(kWidth - 40) * slipFrac));
        if (gw > 4) {
            COLORREF gFill = (slipFrac > 0.45f) ? RGB(238, 62, 62)
                           : ((slipFrac > 0.12f) ? RGB(238, 178, 42) : RGB(48, 214, 128));
            DrawBox(m_dibDC, { 20, 195, 20 + gw, gY1 - 3 }, gFill, RGB(240, 248, 255), 4);
        }

        drawReposBanner();
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_WHEELS, bgOpacity, minimalStyle, false);
        return;
    }

    if (panelId == HUD_PANEL_COMPASS) {
        const bool preview = repositioning || !hud.valid || !hud.hasCompassTarget;
        const bool toFin = preview ? false : hud.compassTargetIsFinish;
        drawHeader(ru ? L"КОМПАС ТРАССЫ" : L"WAYPOINT COMPASS",
                   toFin ? (ru ? L"ФИНИШ" : L"FINISH") : (ru ? L"СЛЕД. CP" : L"NEXT CP"),
                   toFin ? RGB(18, 76, 44) : RGB(24, 48, 72),
                   toFin ? RGB(56, 240, 148) : RGB(62, 168, 228),
                   RGB(220, 248, 255));

        const int dialY0 = 54;
        const int dialY1 = repositioning ? 214 : 236;
        drawCardBox({ 18, dialY0, 228, dialY1 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        const int cx = 123;
        const int cy = (dialY0 + dialY1) / 2;
        const int rad = repositioning ? 68 : 76;

        HGDIOBJ oldPen = SelectObject(m_dibDC, GetStockObject(DC_PEN));
        HGDIOBJ oldBr  = SelectObject(m_dibDC, GetStockObject(DC_BRUSH));
        SetDCPenColor(m_dibDC, toFin ? RGB(56, 240, 148) : RGB(62, 168, 228));
        SetDCBrushColor(m_dibDC, minimalStyle ? RGB(10, 16, 24) : RGB(14, 22, 34));
        Ellipse(m_dibDC, cx - rad, cy - rad, cx + rad, cy + rad);

        const float ang = preview ? 0.38f : hud.compassBearingRad;
        const float fx = std::sin(ang);
        const float fy = -std::cos(ang);
        const float rx = std::cos(ang);
        const float ry = std::sin(ang);
        const float tipL = static_cast<float>(rad - 14);
        const float backL = static_cast<float>(rad) * 0.44f;
        const float wingW = static_cast<float>(rad) * 0.38f;
        POINT tri[3] = {
            { cx + static_cast<LONG>(std::lround(fx * tipL)),
              cy + static_cast<LONG>(std::lround(fy * tipL)) },
            { cx + static_cast<LONG>(std::lround(-fx * backL - rx * wingW)),
              cy + static_cast<LONG>(std::lround(-fy * backL - ry * wingW)) },
            { cx + static_cast<LONG>(std::lround(-fx * backL + rx * wingW)),
              cy + static_cast<LONG>(std::lround(-fy * backL + ry * wingW)) }
        };
        SetDCPenColor(m_dibDC, RGB(240, 250, 255));
        SetDCBrushColor(m_dibDC, toFin ? RGB(56, 240, 148) : RGB(68, 216, 255));
        Polygon(m_dibDC, tri, 3);
        SelectObject(m_dibDC, oldBr);
        SelectObject(m_dibDC, oldPen);

        drawCardBox({ 238, dialY0, static_cast<LONG>(kWidth - 18), dialY1 }, RGB(17, 26, 40), RGB(34, 54, 80), 12);
        wchar_t tgtBuf[40] = {};
        if (preview) {
            wcscpy_s(tgtBuf, ru ? L"CP 1 (ПРЕДПРОСМ.)" : L"CP 1 (PREVIEW)");
        } else if (toFin) {
            wcscpy_s(tgtBuf, ru ? L"ДО ФИНИША" : L"TO FINISH");
        } else if (hud.totalCheckpoints > 0) {
            swprintf_s(tgtBuf, ru ? L"ЧЕКПОИНТ %d / %d" : L"CHECKPOINT %d / %d",
                       (std::min)(hud.curCpIndex + 1, hud.totalCheckpoints), hud.totalCheckpoints);
        } else {
            wcscpy_s(tgtBuf, ru ? L"ЧЕКПОИНТ" : L"CHECKPOINT");
        }
        drawTxt(m_fontSmall, { 248, dialY0 + 8, static_cast<LONG>(kWidth - 28), dialY0 + 34 },
                tgtBuf, RGB(145, 185, 218), DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        const float distM = preview ? 148.0f : (std::max)(0.0f, hud.compassDistMeters);
        wchar_t distBuf[32] = {};
        if (distM >= 1000.0f) {
            swprintf_s(distBuf, ru ? L"%.2f км" : L"%.2f km", distM / 1000.0f);
        } else {
            swprintf_s(distBuf, ru ? L"%d м" : L"%d m", static_cast<int>(std::lround(distM)));
        }
        drawTxt(m_fontChrono, { 248, dialY0 + 34, static_cast<LONG>(kWidth - 28), dialY0 + 114 },
                distBuf, toFin ? RGB(95, 248, 165) : RGB(244, 249, 255),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        const float dY = preview ? 8.0f : hud.compassDeltaY;
        wchar_t elevBuf[32] = {};
        COLORREF elevCol = RGB(115, 232, 168);
        if (dY > 2.5f) {
            swprintf_s(elevBuf, ru ? L"▲ +%d м ВЫШЕ" : L"▲ +%d m UP", static_cast<int>(std::lround(dY)));
            elevCol = RGB(255, 206, 78);
        } else if (dY < -2.5f) {
            swprintf_s(elevBuf, ru ? L"▼ %d м НИЖЕ" : L"▼ %d m DOWN", static_cast<int>(std::lround(dY)));
            elevCol = RGB(85, 224, 255);
        } else {
            wcscpy_s(elevBuf, ru ? L"• НА ОДНОМ УРОВНЕ" : L"• SAME LEVEL");
        }
        drawTxt(m_fontTitle, { 248, dialY1 - 48, static_cast<LONG>(kWidth - 28), dialY1 - 12 },
                elevBuf, elevCol, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        drawReposBanner();
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_COMPASS, bgOpacity, minimalStyle, false);
        return;
    }

    // HUD_PANEL_SPLIT_BAR (6): Slim Pop-up Pill centered in [y=64..192, x=24..488]
    {
        const bool preview = repositioning || !hud.valid;
        const bool hasDelta = preview || hud.hasSplitDelta;
        const int32_t dMs = preview ? -380 : hud.lastCpDeltaMs;
        const bool faster = (dMs <= 0);
        COLORREF pillFill = hasDelta ? (faster ? RGB(14, 52, 68) : RGB(68, 22, 28)) : RGB(18, 28, 42);
        COLORREF pillBdr  = repositioning ? RGB(56, 240, 148)
                                          : (hasDelta ? (faster ? RGB(68, 242, 255) : RGB(255, 98, 92)) : RGB(62, 168, 228));
        if (!minimalStyle) {
            DrawBox(m_dibDC, { 26, 66, static_cast<LONG>(kWidth - 26), 190 }, pillFill, pillBdr, 22);
        } else if (repositioning) {
            DrawBox(m_dibDC, { 26, 66, static_cast<LONG>(kWidth - 26), 190 }, RGB(1, 2, 3), RGB(56, 240, 148), 22);
        }

        wchar_t cpTag[24] = {};
        if (preview) {
            wcscpy_s(cpTag, L"CP 2/5");
        } else if (hud.totalCheckpoints > 0) {
            swprintf_s(cpTag, L"CP %d/%d", hud.curCpIndex, hud.totalCheckpoints);
        } else {
            swprintf_s(cpTag, L"CP %d", hud.curCpIndex);
        }
        drawTxt(m_fontTitle, { 42, 78, 170, 178 }, cpTag, RGB(195, 232, 255),
                DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        wchar_t mainVal[32] = {};
        COLORREF mainCol = RGB(244, 249, 255);
        if (hasDelta) {
            FormatSplitDeltaW(dMs, mainVal, 32);
            mainCol = faster ? RGB(68, 242, 255) : RGB(255, 102, 102);
        } else {
            FormatRaceTimeW(hud.lastCpTimeMs, mainVal, 32);
        }
        drawTxt(m_fontChrono, { 164, 72, 372, 176 }, mainVal, mainCol,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        const wchar_t* subLbl = hasDelta
            ? (faster ? (ru ? L"БЫСТРЕЕ" : L"FASTER") : (ru ? L"МЕДЛЕН." : L"SLOWER"))
            : (ru ? L"СПЛИТ" : L"SPLIT");
        drawTxt(m_fontSmall, { 374, 78, static_cast<LONG>(kWidth - 38), 178 }, subLbl, mainCol,
                DT_SINGLELINE | DT_RIGHT | DT_VCENTER);

        if (repositioning) {
            RECT repSlim{ 48, 162, static_cast<LONG>(kWidth - 48), 184 };
            DrawBox(m_dibDC, repSlim, RGB(18, 68, 46), RGB(56, 240, 148), 6);
            DrawStr(m_dibDC, m_fontSmall, repSlim,
                    ru ? L"Grip: перенести • Стик: размер • B: готово"
                       : L"Grip: Move • Stick: Size • B: Done",
                    RGB(215, 255, 235), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
        ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_SPLIT_BAR, bgOpacity, minimalStyle, true);
    }
}

void VRCockpitOverlay::DrawEditorHintsCanvasLocked(EditorKind kind, bool ru, bool aIsMenu) {
    RECT fullRc{ 0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight) };
    HBRUSH bgBr = CreateSolidBrush(RGB(14, 21, 32));
    FillRect(m_dibDC, &fullRc, bgBr);
    DeleteObject(bgBr);

    DrawBox(m_dibDC, { 1, 1, static_cast<LONG>(kWidth - 1), static_cast<LONG>(kHeight - 1) },
            RGB(14, 21, 32), RGB(62, 168, 228), 24);
    DrawBox(m_dibDC, { 12, 10, static_cast<LONG>(kWidth - 12), 42 },
            RGB(22, 36, 54), RGB(44, 78, 114), 8);

    const bool isPainter = (kind == EDITOR_PAINTER);
    const wchar_t* title = isPainter
        ? (aIsMenu ? (ru ? L"Редактор авто (Удерж. A: Меню VR)" : L"Car Painter (Hold A: VR Menu)")
                   : (ru ? L"Редактор авто — управление VR" : L"Car Painter — VR Controls"))
        : (aIsMenu ? (ru ? L"Редактор карт (Удерж. A: Меню VR)" : L"Map Editor (Hold A: VR Menu)")
                   : (ru ? L"Редактор карт — управление VR" : L"Map Editor — VR Controls"));
    DrawStr(m_dibDC, m_fontTitle, { 22, 10, static_cast<LONG>(kWidth - 22), 42 }, title,
            RGB(135, 222, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);

    struct HintRow { const wchar_t* key; const wchar_t* desc; };
    const HintRow mapL[5] = {
        { ru ? L"П.Курок" : L"R-Trig",  ru ? L"Ставить / клик"  : L"Place / Click" },
        { ru ? L"Л.Курок" : L"L-Trig",  ru ? L"Удалить (X)"      : L"Delete (X)" },
        { L"A / B",                     ru ? L"Поворот / ПКМ"    : L"Rotate 90° / RMB" },
        { L"X / Y",                     ru ? L"Отмена / Повтор"  : L"Undo / Redo" },
        { L"L3 / R3",                   ru ? L"Центр / Режим UI" : L"Recenter / UI Mode" }
    };
    const HintRow mapR[5] = {
        { ru ? L"Л.Стик"   : L"L-Stick",  ru ? L"Движение"        : L"Move / Pan" },
        { ru ? L"П.Стик"   : L"R-Stick",  ru ? L"Орбита / наклон" : L"Orbit / Pitch" },
        { ru ? L"Grip+Стик": L"Grip+Stk", ru ? L"Высота / зум"    : L"Elev / Zoom" },
        { L"1 Grip",                      ru ? L"Тащить сцену"    : L"Drag World" },
        { L"2 Grips",                     ru ? L"Зум руками"      : L"Pinch Zoom" }
    };
    const HintRow paintL[5] = {
        { ru ? L"П.Курок" : L"R-Trig",  ru ? L"Красить / клик"     : L"Spray / Click" },
        { ru ? L"Л.Курок" : L"L-Trig",  ru ? L"Поворот +90°"       : L"Roll +90° (L-Grip:0)" },
        { L"A / B",                     ru ? L"Симметрия / Пипетка": L"Symmetry / Picker" },
        { L"X / Y",                     ru ? L"Отмена / Повтор"    : L"Undo / Redo" },
        { L"L3 / R3",                   ru ? L"Центр / Режим UI"   : L"Recenter / UI Mode" }
    };
    const HintRow paintR[5] = {
        { ru ? L"Л.Стик" : L"L-Stick", ru ? L"Орбита / зум"  : L"Orbit / Zoom" },
        { ru ? L"П.Стик" : L"R-Stick", ru ? L"Размер / угол" : L"Scale / Roll" },
        { L"R-Grip+R",                 ru ? L"Прозр. / блеск": L"Opacity / Shine" },
        { L"1 Grip",                   ru ? L"Крутить авто"  : L"Orbit Car" },
        { L"2 Grips",                  ru ? L"Масштаб (зум)" : L"Pinch Zoom" }
    };

    const HintRow* leftRows  = isPainter ? paintL : mapL;
    const HintRow* rightRows = isPainter ? paintR : mapR;

    for (int i = 0; i < 5; ++i) {
        int y = 50 + i * 39;
        RECT rL{ 14, y, 250, y + 34 };
        RECT rR{ 262, y, 498, y + 34 };
        DrawBox(m_dibDC, rL, RGB(20, 30, 44), RGB(34, 52, 74), 6);
        DrawBox(m_dibDC, rR, RGB(20, 30, 44), RGB(34, 52, 74), 6);

        DrawStr(m_dibDC, m_fontRow, { rL.left + 8, rL.top, rL.left + 96, rL.bottom },
                leftRows[i].key, RGB(95, 220, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        DrawStr(m_dibDC, m_fontSmall, { rL.left + 96, rL.top, rL.right - 6, rL.bottom },
                leftRows[i].desc, RGB(230, 240, 252), DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        DrawStr(m_dibDC, m_fontRow, { rR.left + 8, rR.top, rR.left + 96, rR.bottom },
                rightRows[i].key, RGB(95, 220, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        DrawStr(m_dibDC, m_fontSmall, { rR.left + 96, rR.top, rR.right - 6, rR.bottom },
                rightRows[i].desc, RGB(230, 240, 252), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    }

    ApplyRoundedCardAlphaAndUploadLocked(HUD_PANEL_COUNT);
}

void VRCockpitOverlay::BlitToRTV(int slot, ID3D11RenderTargetView* rtv, uint32_t targetW, uint32_t targetH, bool targetIsSrgb) {
    if (slot < 0 || slot >= kSlotCount) return;
    if (!m_context || !rtv || !m_vs || !m_ps || !m_slots[slot].tex || targetW == 0 || targetH == 0) return;

    OverlayStateBackup guard(m_context);

    const float clr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    m_context->ClearRenderTargetView(rtv, clr);
    m_context->OMSetRenderTargets(1, &rtv, nullptr);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(targetW);
    vp.Height = static_cast<float>(targetH);
    vp.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rs);

    const float bf[4] = { 0, 0, 0, 0 };
    D3D11Hook::CallOriginalOMSetBlendState(m_context, m_blendReplace, bf, 0xFFFFFFFFu);
    m_context->OMSetDepthStencilState(m_dss, 0);

    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_context->VSSetShader(m_vs, nullptr, 0);
    m_context->PSSetShader(m_ps, nullptr, 0);
    m_context->GSSetShader(nullptr, nullptr, 0);
    m_context->HSSetShader(nullptr, nullptr, 0);
    m_context->DSSetShader(nullptr, nullptr, 0);

    ID3D11ShaderResourceView* srv = targetIsSrgb ? m_slots[slot].srvSrgb : m_slots[slot].srvUnorm;
    m_context->PSSetShaderResources(0, 1, &srv);
    m_context->PSSetSamplers(0, 1, &m_sampler);

    m_context->Draw(3, 0);
}

bool VRCockpitOverlay::RenderRacePanelToRTV(int panelId,
                                            ID3D11RenderTargetView* targetRTV,
                                            uint32_t targetW, uint32_t targetH, bool targetIsSrgb,
                                            const VehicleTelemetry& tel,
                                            const RaceHudData& hud,
                                            bool ru, bool showPerfStats, float fps, float frameMs,
                                            bool repositioning,
                                            float bgOpacity,
                                            bool minimalStyle) {
    if (panelId < 0 || panelId >= HUD_PANEL_COUNT) return false;
    if (!targetRTV || targetW == 0 || targetH == 0) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    SlotCache& sc = m_slots[panelId];
    if (!m_device || !m_context || !sc.tex) return false;

    const ULONGLONG now = GetTickCount64();
    const int opacityPct = std::clamp(static_cast<int>(std::lround(bgOpacity * 100.0f)), 0, 100);
    const int targetMode = (panelId == HUD_PANEL_SPEED) ? 1 : (2 + panelId);
    int curA = 0, curB = 0, curC = 0;
    uint32_t curFlags = (showPerfStats ? 1u : 0u);
    if (panelId == HUD_PANEL_SPEED) {
        curA = tel.engineGear;
        curB = tel.wheelsContact;
        curC = tel.displaySpeedKmh;
        curFlags |= (tel.isTurbo ? 2u : 0u) | (tel.isSliding ? 4u : 0u) | (tel.offRoadSurface ? 8u : 0u);
    } else if (panelId == HUD_PANEL_TIMER) {
        curA = hud.raceState;
        curB = hud.curLap;
        curC = hud.nbRespawns;
        curFlags |= (hud.valid ? 2u : 0u) | (hud.isLapRace ? 4u : 0u);
    } else if (panelId == HUD_PANEL_CHECKPOINTS || panelId == HUD_PANEL_SPLIT_BAR) {
        curA = hud.curCpIndex;
        curB = hud.totalCheckpoints;
        curC = hud.lastCpDeltaMs;
        const bool flashActive = hud.valid && (hud.lastCpCrossMs != 0) && ((now - hud.lastCpCrossMs) < 3200ULL);
        curFlags |= (hud.valid ? 2u : 0u) | (hud.hasSplitDelta ? 4u : 0u) | (flashActive ? 8u : 0u);
    } else if (panelId == HUD_PANEL_WHEELS) {
        curA = tel.wheelsContact;
        curB = static_cast<int>(tel.primarySurfaceMat);
        curC = tel.wheelsSkidding;
        curFlags |= (tel.valid ? 2u : 0u) | (tel.offRoadSurface ? 4u : 0u);
    } else if (panelId == HUD_PANEL_COMPASS) {
        curA = hud.curCpIndex;
        curB = static_cast<int>(std::lround(hud.compassDistMeters));
        curC = static_cast<int>(std::lround(hud.compassBearingRad * 100.0f));
        curFlags |= (hud.valid ? 2u : 0u) | (hud.hasCompassTarget ? 4u : 0u) | (hud.compassTargetIsFinish ? 8u : 0u);
    } else {
        curA = hud.rank;
        curB = hud.playerCount;
        curC = hud.bestRaceTimeMs;
        curFlags |= (hud.valid ? 2u : 0u);
    }

    const bool discreteChanged =
        (sc.lastMode != targetMode) ||
        (curA != sc.lastIntA) ||
        (curB != sc.lastIntB) ||
        (curC != sc.lastIntC) ||
        (curFlags != sc.lastFlags) ||
        (repositioning != sc.lastRepos) ||
        (ru != sc.lastRu) ||
        (opacityPct != sc.lastOpacityPct) ||
        (minimalStyle != sc.lastMinimal);

    const ULONGLONG refreshMs =
        (panelId == HUD_PANEL_SPEED || panelId == HUD_PANEL_TIMER || panelId == HUD_PANEL_COMPASS) ? 33ULL
        : ((panelId == HUD_PANEL_WHEELS) ? 50ULL : 120ULL);
    if (discreteChanged || (now - sc.lastRedrawMs) >= refreshMs) {
        DrawRacePanelCanvasLocked(panelId, tel, hud, ru, showPerfStats, fps, frameMs, repositioning,
                                  bgOpacity, minimalStyle);
        sc.lastMode = targetMode;
        sc.lastRedrawMs = now;
        sc.lastIntA = curA;
        sc.lastIntB = curB;
        sc.lastIntC = curC;
        sc.lastFlags = curFlags;
        sc.lastRepos = repositioning;
        sc.lastRu = ru;
        sc.lastOpacityPct = opacityPct;
        sc.lastMinimal = minimalStyle;
    }

    BlitToRTV(panelId, targetRTV, targetW, targetH, targetIsSrgb);
    return true;
}

bool VRCockpitOverlay::RenderEditorHintsToRTV(ID3D11RenderTargetView* targetRTV,
                                              uint32_t targetW, uint32_t targetH, bool targetIsSrgb,
                                              EditorKind kind, bool ru) {
    if (!targetRTV || targetW == 0 || targetH == 0) return false;
    int menuCombo = VR_MENU_CTRL_BTN_A;
    {
        std::lock_guard<std::mutex> cfgLock(GetVRConfigMutex());
        menuCombo = GetVRConfig().menuCtrlCombo;
    }
    const bool aIsMenu = (menuCombo == VR_MENU_CTRL_BTN_A || menuCombo == VR_MENU_CTRL_HOLD_A);

    std::lock_guard<std::mutex> lock(m_mutex);
    SlotCache& sc = m_slots[HUD_PANEL_COUNT];
    if (!m_device || !m_context || !sc.tex) return false;

    if (sc.lastMode != 2 || sc.lastEditorKind != kind || sc.lastRu != ru || sc.lastIntA != (aIsMenu ? 1 : 0)) {
        DrawEditorHintsCanvasLocked(kind, ru, aIsMenu);
        sc.lastMode = 2;
        sc.lastEditorKind = kind;
        sc.lastRu = ru;
        sc.lastIntA = aIsMenu ? 1 : 0;
        sc.lastRedrawMs = GetTickCount64();
    }

    BlitToRTV(HUD_PANEL_COUNT, targetRTV, targetW, targetH, targetIsSrgb);
    return true;
}
