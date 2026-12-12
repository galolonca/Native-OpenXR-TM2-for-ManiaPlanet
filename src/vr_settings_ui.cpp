#include "vr_settings_ui.h"
#include "vr_config.h"
#include "openxr_manager.h"
#include "game_hooks.h"
#include "d3d11_hook.h"
#include "log.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

const char* g_settingsVS = R"(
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

const char* g_settingsPS = R"(
Texture2D uiTex : register(t0);
SamplerState linSamp : register(s0);
cbuffer SettingsCB : register(b0) {
    float4 cursorInfo; // (u, v, visible, unused)
    float4 texInfo;    // (texW, texH, isSrgbTarget, unused)
};
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float4 col = uiTex.Sample(linSamp, uv);
    if (cursorInfo.z > 0.5f) {
        float2 p = (uv - cursorInfo.xy) * texInfo.xy;
        float r = length(p);
        if (r < 14.0f) {
            float ring = exp(-pow((r - 7.5f) / 1.7f, 2.0f)) * 0.90f;
            float dotC = exp(-pow(r / 2.6f, 2.0f)) * 0.98f;
            float halo = exp(-pow(r / 6.5f, 2.0f)) * 0.45f;
            float3 cCol = lerp(float3(0.18f, 0.92f, 1.0f), float3(1.0f, 1.0f, 1.0f), dotC);
            if (texInfo.z > 0.5f) {
                cCol = pow(saturate(cCol), 2.2f);
            }
            float curA = saturate(ring + dotC);
            col.rgb = col.rgb * (1.0f - halo * 0.6f);
            col.rgb = cCol * curA + col.rgb * (1.0f - curA);
            col.a = max(col.a, saturate(curA + halo * 0.5f));
        }
    }
    return col;
}
)";

namespace {

struct SettingsCBData {
    float cursorU;
    float cursorV;
    float cursorVisible;
    float pad0;
    float texW;
    float texH;
    float isSrgbTarget;
    float pad1;
};
static_assert(sizeof(SettingsCBData) == 32, "SettingsCBData must be 16-byte aligned");

enum WidgetAction : int {
    ACT_NONE = 0,
    ACT_CLOSE,
    ACT_SET_LANG,
    ACT_SET_TAB,

    // Tab 0: Camera & Seat
    ACT_PRESET_STEP,
    ACT_OFFSET_X,
    ACT_OFFSET_Y,
    ACT_OFFSET_Z,
    ACT_HORIZON_STEP,
    ACT_TOGGLE_GLASS,
    ACT_WORLD_SCALE,
    ACT_IPD_SCALE,
    ACT_RECENTER_VR,
    ACT_RESET_OFFSET,
    ACT_RESET_CAR_PROFILE,
    ACT_TOGGLE_HANDEDNESS,

    // Tab 1: Wheel & FFB
    ACT_DRIVE_STEER_MODE,
    ACT_AIR_WHEEL_RANGE,
    ACT_AIR_WHEEL_LIN,
    ACT_WHEEL_RADIUS,
    ACT_TOGGLE_WHEEL_FFB,
    ACT_TOGGLE_STICKY_GRIP,
    ACT_TOGGLE_WHEEL_LED,
    ACT_PLACE_WHEEL,
    ACT_RESET_WHEEL,
    ACT_TOGGLE_DRIVING_HAPTICS,
    ACT_HAPTICS_STRENGTH,

    // Tab 2: Modular Race HUD
    ACT_TOGGLE_HIDE_RACE_HUD,
    ACT_TOGGLE_COCKPIT_ONLY_HUD,
    ACT_TOGGLE_AUTO_RESTORE_HUD,
    ACT_TOGGLE_HUD_MINIMAL,
    ACT_HUD_OPACITY,
    ACT_TOGGLE_HUD_PANEL,
    ACT_HUD_PANEL_WIDTH_DEC,
    ACT_HUD_PANEL_WIDTH_INC,
    ACT_PLACE_HUD_PANEL,
    ACT_TOGGLE_PERF_STATS,
    ACT_ENABLE_ALL_HUD_PANELS,
    ACT_RESET_ALL_HUD_PANELS,

    // Tab 3: Display & Mirror
    ACT_FORCE_MODE,
    ACT_TOGGLE_NATIVE_RES,
    ACT_RES_SCALE,
    ACT_MIRROR_MODE,
    ACT_MIRROR_ZOOM,
    ACT_TOGGLE_HUD_LOCK,
    ACT_HUD_DIST,
    ACT_HUD_WIDTH,
    ACT_HUD_HEIGHT,
    ACT_EDITOR_UI_MODE,
    ACT_PAINTER_UI_MODE,
    ACT_TOGGLE_CTRL_MENU_SHOW,
    ACT_TOGGLE_VSYNC,
    ACT_TOGGLE_EDITOR_HINTS,

    // Tab 4: [EXP] Experimental
    ACT_CAS_SHARPEN,
    ACT_GFORCE_HEAD,
    ACT_LOOK_TO_APEX,
    ACT_TOGGLE_HAPTIC_CUES,
    ACT_VIGNETTE_STEP,
    ACT_RESET_EXP_DEFAULTS,

    // Tab 5: Keybinds
    ACT_START_BIND,
    ACT_PRESET_COMPACT_KEYS,
    ACT_RESET_DEFAULT_KEYS,

    // Tab 6: Controllers & Editors
    ACT_TOGGLE_CONTROLLERS,
    ACT_CTRL_PROFILE_STEP,
    ACT_MENU_COMBO_STEP,
    ACT_DEADZONE_STEP,
    ACT_CTRL_RECENTER_STEP,
    ACT_CTRL_PRESET_STEP,
    ACT_CTRL_HAND_STEP,
    ACT_TOGGLE_EDITOR_VR,
    ACT_MAP_SCALE_STEP,
    ACT_RESET_CONTROLLER_BINDS
};

bool IsRepeatableAction(int action) {
    switch (action) {
        case ACT_OFFSET_X:
        case ACT_OFFSET_Y:
        case ACT_OFFSET_Z:
        case ACT_HORIZON_STEP:
        case ACT_WORLD_SCALE:
        case ACT_IPD_SCALE:
        case ACT_AIR_WHEEL_RANGE:
        case ACT_AIR_WHEEL_LIN:
        case ACT_WHEEL_RADIUS:
        case ACT_HUD_OPACITY:
        case ACT_HUD_PANEL_WIDTH_DEC:
        case ACT_HUD_PANEL_WIDTH_INC:
        case ACT_HAPTICS_STRENGTH:
        case ACT_MIRROR_ZOOM:
        case ACT_CAS_SHARPEN:
        case ACT_GFORCE_HEAD:
        case ACT_LOOK_TO_APEX:
        case ACT_HUD_DIST:
        case ACT_HUD_WIDTH:
        case ACT_HUD_HEIGHT:
        case ACT_DEADZONE_STEP:
        case ACT_MAP_SCALE_STEP:
            return true;
        default:
            return false;
    }
}

bool IsModifierVK(int vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL;
}

uint8_t ReadCurrentMods() {
    uint8_t m = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) m |= KEYMOD_CTRL;
    if (GetAsyncKeyState(VK_MENU) & 0x8000)    m |= KEYMOD_ALT;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000)   m |= KEYMOD_SHIFT;
    return m;
}

bool IsSrgbFormat(DXGI_FORMAT fmt) {
    return fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
}

DXGI_FORMAT ResolveTypedRtvFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
        default: return fmt;
    }
}

bool IsTypelessFormat(DXGI_FORMAT fmt) {
    return fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
           fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
           fmt == DXGI_FORMAT_B8G8R8X8_TYPELESS;
}

class SettingsStateBackup {
public:
    explicit SettingsStateBackup(ID3D11DeviceContext* ctx) : m_ctx(ctx) {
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
        m_ctx->PSGetConstantBuffers(0, 1, &m_psCb);
    }

    ~SettingsStateBackup() {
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
    ID3D11ShaderResourceView* m_psSrv = nullptr;
    ID3D11SamplerState* m_psSampler = nullptr;
    ID3D11Buffer* m_psCb = nullptr;
};

const wchar_t* GetPresetNameLoc(int idx, bool ru) {
    switch (((idx % 5) + 5) % 5) {
        case 0: return ru ? L"Салон LHD (левый руль)"  : L"Cockpit LHD (Left)";
        case 1: return ru ? L"Салон RHD (правый руль)" : L"Cockpit RHD (Right)";
        case 2: return ru ? L"Салон центр (Формула)"   : L"Cockpit Center";
        case 3: return ru ? L"Капот (Hood)"            : L"Hood / Bonnet";
        default:return ru ? L"По умолчанию (3-е лицо)" : L"Game Cam Default";
    }
}

const wchar_t* GetEditorUiModeLoc(int mode, bool ru) {
    switch (std::clamp(mode, 0, 3)) {
        case EDITOR_UI_WRIST: return ru ? L"Палитра на руке" : L"Wrist Palette";
        case EDITOR_UI_DESK:  return ru ? L"Наклонный пульт" : L"Desk Console";
        case EDITOR_UI_FULL:  return ru ? L"Полный экран"    : L"Full Overlay";
        default:              return ru ? L"Скрыт"           : L"Hidden";
    }
}

const wchar_t* GetMenuComboLoc(int combo, bool ru) {
    switch (std::clamp(combo, 0, VR_MENU_CTRL_COUNT - 1)) {
        case VR_MENU_CTRL_OFF:        return ru ? L"Отключено"             : L"Disabled";
        case VR_MENU_CTRL_BOTH_TRIGS: return ru ? L"Оба курка (L + R)"     : L"Both Triggers (L+R)";
        case VR_MENU_CTRL_Y_PLUS_B:   return ru ? L"Кнопки Y + B"          : L"Buttons Y + B";
        case VR_MENU_CTRL_X_PLUS_A:   return ru ? L"Кнопки X + A"          : L"Buttons X + A";
        case VR_MENU_CTRL_MENU_HOLD:  return ru ? L"Удерж. Menu (0.55с, клик=Menu)" : L"Hold Menu (0.55s, Tap=Menu)";
        case VR_MENU_CTRL_BOTH_GRIPS: return ru ? L"Оба хваты (L+R Grip)"           : L"Both Grips (L+R)";
        case VR_MENU_CTRL_BTN_A:      return ru ? L"Удерж. A (0.35с, клик=A)"       : L"Hold A (0.35s, Tap=A)";
        case VR_MENU_CTRL_HOLD_A:     return ru ? L"Удерж. A (0.60с, клик=A)"       : L"Hold A (0.60s, Tap=A)";
        default:                      return ru ? L"Удерж. A (0.35с, клик=A)"       : L"Hold A (0.35s, Tap=A)";
    }
}

const wchar_t* GetCtrlBtnLoc(int btn, bool ru) {
    switch (std::clamp(btn, 0, VR_CTRL_BTN_COUNT - 1)) {
        case VR_CTRL_BTN_OFF:   return ru ? L"Откл."  : L"Off";
        case VR_CTRL_BTN_L3:    return L"L3";
        case VR_CTRL_BTN_R3:    return L"R3";
        case VR_CTRL_BTN_Y:     return L"Y";
        case VR_CTRL_BTN_X:     return L"X";
        case VR_CTRL_BTN_A:     return L"A";
        case VR_CTRL_BTN_B:     return L"B";
        case VR_CTRL_BTN_LGRIP: return ru ? L"Левый хват (L-Grip)"  : L"L-Grip";
        case VR_CTRL_BTN_RGRIP: return ru ? L"Правый хват (R-Grip)" : L"R-Grip";
        default:                return L"Off";
    }
}

const wchar_t* GetVignetteLoc(int mode, bool ru) {
    switch (std::clamp(mode, 0, 3)) {
        case VR_VIGNETTE_LOW:  return ru ? L"Слабая"  : L"Light";
        case VR_VIGNETTE_MED:  return ru ? L"Средняя" : L"Medium";
        case VR_VIGNETTE_HIGH: return ru ? L"Сильная" : L"Strong";
        default:               return ru ? L"Выкл"    : L"Off";
    }
}

const wchar_t* GetMirrorModeLoc(int mode, bool ru) {
    switch (std::clamp(mode, 0, VR_MIRROR_COUNT - 1)) {
        case VR_MIRROR_STABILIZED: return ru ? L"Стабильный"   : L"Stabilized";
        case VR_MIRROR_SINGLE_EYE: return ru ? L"Один глаз"    : L"Single Eye";
        case VR_MIRROR_RAW:        return ru ? L"Сырой (AER)"  : L"Raw (AER)";
        default:                   return ru ? L"Выключен"     : L"Off (Black)";
    }
}

const wchar_t* GetCtrlProfileLoc(int prof, bool ru) {
    switch (std::clamp(prof, 0, VR_CTRL_PROF_COUNT - 1)) {
        case VR_CTRL_PROF_OCULUS_TOUCH: return L"Oculus Touch";
        case VR_CTRL_PROF_PICO:         return L"Pico 4 / Neo 3";
        case VR_CTRL_PROF_VALVE_INDEX:  return L"Valve Index";
        case VR_CTRL_PROF_HTC_VIVE:     return L"HTC Vive";
        case VR_CTRL_PROF_WMR_REVERB:   return L"HP Reverb / WMR";
        default:                        return ru ? L"Автоопределение" : L"Auto Detect";
    }
}

const wchar_t* GetHotkeyLabelLoc(int action, bool ru) {
    switch (action) {
        case HK_TOGGLE_MENU:       return ru ? L"Открыть / закрыть меню VR" : L"Toggle VR Menu";
        case HK_CYCLE_RES:         return ru ? L"Разрешение VR (цикл)"      : L"Cycle VR Resolution";
        case HK_TOGGLE_HANDEDNESS: return ru ? L"Руль: левый / правый"      : L"Toggle LHD / RHD";
        case HK_RECENTER:          return ru ? L"Рецентрировать VR"         : L"Recenter VR Pose";
        case HK_TOGGLE_QUAD:       return ru ? L"Режим 6DoF / Киноэкран"    : L"Toggle 6DoF / Quad";
        case HK_CYCLE_PRESET:      return ru ? L"Пресет камеры (след.)"     : L"Next Camera Preset";
        case HK_CYCLE_HORIZON:     return ru ? L"Фикс. горизонта (цикл)"    : L"Cycle Horizon Lock";
        case HK_TOGGLE_HUD_LOCK:   return ru ? L"HUD: кабина / взгляд"      : L"HUD: Cockpit / Head";
        case HK_SEAT_LEFT:         return ru ? L"Камера влево (X-)"         : L"Seat Left (X-)";
        case HK_SEAT_RIGHT:        return ru ? L"Камера вправо (X+)"        : L"Seat Right (X+)";
        case HK_SEAT_UP:           return ru ? L"Камера вверх (Y+)"         : L"Seat Up (Y+)";
        case HK_SEAT_DOWN:         return ru ? L"Камера вниз (Y-)"          : L"Seat Down (Y-)";
        case HK_SEAT_FWD:          return ru ? L"Камера вперёд (Z+)"        : L"Seat Forward (Z+)";
        case HK_SEAT_BACK:         return ru ? L"Камера назад (Z-)"         : L"Seat Back (Z-)";
        case HK_SEAT_RESET:        return ru ? L"Сброс смещения X/Y/Z"      : L"Reset Seat Offset";
        default:                   return L"";
    }
}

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

} // namespace

VRSettingsUI& VRSettingsUI::Get() {
    static VRSettingsUI inst;
    return inst;
}

bool VRSettingsUI::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (!device || !context) return false;
    std::lock_guard<std::mutex> lock(m_uiMutex);
    if (m_device == device && m_context == context && m_vs && m_ps && m_tex) {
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
        if (m_device) { m_device->Release(); m_device = nullptr; }
        return false;
    }
    m_dirty.store(true, std::memory_order_release);
    return true;
}

void VRSettingsUI::Shutdown() {
    HWND prevHwnd = nullptr;
    WNDPROC origProc = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_hwndMutex);
        prevHwnd = m_attachedHwnd;
        origProc = m_origWndProc;
        m_attachedHwnd = nullptr;
        m_origWndProc = nullptr;
    }
    if (prevHwnd && origProc && IsWindow(prevHwnd)) {
        LONG_PTR cur = GetWindowLongPtrW(prevHwnd, GWLP_WNDPROC);
        if (cur == reinterpret_cast<LONG_PTR>(StaticWndProc)) {
            SetWindowLongPtrW(prevHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(origProc));
        }
    }

    std::lock_guard<std::mutex> lock(m_uiMutex);
    m_open.store(false, std::memory_order_release);
    m_capturingAction.store(-1, std::memory_order_release);
    ReleaseD3DResources();
    ReleaseGdiResources();
    if (m_context) { m_context->Release(); m_context = nullptr; }
    if (m_device) { m_device->Release(); m_device = nullptr; }
}

void VRSettingsUI::AttachWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    std::lock_guard<std::mutex> lock(m_hwndMutex);
    if (m_attachedHwnd == hwnd) return;

    if (m_attachedHwnd && m_origWndProc && IsWindow(m_attachedHwnd)) {
        LONG_PTR cur = GetWindowLongPtrW(m_attachedHwnd, GWLP_WNDPROC);
        if (cur == reinterpret_cast<LONG_PTR>(StaticWndProc)) {
            SetWindowLongPtrW(m_attachedHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_origWndProc));
        }
    }
    m_attachedHwnd = nullptr;
    m_origWndProc = nullptr;

    WNDPROC orig = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(StaticWndProc)));
    if (orig && orig != StaticWndProc) {
        m_attachedHwnd = hwnd;
        m_origWndProc = orig;
        LOG("VRSettingsUI subclassed game window %p", hwnd);
    }
}

void VRSettingsUI::SetOpen(bool open) {
    const bool prev = m_open.exchange(open, std::memory_order_acq_rel);
    if (prev != open) {
        std::lock_guard<std::mutex> lock(m_uiMutex);
        m_capturingAction.store(-1, std::memory_order_release);
        m_hoverWidgetId = -1;
        m_pressedWidgetId = -1;
        m_vrRepeatWidgetId = -1;
        m_prevVrTrig = false;
        m_vrPtrValid = false;
        m_mousePtrValid = false;
        m_hasDeskCursorPt = false;
        m_dirty.store(true, std::memory_order_release);
    }
}

bool VRSettingsUI::ToggleOpen() {
    bool next = !m_open.load(std::memory_order_acquire);
    SetOpen(next);
    return next;
}

bool VRSettingsUI::WasKeyCaptureJustFinished() const {
    const ULONGLONG fin = m_captureFinishMs.load(std::memory_order_acquire);
    if (fin == 0) return false;
    return (GetTickCount64() - fin) < 300;
}

bool VRSettingsUI::InitGdiResources() {
    if (m_dibDC && m_dibBitmap && m_dibPixels) return true;
    ReleaseGdiResources();

    m_dibDC = CreateCompatibleDC(nullptr);
    if (!m_dibDC) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(kWidth);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(kHeight); // Top-down BGRA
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
    m_fontTitle = makeFont(21, FW_BOLD);
    m_fontTab   = makeFont(16, FW_SEMIBOLD);
    m_fontRow   = makeFont(15, FW_NORMAL);
    m_fontSmall = makeFont(13, FW_NORMAL);
    return true;
}

void VRSettingsUI::ReleaseGdiResources() {
    if (m_fontSmall) { DeleteObject(m_fontSmall); m_fontSmall = nullptr; }
    if (m_fontRow)   { DeleteObject(m_fontRow);   m_fontRow = nullptr; }
    if (m_fontTab)   { DeleteObject(m_fontTab);   m_fontTab = nullptr; }
    if (m_fontTitle) { DeleteObject(m_fontTitle); m_fontTitle = nullptr; }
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

bool VRSettingsUI::InitD3DResources() {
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
    if (!compile(g_settingsVS, "TM2VR_SettingsVS", "vs_5_0", &vsB)) return false;
    if (!compile(g_settingsPS, "TM2VR_SettingsPS", "ps_5_0", &psB)) {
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

    D3D11_BLEND_DESC bdAlpha{};
    bdAlpha.RenderTarget[0].BlendEnable = TRUE;
    bdAlpha.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bdAlpha.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bdAlpha.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bdAlpha.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bdAlpha.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bdAlpha.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bdAlpha.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&bdAlpha, &m_blendAlpha))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(SettingsCBData);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&cbd, nullptr, &m_cb))) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = kWidth;
    td.Height = kHeight;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_tex))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MipLevels = 1;
    srvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (FAILED(m_device->CreateShaderResourceView(m_tex, &srvd, &m_srvSrgb))) return false;
    srvd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (FAILED(m_device->CreateShaderResourceView(m_tex, &srvd, &m_srvUnorm))) return false;

    return true;
}

void VRSettingsUI::ReleaseD3DResources() {
    if (m_srvUnorm)     { m_srvUnorm->Release(); m_srvUnorm = nullptr; }
    if (m_srvSrgb)      { m_srvSrgb->Release(); m_srvSrgb = nullptr; }
    if (m_tex)          { m_tex->Release(); m_tex = nullptr; }
    if (m_cb)           { m_cb->Release(); m_cb = nullptr; }
    if (m_blendAlpha)   { m_blendAlpha->Release(); m_blendAlpha = nullptr; }
    if (m_blendReplace) { m_blendReplace->Release(); m_blendReplace = nullptr; }
    if (m_dss)          { m_dss->Release(); m_dss = nullptr; }
    if (m_rs)           { m_rs->Release(); m_rs = nullptr; }
    if (m_sampler)      { m_sampler->Release(); m_sampler = nullptr; }
    if (m_ps)           { m_ps->Release(); m_ps = nullptr; }
    if (m_vs)           { m_vs->Release(); m_vs = nullptr; }
}

void VRSettingsUI::SetStatusLocked(const std::wstring& msg) {
    m_statusMsg = msg;
    m_statusMsgMs = GetTickCount64();
    m_dirty.store(true, std::memory_order_release);
}

int VRSettingsUI::HitTestLocked(int px, int py) const {
    for (size_t i = m_widgets.size(); i > 0; --i) {
        const Widget& w = m_widgets[i - 1];
        if (!w.isButton) continue;
        if (px >= w.rc.left && px < w.rc.right && py >= w.rc.top && py < w.rc.bottom) {
            return w.id;
        }
    }
    return -1;
}

bool VRSettingsUI::CompleteKeyCaptureLocked(int vk, uint8_t mods) {
    const int act = m_capturingAction.load(std::memory_order_acquire);
    if (act < 0 || act >= HK_COUNT) return false;

    bool ru = false;
    wchar_t keyTxt[64] = {};
    if (vk == VK_ESCAPE) {
        m_capturingAction.store(-1, std::memory_order_release);
        m_captureFinishMs.store(GetTickCount64(), std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(GetVRConfigMutex());
            ru = IsRussianUiEffective(GetVRConfig().uiLanguage);
        }
        SetStatusLocked(ru ? L"Назначение клавиши отменено" : L"Keybind cancelled");
        m_dirty.store(true, std::memory_order_release);
        return true;
    }

    KeyBind nextKb{ vk, mods };
    const bool clearBind = (mods == KEYMOD_NONE && (vk == VK_BACK || vk == VK_DELETE));
    if (clearBind) {
        nextKb = { 0, 0 };
    }

    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        cfg.keybinds[act] = nextKb;
        ru = IsRussianUiEffective(cfg.uiLanguage);
        SaveVRConfigUnlocked(cfg);
    }

    m_capturingAction.store(-1, std::memory_order_release);
    m_captureFinishMs.store(GetTickCount64(), std::memory_order_release);

    if (clearBind) {
        SetStatusLocked(ru ? L"Бинд очищен" : L"Keybind cleared");
    } else {
        FormatKeyBindW(nextKb, keyTxt, sizeof(keyTxt) / sizeof(keyTxt[0]));
        wchar_t msg[128] = {};
        swprintf_s(msg, ru ? L"Назначено: %ls" : L"Bound: %ls", keyTxt);
        SetStatusLocked(msg);
    }
    m_dirty.store(true, std::memory_order_release);
    return true;
}

void VRSettingsUI::ExecuteWidgetActionLocked(int action, int param, bool& outNeedRecenter, int& outStartReposMode) {
    outNeedRecenter = false;
    outStartReposMode = 0;
    if (action == ACT_NONE) return;

    if (action != ACT_START_BIND && m_capturingAction.load(std::memory_order_acquire) >= 0) {
        m_capturingAction.store(-1, std::memory_order_release);
        m_captureFinishMs.store(GetTickCount64(), std::memory_order_release);
    }

    if (action == ACT_CLOSE) {
        m_open.store(false, std::memory_order_release);
        m_capturingAction.store(-1, std::memory_order_release);
        m_hoverWidgetId = -1;
        m_pressedWidgetId = -1;
        m_vrRepeatWidgetId = -1;
        m_dirty.store(true, std::memory_order_release);
        return;
    }
    if (action == ACT_SET_TAB) {
        m_activeTab = std::clamp(param, 0, 6);
        m_hoverWidgetId = -1;
        m_dirty.store(true, std::memory_order_release);
        return;
    }
    if (action == ACT_START_BIND) {
        if (param >= 0 && param < HK_COUNT) {
            m_capturingAction.store(param, std::memory_order_release);
            m_captureStartMs.store(GetTickCount64(), std::memory_order_release);
            bool ru = false;
            {
                std::lock_guard<std::mutex> lock(GetVRConfigMutex());
                ru = IsRussianUiEffective(GetVRConfig().uiLanguage);
            }
            SetStatusLocked(ru
                ? L"Нажмите клавишу (Ctrl/Alt/Shift + клавиша) | Esc: отмена | Del: отвязать"
                : L"Press a key (Ctrl/Alt/Shift + key) | Esc: cancel | Del: clear");
        }
        return;
    }

    bool ru = false;
    std::wstring savedNote;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        VRConfig& cfg = GetVRConfig();
        ru = IsRussianUiEffective(cfg.uiLanguage);

        switch (action) {
            case ACT_SET_LANG: {
                cfg.uiLanguage = std::clamp(param, 1, 2);
                ru = IsRussianUiEffective(cfg.uiLanguage);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Язык: Русский" : L"Language: English";
                break;
            }
            case ACT_PRESET_STEP: {
                int nextP = ((cfg.presetIndex + param) % 5 + 5) % 5;
                SetSeatPresetUnlocked(cfg, nextP);
                savedNote = GetPresetNameLoc(cfg.presetIndex, ru);
                break;
            }
            case ACT_TOGGLE_HANDEDNESS: {
                int nextP = (cfg.presetIndex == 0) ? 1 : 0;
                SetSeatPresetUnlocked(cfg, nextP);
                savedNote = GetPresetNameLoc(cfg.presetIndex, ru);
                break;
            }
            case ACT_OFFSET_X: {
                cfg.offsetX = std::clamp(std::roundf((cfg.offsetX + param * 0.05f) * 100.0f) / 100.0f, -2.5f, 2.5f);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_OFFSET_Y: {
                cfg.offsetY = std::clamp(std::roundf((cfg.offsetY + param * 0.05f) * 100.0f) / 100.0f, -2.0f, 5.0f);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_OFFSET_Z: {
                cfg.offsetZ = std::clamp(std::roundf((cfg.offsetZ + param * 0.05f) * 100.0f) / 100.0f, -10.0f, 5.0f);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_RESET_OFFSET: {
                cfg.offsetX = cfg.offsetY = cfg.offsetZ = 0.0f;
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Смещение камеры сброшено" : L"Seat offset reset";
                break;
            }
            case ACT_RESET_CAR_PROFILE: {
                ResetActiveCarProfileUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                std::wstring profW(cfg.activeProfileKey.begin(), cfg.activeProfileKey.end());
                wchar_t msg[128] = {};
                swprintf_s(msg, ru ? L"Профиль [%ls] сброшен по умолчанию" : L"Reset car profile [%ls]", profW.c_str());
                savedNote = msg;
                break;
            }
            case ACT_HORIZON_STEP: {
                cfg.horizonLock = std::clamp(std::roundf((cfg.horizonLock + param * 0.05f) * 100.0f) / 100.0f, 0.0f, 1.0f);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_GLASS: {
                cfg.disableCarGlassReflections = !cfg.disableCarGlassReflections;
                SaveVRConfigUnlocked(cfg);
                savedNote = cfg.disableCarGlassReflections
                    ? (ru ? L"Стёкла в салоне скрыты" : L"Car glass hidden in cockpit")
                    : (ru ? L"Стёкла в салоне включены" : L"Car glass visible");
                break;
            }
            case ACT_WORLD_SCALE: {
                cfg.worldScale = std::clamp(std::roundf((cfg.worldScale + param * 0.05f) * 100.0f) / 100.0f, 0.25f, 2.50f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_IPD_SCALE: {
                cfg.ipdScale = std::clamp(std::roundf((cfg.ipdScale + param * 0.05f) * 100.0f) / 100.0f, 0.25f, 2.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_RECENTER_VR: {
                outNeedRecenter = true;
                savedNote = ru ? L"VR-поза рецентрирована" : L"VR pose recentered";
                break;
            }
            case ACT_FORCE_MODE: {
                cfg.forceMode = (cfg.forceMode == VR_FORCE_QUAD) ? VR_FORCE_AUTO : VR_FORCE_QUAD;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_NATIVE_RES: {
                cfg.nativeVrResolution = !cfg.nativeVrResolution;
                if (cfg.nativeVrResolution) {
                    OpenXRManager::Get().ResetNativeResRuntimeOk();
                }
                SaveVRConfigUnlocked(cfg);
                savedNote = cfg.nativeVrResolution
                    ? (ru ? L"Нативное разрешение VR: ВКЛ" : L"Native VR Resolution: ON")
                    : (ru ? L"Нативное разрешение VR: ВЫКЛ" : L"Native VR Resolution: OFF");
                break;
            }
            case ACT_RES_SCALE: {
                static const float kSteps[] = { 0.75f, 0.85f, 1.00f, 1.15f, 1.25f, 1.40f };
                int best = 2;
                float bestDiff = 99.0f;
                for (int i = 0; i < 6; ++i) {
                    float d = std::fabs(cfg.vrResolutionScale - kSteps[i]);
                    if (d < bestDiff) { bestDiff = d; best = i; }
                }
                int nextIdx = std::clamp(best + param, 0, 5);
                cfg.vrResolutionScale = kSteps[nextIdx];
                cfg.nativeVrResolution = true;
                OpenXRManager::Get().ResetNativeResRuntimeOk();
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_HUD_LOCK: {
                cfg.hudHeadLocked = !cfg.hudHeadLocked;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_HUD_DIST: {
                cfg.hudDistance = std::clamp(std::roundf((cfg.hudDistance + param * 0.05f) * 100.0f) / 100.0f, 0.80f, 5.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_HUD_WIDTH: {
                cfg.hudWidth = std::clamp(std::roundf((cfg.hudWidth + param * 0.05f) * 100.0f) / 100.0f, 0.60f, 5.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_HUD_HEIGHT: {
                cfg.hudHeightOffset = std::clamp(std::roundf((cfg.hudHeightOffset + param * 0.02f) * 100.0f) / 100.0f, -1.00f, 1.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_EDITOR_UI_MODE: {
                cfg.editorUiMode = ((cfg.editorUiMode + param) % 4 + 4) % 4;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_PAINTER_UI_MODE: {
                cfg.painterUiMode = ((cfg.painterUiMode + param) % 4 + 4) % 4;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_CTRL_MENU_SHOW: {
                cfg.showControllersInMenu = !cfg.showControllersInMenu;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_VSYNC: {
                cfg.disableVsync = !cfg.disableVsync;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_EDITOR_HINTS: {
                cfg.showEditorHints = !cfg.showEditorHints;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_VIGNETTE_STEP: {
                cfg.comfortVignette = ((cfg.comfortVignette + param) % 4 + 4) % 4;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_MIRROR_MODE: {
                cfg.desktopMirrorMode = ((cfg.desktopMirrorMode + param) % VR_MIRROR_COUNT + VR_MIRROR_COUNT) % VR_MIRROR_COUNT;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_MIRROR_ZOOM: {
                cfg.desktopMirrorZoom = std::clamp(std::roundf((cfg.desktopMirrorZoom + param * 0.05f) * 100.0f) / 100.0f, 1.00f, 1.40f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_CAS_SHARPEN: {
                cfg.casSharpening = std::clamp(std::roundf((cfg.casSharpening + param * 0.10f) * 100.0f) / 100.0f, 0.00f, 1.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_GFORCE_HEAD: {
                cfg.gForceHeadStrength = std::clamp(std::roundf((cfg.gForceHeadStrength + param * 0.10f) * 100.0f) / 100.0f, 0.00f, 1.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_LOOK_TO_APEX: {
                cfg.lookToApexStrength = std::clamp(std::roundf((cfg.lookToApexStrength + param * 0.10f) * 100.0f) / 100.0f, 0.00f, 1.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_HAPTIC_CUES: {
                cfg.enableHapticRaceCues = !cfg.enableHapticRaceCues;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_RESET_EXP_DEFAULTS: {
                cfg.casSharpening = 0.0f;
                cfg.comfortVignette = VR_VIGNETTE_OFF;
                cfg.worldScale = 1.0f;
                cfg.ipdScale = 1.0f;
                cfg.gForceHeadStrength = 0.0f;
                cfg.lookToApexStrength = 0.0f;
                cfg.enableHapticRaceCues = false;
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"[EXP] настройки сброшены к безопасным" : L"All [EXP] settings reset to defaults";
                break;
            }
            case ACT_DRIVE_STEER_MODE: {
                cfg.driveSteerMode = (cfg.driveSteerMode == VR_STEER_AIR_WHEEL) ? VR_STEER_THUMBSTICK : VR_STEER_AIR_WHEEL;
                SaveVRConfigUnlocked(cfg);
                savedNote = (cfg.driveSteerMode == VR_STEER_AIR_WHEEL)
                    ? (ru ? L"Режим руления: Воздушный 3D-руль" : L"Steering Mode: Air Steering Wheel (3D)")
                    : (ru ? L"Режим руления: Левый стик" : L"Steering Mode: Thumbstick");
                break;
            }
            case ACT_AIR_WHEEL_RANGE: {
                cfg.airWheelRangeDeg = std::clamp(std::roundf(cfg.airWheelRangeDeg + param * 15.0f), 90.0f, 270.0f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_AIR_WHEEL_LIN: {
                cfg.airWheelLinearity = std::clamp(std::roundf((cfg.airWheelLinearity + param * 0.05f) * 100.0f) / 100.0f, 0.70f, 1.80f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_WHEEL_RADIUS: {
                cfg.wheelRadius = std::clamp(std::roundf((cfg.wheelRadius + param * 0.01f) * 100.0f) / 100.0f, 0.10f, 0.28f);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_WHEEL_FFB: {
                cfg.airWheelFfb = !cfg.airWheelFfb;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_STICKY_GRIP: {
                cfg.airWheelStickyGrip = !cfg.airWheelStickyGrip;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_WHEEL_LED: {
                cfg.airWheelLedStrip = !cfg.airWheelLedStrip;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_PLACE_WHEEL: {
                if (!OpenXRManager::Get().IsInitialized() || !GameHooks::IsInRace()) {
                    savedNote = ru ? L"Зайдите в гонку, чтобы настроить руль рукой в VR"
                                   : L"Enter a race to grab & place the wheel in VR";
                } else {
                    cfg.driveSteerMode = VR_STEER_AIR_WHEEL;
                    SyncActiveProfileFromConfigUnlocked(cfg);
                    SaveVRConfigUnlocked(cfg);
                    outStartReposMode = REPOS_MODE_WHEEL;
                    m_open.store(false, std::memory_order_release);
                    m_hoverWidgetId = -1;
                    m_pressedWidgetId = -1;
                    m_vrRepeatWidgetId = -1;
                }
                break;
            }
            case ACT_RESET_WHEEL: {
                ResetWheelPlacementUnlocked(cfg);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Позиция воздушного руля сброшена" : L"Air Wheel placement reset";
                break;
            }
            case ACT_TOGGLE_HIDE_RACE_HUD: {
                cfg.hideStandardRaceHud = !cfg.hideStandardRaceHud;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_COCKPIT_ONLY_HUD: {
                cfg.cockpitOnlyWheelAndHud = !cfg.cockpitOnlyWheelAndHud;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_AUTO_RESTORE_HUD: {
                cfg.autoRestoreHudOutsideCockpit = !cfg.autoRestoreHudOutsideCockpit;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_HUD_MINIMAL: {
                cfg.hudMinimalStyle = !cfg.hudMinimalStyle;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_HUD_OPACITY: {
                cfg.hudPanelOpacity = std::clamp(std::roundf((cfg.hudPanelOpacity + param * 0.10f) * 100.0f) / 100.0f, 0.00f, 1.00f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_HUD_PANEL: {
                if (param >= 0 && param < HUD_PANEL_COUNT) {
                    cfg.hudPanelEnabled[param] = !cfg.hudPanelEnabled[param];
                    SaveVRConfigUnlocked(cfg);
                }
                break;
            }
            case ACT_HUD_PANEL_WIDTH_DEC:
            case ACT_HUD_PANEL_WIDTH_INC: {
                if (param >= 0 && param < HUD_PANEL_COUNT) {
                    const float step = (action == ACT_HUD_PANEL_WIDTH_INC) ? 0.02f : -0.02f;
                    cfg.hudPanels[param].width = std::clamp(
                        std::roundf((cfg.hudPanels[param].width + step) * 100.0f) / 100.0f, 0.16f, 1.00f);
                    SyncActiveProfileFromConfigUnlocked(cfg);
                    SaveVRConfigUnlocked(cfg);
                }
                break;
            }
            case ACT_PLACE_HUD_PANEL: {
                if (!OpenXRManager::Get().IsInitialized() || !GameHooks::IsInRace()) {
                    savedNote = ru ? L"Зайдите в гонку, чтобы настроить панель рукой в VR"
                                   : L"Enter a race to grab & place panels in VR";
                } else if (param >= 0 && param < HUD_PANEL_COUNT) {
                    cfg.hudPanelEnabled[param] = true;
                    SyncActiveProfileFromConfigUnlocked(cfg);
                    SaveVRConfigUnlocked(cfg);
                    outStartReposMode = 1 + param;
                    m_open.store(false, std::memory_order_release);
                    m_hoverWidgetId = -1;
                    m_pressedWidgetId = -1;
                    m_vrRepeatWidgetId = -1;
                }
                break;
            }
            case ACT_TOGGLE_PERF_STATS: {
                cfg.showPerfStats = !cfg.showPerfStats;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_ENABLE_ALL_HUD_PANELS: {
                for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
                    cfg.hudPanelEnabled[i] = true;
                }
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Все 7 панелей гоночного HUD включены" : L"Enabled all 7 Race HUD panels";
                break;
            }
            case ACT_RESET_ALL_HUD_PANELS: {
                ResetAllHudPanelsPlacementUnlocked(cfg);
                SyncActiveProfileFromConfigUnlocked(cfg);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Позиции всех 7 панелей HUD сброшены" : L"Reset all 7 Race HUD panel poses";
                break;
            }
            case ACT_TOGGLE_DRIVING_HAPTICS: {
                cfg.enableDrivingHaptics = !cfg.enableDrivingHaptics;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_HAPTICS_STRENGTH: {
                cfg.drivingHapticsStrength = std::clamp(std::roundf((cfg.drivingHapticsStrength + param * 0.10f) * 100.0f) / 100.0f, 0.00f, 1.50f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_PRESET_COMPACT_KEYS: {
                ApplyCompactKeybinds(cfg.keybinds);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru
                    ? L"Установлена компакт-раскладка (Alt + Стрелки / WASD)"
                    : L"Applied 60%/80% compact layout (Alt + Arrows / W/S/R)";
                break;
            }
            case ACT_RESET_DEFAULT_KEYS: {
                InitDefaultKeybinds(cfg.keybinds);
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Бинды клавиш сброшены по умолчанию" : L"Default keybinds restored";
                break;
            }
            case ACT_TOGGLE_CONTROLLERS: {
                cfg.enableControllers = !cfg.enableControllers;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_CTRL_PROFILE_STEP: {
                cfg.controllerProfile = ((cfg.controllerProfile + param) % VR_CTRL_PROF_COUNT + VR_CTRL_PROF_COUNT) % VR_CTRL_PROF_COUNT;
                SaveVRConfigUnlocked(cfg);
                savedNote = GetCtrlProfileLoc(cfg.controllerProfile, ru);
                break;
            }
            case ACT_MENU_COMBO_STEP: {
                cfg.menuCtrlCombo = ((cfg.menuCtrlCombo + param) % VR_MENU_CTRL_COUNT + VR_MENU_CTRL_COUNT) % VR_MENU_CTRL_COUNT;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_DEADZONE_STEP: {
                cfg.stickDeadzone = std::clamp(std::roundf((cfg.stickDeadzone + param * 0.02f) * 100.0f) / 100.0f, 0.0f, 0.35f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_CTRL_RECENTER_STEP: {
                cfg.ctrlBindRecenter = ((cfg.ctrlBindRecenter + param) % VR_CTRL_BTN_COUNT + VR_CTRL_BTN_COUNT) % VR_CTRL_BTN_COUNT;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_CTRL_PRESET_STEP: {
                cfg.ctrlBindPreset = ((cfg.ctrlBindPreset + param) % VR_CTRL_BTN_COUNT + VR_CTRL_BTN_COUNT) % VR_CTRL_BTN_COUNT;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_CTRL_HAND_STEP: {
                cfg.ctrlBindHandedness = ((cfg.ctrlBindHandedness + param) % VR_CTRL_BTN_COUNT + VR_CTRL_BTN_COUNT) % VR_CTRL_BTN_COUNT;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_TOGGLE_EDITOR_VR: {
                cfg.enableEditorVR = !cfg.enableEditorVR;
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_MAP_SCALE_STEP: {
                cfg.editorMapWorldScale = std::clamp(std::roundf((cfg.editorMapWorldScale + param * 0.10f) * 100.0f) / 100.0f, 0.25f, 10.0f);
                SaveVRConfigUnlocked(cfg);
                break;
            }
            case ACT_RESET_CONTROLLER_BINDS: {
                cfg.enableControllers = true;
                cfg.controllerProfile = VR_CTRL_PROF_AUTO;
                cfg.menuCtrlCombo = VR_MENU_CTRL_BTN_A;
                cfg.stickDeadzone = 0.06f;
                cfg.ctrlBindRecenter = VR_CTRL_BTN_L3;
                cfg.ctrlBindPreset = VR_CTRL_BTN_R3;
                cfg.ctrlBindHandedness = VR_CTRL_BTN_Y;
                cfg.enableEditorVR = true;
                cfg.editorMapWorldScale = 1.0f;
                SaveVRConfigUnlocked(cfg);
                savedNote = ru ? L"Настройки контроллеров сброшены" : L"Controller defaults restored";
                break;
            }
            default:
                break;
        }
    }

    if (!savedNote.empty()) {
        SetStatusLocked(savedNote);
    } else {
        m_dirty.store(true, std::memory_order_release);
    }
}

void VRSettingsUI::RebuildCanvasAndUploadLocked() {
    if (!m_dibDC || !m_dibPixels || !m_tex || !m_context) return;

    VRConfig cfg;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        cfg = GetVRConfig();
    }
    const bool ru = IsRussianUiEffective(cfg.uiLanguage);
    const int capAct = m_capturingAction.load(std::memory_order_acquire);

    // Clear whole canvas to panel base color (BGR in memory, post-pass applies rounded-rect premult alpha)
    RECT fullRc{ 0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight) };
    HBRUSH bgBr = CreateSolidBrush(RGB(16, 23, 34));
    FillRect(m_dibDC, &fullRc, bgBr);
    DeleteObject(bgBr);

    // Subtle glowing card border
    DrawBox(m_dibDC, { 1, 1, static_cast<LONG>(kWidth - 1), static_cast<LONG>(kHeight - 1) },
            RGB(16, 23, 34), RGB(48, 138, 198), 32);

    // Top header band
    DrawBox(m_dibDC, { 14, 12, static_cast<LONG>(kWidth - 14), 60 },
            RGB(22, 33, 49), RGB(34, 52, 76), 10);

    m_widgets.clear();
    int nextId = 1;
    auto addBtn = [&](const RECT& r, int action, int param,
                      const wchar_t* label, bool active = false, bool accent = false, bool expAmber = false) {
        const int id = nextId++;
        m_widgets.push_back({ id, r, action, param, true });
        const bool hov = (id == m_hoverWidgetId);
        COLORREF fill = expAmber
            ? (active ? RGB(108, 72, 22) : RGB(42, 30, 16))
            : (accent ? RGB(26, 78, 118) : (active ? RGB(34, 96, 146) : RGB(30, 44, 65)));
        COLORREF border = expAmber
            ? (active ? RGB(255, 200, 76) : RGB(180, 124, 42))
            : (accent ? RGB(72, 180, 240) : (active ? RGB(88, 198, 255) : RGB(56, 80, 110)));
        if (hov) {
            fill = expAmber
                ? (active ? RGB(132, 88, 28) : RGB(62, 44, 22))
                : (accent ? RGB(38, 108, 160) : (active ? RGB(44, 120, 178) : RGB(44, 64, 94)));
            border = expAmber ? RGB(255, 218, 110) : RGB(120, 220, 255);
        }
        if (action == ACT_CLOSE) {
            fill = hov ? RGB(175, 48, 56) : RGB(115, 36, 44);
            border = hov ? RGB(255, 115, 115) : RGB(175, 70, 75);
        }
        DrawBox(m_dibDC, r, fill, border, 8);
        DrawStr(m_dibDC, m_fontTab, r, label,
                expAmber ? RGB(255, 228, 165) : RGB(242, 248, 255),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    };

    auto addRowBox = [&](int y, int h = 44) -> RECT {
        RECT r{ 26, y, static_cast<LONG>(kWidth - 26), y + h };
        DrawBox(m_dibDC, r, RGB(22, 32, 46), RGB(36, 52, 74), 8);
        return r;
    };

    auto addStepper = [&](int xRight, int yTop, int h, int valWidth,
                          int act, const wchar_t* valStr, int stepLeft = -1, int stepRight = 1) {
        const int btnW = 38;
        const int y1 = yTop + 5;
        const int y2 = yTop + h - 5;
        RECT rPlus{ xRight - btnW, y1, xRight, y2 };
        RECT rVal{ rPlus.left - 6 - valWidth, y1, rPlus.left - 6, y2 };
        RECT rMinus{ rVal.left - 6 - btnW, y1, rVal.left - 6, y2 };
        const wchar_t* minusLbl = (act == ACT_PRESET_STEP || act == ACT_EDITOR_UI_MODE || act == ACT_PAINTER_UI_MODE ||
                                   act == ACT_MENU_COMBO_STEP || act == ACT_CTRL_RECENTER_STEP ||
                                   act == ACT_CTRL_PRESET_STEP || act == ACT_CTRL_HAND_STEP ||
                                   act == ACT_VIGNETTE_STEP || act == ACT_MIRROR_MODE ||
                                   act == ACT_CTRL_PROFILE_STEP) ? L"<" : L"-";
        const wchar_t* plusLbl  = (act == ACT_PRESET_STEP || act == ACT_EDITOR_UI_MODE || act == ACT_PAINTER_UI_MODE ||
                                   act == ACT_MENU_COMBO_STEP || act == ACT_CTRL_RECENTER_STEP ||
                                   act == ACT_CTRL_PRESET_STEP || act == ACT_CTRL_HAND_STEP ||
                                   act == ACT_VIGNETTE_STEP || act == ACT_MIRROR_MODE ||
                                   act == ACT_CTRL_PROFILE_STEP) ? L">" : L"+";
        addBtn(rMinus, act, stepLeft, minusLbl);
        DrawBox(m_dibDC, rVal, RGB(14, 20, 30), RGB(44, 62, 88), 6);
        DrawStr(m_dibDC, m_fontRow, rVal, valStr, RGB(230, 244, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        addBtn(rPlus, act, stepRight, plusLbl);
    };

    // Header Title & Controls
    wchar_t titleBuf[96] = {};
    swprintf_s(titleBuf, ru ? L"TM2 VR — Настройки (%ls)" : L"TM2 VR — Settings (%ls)",
               OpenXRManager::Get().IsInitialized() ? L"OpenXR VR" : (ru ? L"Монитор" : L"Desktop"));
    DrawStr(m_dibDC, m_fontTitle, { 28, 14, 740, 58 }, titleBuf, RGB(145, 224, 255),
            DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    addBtn({ 804, 19, 862, 53 }, ACT_SET_LANG, VR_LANG_EN, L"EN", !ru);
    addBtn({ 868, 19, 926, 53 }, ACT_SET_LANG, VR_LANG_RU, L"RU", ru);
    addBtn({ 940, 19, 998, 53 }, ACT_CLOSE, 0, L"X");

    // 7-Tab row (y=68..108, 7 tabs x 133w + 6px gap)
    const wchar_t* tabNames[7] = {
        ru ? L"Камера"      : L"Camera",
        ru ? L"Руль и FFB"  : L"Wheel & FFB",
        ru ? L"HUD гонки"   : L"Race HUD",
        ru ? L"Экран"       : L"Display",
        L"[EXP]",
        ru ? L"Клавиши"     : L"Keybinds",
        ru ? L"Контроллеры" : L"Controllers"
    };
    for (int t = 0; t < 7; ++t) {
        int x0 = 26 + t * 139;
        addBtn({ x0, 68, x0 + 133, 108 }, ACT_SET_TAB, t, tabNames[t], m_activeTab == t, false, (t == 4));
    }

    // Content background panel
    DrawBox(m_dibDC, { 18, 118, static_cast<LONG>(kWidth - 18), static_cast<LONG>(kHeight - 54) },
            RGB(18, 26, 39), RGB(34, 50, 72), 10);

    wchar_t buf[128] = {};

    if (m_activeTab == 0) {
        // Tab 0: Camera, Seat & Car Model Profile
        std::wstring profW(cfg.activeProfileKey.begin(), cfg.activeProfileKey.end());
        swprintf_s(buf, ru ? L"Профиль авто/режима:  %ls" : L"Active Car Profile:  %ls", profW.c_str());
        DrawBox(m_dibDC, { 26, 128, 734, 162 }, RGB(20, 42, 64), RGB(54, 130, 184), 7);
        DrawStr(m_dibDC, m_fontSmall, { 38, 128, 726, 162 },
                buf, RGB(155, 224, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        addBtn({ 742, 128, static_cast<LONG>(kWidth - 26), 162 }, ACT_RESET_CAR_PROFILE, 0,
               ru ? L"Сбросить эту машину" : L"Reset This Car", false, false, false);

        int y = 176;
        const int dy = 54;

        // 1. Camera Preset
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 540, r.bottom },
                    ru ? L"Пресет камеры" : L"Camera Preset",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 46, 300, ACT_PRESET_STEP, GetPresetNameLoc(cfg.presetIndex, ru));
            y += dy;
        }
        // 2. Seat Offset X
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Смещение камеры влево / вправо (X)" : L"Seat Offset Left / Right (X)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%+.2f m", cfg.offsetX);
            addStepper(r.right - 12, r.top, 46, 160, ACT_OFFSET_X, buf);
            y += dy;
        }
        // 3. Seat Offset Y
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Смещение камеры вверх / вниз (Y)" : L"Seat Offset Up / Down (Y)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%+.2f m", cfg.offsetY);
            addStepper(r.right - 12, r.top, 46, 160, ACT_OFFSET_Y, buf);
            y += dy;
        }
        // 4. Seat Offset Z
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Смещение камеры вперёд / назад (Z)" : L"Seat Offset Forward / Back (Z)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%+.2f m", cfg.offsetZ);
            addStepper(r.right - 12, r.top, 46, 160, ACT_OFFSET_Z, buf);
            y += dy;
        }
        // 5. Horizon Lock
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Фиксация горизонта (на петлях и рампах)" : L"Horizon Lock (Stunts & Loops)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.horizonLock * 100.0f)));
            addStepper(r.right - 12, r.top, 46, 160, ACT_HORIZON_STEP, buf);
            y += dy;
        }
        // 6. Hide Car Glass
        {
            RECT r = addRowBox(y, 46);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 650, r.bottom },
                    ru ? L"Скрывать лобовое стекло в салоне и с капота" : L"Hide Windshield Glass in Cockpit / Hood",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ r.right - 220, r.top + 5, r.right - 12, r.bottom - 5 }, ACT_TOGGLE_GLASS, 0,
                   cfg.disableCarGlassReflections ? (ru ? L"ВКЛ (Скрыто)" : L"ON (Hidden)")
                                                  : (ru ? L"ВЫКЛ (Видно)" : L"OFF (Visible)"),
                   cfg.disableCarGlassReflections);
            y += dy;
        }
        // Per-car info note
        {
            DrawStr(m_dibDC, m_fontSmall, { 34, y + 2, static_cast<LONG>(kWidth - 34), y + 32 },
                    ru ? L"Посадка, позиция 3D-руля и панелей HUD сохраняются отдельно для каждой модели машины."
                       : L"Seat pose, Air Wheel & Race HUD layout save automatically per 3D car model.",
                    RGB(145, 200, 235), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            y += 42;
        }
        // Bottom action buttons
        addBtn({ 26, y, 336, y + 48 }, ACT_RECENTER_VR, 0,
               ru ? L"Рецентрировать VR" : L"Recenter VR Pose", false, true);
        addBtn({ 352, y, 672, y + 48 }, ACT_RESET_OFFSET, 0,
               ru ? L"Сбросить смещение X/Y/Z" : L"Reset Seat X/Y/Z");
        addBtn({ 688, y, static_cast<LONG>(kWidth - 26), y + 48 }, ACT_TOGGLE_HANDEDNESS, 0,
               ru ? L"Руль: Левый <-> Правый" : L"Toggle LHD <-> RHD");
    } else if (m_activeTab == 1) {
        // Tab 1: Wheel & FFB (Air Steering Wheel v2 + Haptics)
        int y = 128;
        const int dy = 48;

        // 1. Driving Steer Mode
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 600, r.bottom },
                    ru ? L"Способ руления VR-контроллерами" : L"VR Controller Steering Mode",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            const bool isAir = (cfg.driveSteerMode == VR_STEER_AIR_WHEEL);
            addBtn({ r.right - 300, r.top + 4, r.right - 12, r.bottom - 4 }, ACT_DRIVE_STEER_MODE, 0,
                   isAir ? (ru ? L"Воздушный руль (3D)" : L"Air Steering Wheel (3D)")
                         : (ru ? L"Стик (Классика)" : L"Thumbstick (Classic)"),
                   isAir);
            y += dy;
        }
        // 2. Air Wheel Lock Angle & Linearity
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"Угол возд. руля" : L"Wheel Lock Angle",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d°", static_cast<int>(std::lround(cfg.airWheelRangeDeg)));
            addStepper(rL.right - 10, rL.top, 42, 110, ACT_AIR_WHEEL_RANGE, buf);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Нелинейность" : L"Steer Linearity",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2f", cfg.airWheelLinearity);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_AIR_WHEEL_LIN, buf);
            y += dy;
        }
        // 3. Sticky Grip & LED RPM Shift Strip
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"Прилипающий хват (тап Grip)" : L"Sticky Wheel Grip (Tap)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 110, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_STICKY_GRIP, 0,
                   cfg.airWheelStickyGrip ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.airWheelStickyGrip);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 320, rR.bottom },
                    ru ? L"LED-тахометр на руле" : L"LED RPM Strip on Rim",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 110, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_WHEEL_LED, 0,
                   cfg.airWheelLedStrip ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.airWheelLedStrip);
            y += dy;
        }
        // 4. Wheel Radius & Hand Reposition / Reset
        {
            RECT rL{ 26, y, 502, y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"Радиус 3D-руля" : L"Air Wheel Radius",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2f m", cfg.wheelRadius);
            addStepper(rL.right - 10, rL.top, 42, 110, ACT_WHEEL_RADIUS, buf);

            addBtn({ 522, y, 834, y + 42 }, ACT_PLACE_WHEEL, 0,
                   ru ? L"Двигать руль рукой (в гонке)" : L"Place Wheel by Hand",
                   false, true);
            addBtn({ 844, y, static_cast<LONG>(kWidth - 26), y + 42 }, ACT_RESET_WHEEL, 0,
                   ru ? L"Сбросить" : L"Reset");
            y += dy;
        }
        // 5. Air Wheel Pseudo-FFB & General VR Driving Haptics
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"Псевдо-FFB возд. руля" : L"Air Wheel Pseudo-FFB",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 110, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_WHEEL_FFB, 0,
                   cfg.airWheelFfb ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.airWheelFfb);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 320, rR.bottom },
                    ru ? L"Виброотдача (VR-руки)" : L"Driving Haptics (VR Only)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 110, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_DRIVING_HAPTICS, 0,
                   cfg.enableDrivingHaptics ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.enableDrivingHaptics);
            y += dy;
        }
        // 6. Haptics Strength & Cockpit-Only
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"Сила вибрации / FFB" : L"Haptics / FFB Gain",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.drivingHapticsStrength * 100.0f)));
            addStepper(rL.right - 10, rL.top, 42, 110, ACT_HAPTICS_STRENGTH, buf);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 270, rR.bottom },
                    ru ? L"Руль/HUD только в салоне" : L"Cockpit-Only Wheel/HUD",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 135, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_COCKPIT_ONLY_HUD, 0,
                   cfg.cockpitOnlyWheelAndHud ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.cockpitOnlyWheelAndHud);
            y += dy + 4;
        }
        // 7. Usage Hint Banner
        {
            RECT hb{ 26, y, static_cast<LONG>(kWidth - 26), y + 76 };
            DrawBox(m_dibDC, hb, RGB(18, 34, 52), RGB(48, 108, 156), 8);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 14, hb.top + 5, hb.right - 14, hb.top + 28 },
                    ru ? L"Псевдо-FFB передаёт нагрузку поворота, занос и грунт на руку (исчезает в прыжке). LED горит на оборотах/Turbo."
                       : L"Pseudo-FFB simulates cornering load, slip & offroad chatter (weightless in air). LEDs show RPM shift & Turbo.",
                    RGB(160, 222, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 14, hb.top + 28, hb.right - 14, hb.top + 51 },
                    ru ? L"Если руки не держат руль, он сам вращается за колёсами. Прилипающий хват: тап Grip захват/сброс (или отвести руку)."
                       : L"When released, 3D wheel follows steering angle automatically. Sticky Grip taps to latch/release or pull hand away.",
                    RGB(155, 232, 200), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 14, hb.top + 51, hb.right - 14, hb.bottom - 5 },
                    ru ? L"Настройка рукой: зажмите Grip и перенесите, правый стик — размер, X — выровнять, Курок / B — готово."
                       : L"Grab-to-Place: hold Grip to move, Right Stick to resize, X to level angle, Trigger or B when done.",
                    RGB(140, 210, 185), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        }
    } else if (m_activeTab == 2) {
        // Tab 2: Modular VR Race HUD (7 Panels + Auto-Restore + Opacity + Minimal Style)
        int y = 124;

        // Row 1: Hide 2D UI + Cockpit Only
        {
            RECT rL{ 26, y, 502, y + 38 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 38 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 315, rL.bottom },
                    ru ? L"Скрывать 2D HUD игры в гонке" : L"Hide Standard 2D Game HUD",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 115, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_HIDE_RACE_HUD, 0,
                   cfg.hideStandardRaceHud ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.hideStandardRaceHud);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 315, rR.bottom },
                    ru ? L"Только в салоне (руль и HUD)" : L"Cockpit-Only Wheel & HUD",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 115, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_COCKPIT_ONLY_HUD, 0,
                   cfg.cockpitOnlyWheelAndHud ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.cockpitOnlyWheelAndHud);
            y += 42;
        }
        // Row 2: Auto-Restore 2D HUD Outside Cockpit + Minimal Frameless Style
        {
            RECT rL{ 26, y, 502, y + 38 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 38 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 315, rL.bottom },
                    ru ? L"Возврат 2D HUD вне салона" : L"Auto-Restore 2D HUD Outside",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 115, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_AUTO_RESTORE_HUD, 0,
                   cfg.autoRestoreHudOutsideCockpit ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.autoRestoreHudOutsideCockpit);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 315, rR.bottom },
                    ru ? L"Минимал (без рамок панелей)" : L"Minimal Frameless HUD Style",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 115, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_HUD_MINIMAL, 0,
                   cfg.hudMinimalStyle ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.hudMinimalStyle);
            y += 42;
        }
        // Row 3: HUD Opacity + Show FPS/ms
        {
            RECT rL{ 26, y, 502, y + 38 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 38 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"Непрозрачность фона" : L"Card Bg Opacity",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.hudPanelOpacity * 100.0f)));
            addStepper(rL.right - 10, rL.top, 38, 100, ACT_HUD_OPACITY, buf);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 315, rR.bottom },
                    ru ? L"FPS и время кадра (ms)" : L"Show FPS & Frametime",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 115, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_PERF_STATS, 0,
                   cfg.showPerfStats ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.showPerfStats);
            y += 44;
        }
        // Rows 4..10: Seven Independent Modular Panels (0..6)
        const wchar_t* panelTitles[HUD_PANEL_COUNT] = {
            ru ? L"Спидометр, обороты и газы"  : L"Speed, RPM & Inputs",
            ru ? L"Таймер и обратный отсчёт"  : L"Race Timer & Countdown",
            ru ? L"Чекпоинты и сплит"        : L"Checkpoints & Split",
            ru ? L"Место, рекорд и медали"     : L"Rank, PB & Medals",
            ru ? L"Колёса, пробуксовка, грунт" : L"4-Wheel Grip & Surface",
            ru ? L"Компас след. чекпоинта"     : L"Next-CP 3D Compass",
            ru ? L"Всплывающий сплит (3.2с)"   : L"Pop-up Split Delta (3.2s)"
        };
        for (int p = 0; p < HUD_PANEL_COUNT; ++p) {
            RECT r = addRowBox(y, 37);
            DrawStr(m_dibDC, m_fontRow, { r.left + 14, r.top, 430, r.bottom },
                    panelTitles[p], RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);

            const bool on = cfg.hudPanelEnabled[p];
            addBtn({ 440, r.top + 3, 536, r.bottom - 3 }, ACT_TOGGLE_HUD_PANEL, p,
                   on ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"), on);

            addBtn({ 550, r.top + 3, 588, r.bottom - 3 }, ACT_HUD_PANEL_WIDTH_DEC, p, L"-");
            RECT rVal{ 594, r.top + 3, 694, r.bottom - 3 };
            DrawBox(m_dibDC, rVal, RGB(14, 20, 30), RGB(44, 62, 88), 6);
            swprintf_s(buf, L"%.2f m", cfg.hudPanels[p].width);
            DrawStr(m_dibDC, m_fontRow, rVal, buf, RGB(230, 244, 255), DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            addBtn({ 700, r.top + 3, 738, r.bottom - 3 }, ACT_HUD_PANEL_WIDTH_INC, p, L"+");

            addBtn({ 754, r.top + 3, r.right - 12, r.bottom - 3 }, ACT_PLACE_HUD_PANEL, p,
                   ru ? L"Двигать рукой (в гонке)" : L"Move by Hand (In Race)", false, true);
            y += 42;
        }
        // Row 11: Enable All 7 + Reset All Positions
        y += 2;
        addBtn({ 26, y, 496, y + 38 }, ACT_ENABLE_ALL_HUD_PANELS, 0,
               ru ? L"Включить все 7 панелей" : L"Enable All 7 Panels");
        addBtn({ 514, y, static_cast<LONG>(kWidth - 26), y + 38 }, ACT_RESET_ALL_HUD_PANELS, 0,
               ru ? L"Сбросить позиции всех 7 панелей" : L"Reset All 7 Panel Positions");
        y += 44;

        // Safety & Hint bar (ends at 592 + 46 = 638)
        {
            RECT hb{ 26, y, static_cast<LONG>(kWidth - 26), y + 46 };
            DrawBox(m_dibDC, hb, RGB(18, 34, 52), RGB(48, 108, 156), 8);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 12, hb.top + 2, hb.right - 12, hb.top + 23 },
                    ru ? L"2D UI игры скрывается в гонке и сам включается на финише, паузе, Tab и подиуме. HUD сохраняется для модели авто."
                       : L"Game 2D UI hides while racing and auto-shows on Finish, Pause, Tab & Podium. HUD saves per 3D car model.",
                    RGB(160, 222, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 12, hb.top + 23, hb.right - 12, hb.bottom - 2 },
                    ru ? L"В режиме перемещения: Grip — двигать, правый стик — размер, X — выровнять, Курок / B — готово."
                       : L"Grab-to-Place: Grip to move/tilt, Right Stick to resize, X to level, Trigger or B when done.",
                    RGB(140, 210, 185), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        }
    } else if (m_activeTab == 3) {
        // Tab 3: Display, Desktop Mirror, 2D HUD & Editor Hints
        int y = 128;
        const int dy = 48;

        // 1. Force Mode
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 600, r.bottom },
                    ru ? L"Режим рендера VR" : L"VR Render Mode",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            const bool isQuad = (cfg.forceMode == VR_FORCE_QUAD);
            addBtn({ r.right - 290, r.top + 4, r.right - 12, r.bottom - 4 }, ACT_FORCE_MODE, 0,
                   isQuad ? (ru ? L"Киноэкран (Quad)" : L"Cinema Quad")
                          : (ru ? L"Авто (Полное 6DoF VR)" : L"Auto (Full 6DoF VR)"),
                   !isQuad);
            y += dy;
        }
        // 2. Native VR Resolution & VR Resolution Scale
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"Нативное VR разрешение" : L"Native Headset VR Res",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 120, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_NATIVE_RES, 0,
                   cfg.nativeVrResolution ? (ru ? L"ВКЛ (VR)" : L"ON (VR)")
                                          : (ru ? L"ВЫКЛ (2D)" : L"OFF (2D)"),
                   cfg.nativeVrResolution);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Масштаб рендера" : L"VR Res Scale",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2fx", cfg.vrResolutionScale);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_RES_SCALE, buf);
            y += dy;
        }
        // 3. Smooth Desktop Mirror Mode & Mirror Zoom
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 205, rL.bottom },
                    ru ? L"Зеркало монитора" : L"Desktop Mirror",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(rL.right - 10, rL.top, 42, 175, ACT_MIRROR_MODE, GetMirrorModeLoc(cfg.desktopMirrorMode, ru));

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Кроп / Зум зеркала" : L"Mirror Crop / Zoom",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2fx", cfg.desktopMirrorZoom);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_MIRROR_ZOOM, buf);
            y += dy;
        }
        // 4. Race HUD Anchor & HUD Height
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 270, rL.bottom },
                    ru ? L"Якорь 2D HUD игры" : L"Game 2D HUD Anchor",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 180, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_HUD_LOCK, 0,
                   cfg.hudHeadLocked ? (ru ? L"За взглядом" : L"Head-Locked")
                                     : (ru ? L"В кабине" : L"Cockpit"),
                   !cfg.hudHeadLocked);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Высота HUD" : L"HUD Height",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%+.2f m", cfg.hudHeightOffset);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_HUD_HEIGHT, buf);
            y += dy;
        }
        // 5. HUD Dist & HUD Width
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"Дистанция HUD" : L"HUD Distance",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2f m", cfg.hudDistance);
            addStepper(rL.right - 10, rL.top, 42, 110, ACT_HUD_DIST, buf);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Ширина HUD" : L"HUD Width",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2f m", cfg.hudWidth);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_HUD_WIDTH, buf);
            y += dy;
        }
        // 6. Map Editor UI Mode & Car Painter UI Mode
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 195, rL.bottom },
                    ru ? L"Редактор карт" : L"Map Editor UI",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(rL.right - 10, rL.top, 42, 175, ACT_EDITOR_UI_MODE, GetEditorUiModeLoc(cfg.editorUiMode, ru));

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 195, rR.bottom },
                    ru ? L"Редактор авто" : L"Car Painter UI",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(rR.right - 10, rR.top, 42, 175, ACT_PAINTER_UI_MODE, GetEditorUiModeLoc(cfg.painterUiMode, ru));
            y += dy;
        }
        // 7. Show 3D Controllers & Disable VSync
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"3D-контроллеры в меню" : L"3D Controllers in Menu",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 110, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_CTRL_MENU_SHOW, 0,
                   cfg.showControllersInMenu ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.showControllersInMenu);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 320, rR.bottom },
                    ru ? L"Отключить VSync игры" : L"Disable Game VSync",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rR.right - 110, rR.top + 4, rR.right - 10, rR.bottom - 4 }, ACT_TOGGLE_VSYNC, 0,
                   cfg.disableVsync ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.disableVsync);
            y += dy;
        }
        // 8. Editor VR Controller Hints Overlay
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 700, r.bottom },
                    ru ? L"Подсказки кнопок VR-контроллеров в редакторах (карта / авто)"
                       : L"Show VR Controller Cheat-Sheet in Editors",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ r.right - 140, r.top + 4, r.right - 12, r.bottom - 4 }, ACT_TOGGLE_EDITOR_HINTS, 0,
                   cfg.showEditorHints ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.showEditorHints);
            y += dy + 4;
        }
        // Hint bar about mirror & resolution
        {
            RECT hb{ 26, y, static_cast<LONG>(kWidth - 26), y + 48 };
            DrawBox(m_dibDC, hb, RGB(18, 34, 52), RGB(48, 108, 156), 8);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 14, hb.top + 4, hb.right - 14, hb.bottom - 4 },
                    ru ? L"Режим зеркала 'Стабильный' убирает мерцание левого/правого глаза и сглаживает тряску головы на мониторе / OBS."
                       : L"'Stabilized' Desktop Mirror removes AER L/R flicker and smooths head jitter for monitor viewing & OBS capture.",
                    RGB(160, 222, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        }
    } else if (m_activeTab == 4) {
        // Tab 4: [EXP] Dedicated Experimental Features (All default OFF / 0% / Neutral)
        int y = 128;

        // Warning Header Banner
        {
            RECT hdr{ 26, y, static_cast<LONG>(kWidth - 26), y + 36 };
            DrawBox(m_dibDC, hdr, RGB(52, 36, 16), RGB(225, 162, 54), 8);
            DrawStr(m_dibDC, m_fontSmall, { hdr.left + 14, hdr.top, hdr.right - 14, hdr.bottom },
                    ru ? L"[EXP] Экспериментальные функции (по умолчанию ВЫКЛ / 0%). Все опции независимы и не влияют на HUD."
                       : L"[EXP] Experimental Features (default OFF / 0%). Independently switchable; safe to tune per comfort.",
                    RGB(255, 220, 130), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            y += 46;
        }
        const int dy = 50;

        // 1. AMD CAS Sharpening (0..100%)
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 640, r.bottom },
                    ru ? L"[EXP] Резкость AMD CAS (Contrast Adaptive Sharpening)"
                       : L"[EXP] AMD CAS VR Sharpening (Contrast Adaptive)",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.casSharpening * 100.0f)));
            addStepper(r.right - 12, r.top, 42, 160, ACT_CAS_SHARPEN, buf);
            y += dy;
        }
        // 2. Dynamic G-Force Head Reaction (0..100%)
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 640, r.bottom },
                    ru ? L"[EXP] Инерция головы от перегрузок (G-Force)"
                       : L"[EXP] Dynamic G-Force Head Inertia (Lateral / Brake / Jump)",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.gForceHeadStrength * 100.0f)));
            addStepper(r.right - 12, r.top, 42, 160, ACT_GFORCE_HEAD, buf);
            y += dy;
        }
        // 3. Look-to-Apex Corner Gaze (0..100%)
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 640, r.bottom },
                    ru ? L"[EXP] Поворот камеры в апекс поворота (Look-to-Apex)"
                       : L"[EXP] Look-to-Apex Dynamic Corner Anticipation",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%d%%", static_cast<int>(std::lround(cfg.lookToApexStrength * 100.0f)));
            addStepper(r.right - 12, r.top, 42, 160, ACT_LOOK_TO_APEX, buf);
            y += dy;
        }
        // 4. Haptic Race Cues (3-2-1-GO & Splits)
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 640, r.bottom },
                    ru ? L"[EXP] Вибросигналы старта (3-2-1-GO) и сплитов чекпоинтов"
                       : L"[EXP] Haptic Race Cues (Countdown 3-2-1-GO & Faster/Slower CP)",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ r.right - 220, r.top + 4, r.right - 12, r.bottom - 4 }, ACT_TOGGLE_HAPTIC_CUES, 0,
                   cfg.enableHapticRaceCues ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.enableHapticRaceCues, false, cfg.enableHapticRaceCues);
            y += dy;
        }
        // 5. Comfort Vignette
        {
            RECT r = addRowBox(y, 42);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 640, r.bottom },
                    ru ? L"[EXP] Виньетка комфорта при резких разворотах и трюках"
                       : L"[EXP] Comfort Vignette (Dynamic Spin / Air Blinders)",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 42, 180, ACT_VIGNETTE_STEP, GetVignetteLoc(cfg.comfortVignette, ru));
            y += dy;
        }
        // 6. World Scale & IPD Scale
        {
            RECT rL{ 26, y, 502, y + 42 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 42 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 215, rL.bottom },
                    ru ? L"[EXP] Масштаб мира" : L"[EXP] World Scale",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2fx", cfg.worldScale);
            addStepper(rL.right - 10, rL.top, 42, 110, ACT_WORLD_SCALE, buf);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"[EXP] Масштаб IPD" : L"[EXP] IPD Scale",
                    RGB(255, 228, 168), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2fx", cfg.ipdScale);
            addStepper(rR.right - 10, rR.top, 42, 110, ACT_IPD_SCALE, buf);
            y += dy + 4;
        }
        // 7. Reset All [EXP]
        addBtn({ 26, y, static_cast<LONG>(kWidth - 26), y + 44 }, ACT_RESET_EXP_DEFAULTS, 0,
               ru ? L"Сбросить все [EXP] настройки к безопасным (ВЫКЛ)"
                  : L"Reset All [EXP] Settings to Safe Defaults (OFF)",
               false, false, true);
        y += 52;

        // Info note
        {
            RECT hb{ 26, y, static_cast<LONG>(kWidth - 26), y + 46 };
            DrawBox(m_dibDC, hb, RGB(28, 30, 42), RGB(98, 86, 56), 8);
            DrawStr(m_dibDC, m_fontSmall, { hb.left + 14, hb.top + 4, hb.right - 14, hb.bottom - 4 },
                    ru ? L"G-Force и Look-to-Apex синхронизированы для левого и правого глаза (0 паразитного стерео-разъезда). Быстрый сплит: 2x тик."
                       : L"G-Force & Look-to-Apex are stereo-locked across both eyes. Haptic splits: crisp double-tap (faster) vs heavy thump (slower).",
                    RGB(235, 210, 155), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        }
    } else if (m_activeTab == 5) {
        // Tab 5: Keybinds (all 15 actions, 2 columns)
        DrawStr(m_dibDC, m_fontSmall, { 32, 124, static_cast<LONG>(kWidth - 32), 148 },
                ru ? L"Нажмите на клавишу справа, затем нажмите нужную комбинацию (Esc — отмена, Del/Bksp — отвязать):"
                   : L"Click any bind button on the right, then press a key or combo (Esc: cancel, Del/Bksp: unbind):",
                RGB(165, 200, 230), DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        for (int i = 0; i < HK_COUNT; ++i) {
            const int col = (i < 8) ? 0 : 1;
            const int row = (i < 8) ? i : (i - 8);
            const int x0 = (col == 0) ? 28 : 518;
            const int x1 = (col == 0) ? 506 : 996;
            const int y0 = 154 + row * 52;
            const int y1 = y0 + 44;

            DrawBox(m_dibDC, { x0, y0, x1, y1 }, RGB(22, 32, 46), RGB(36, 52, 74), 7);
            DrawStr(m_dibDC, m_fontRow, { x0 + 12, y0, x1 - 196, y1 },
                    GetHotkeyLabelLoc(i, ru), RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);

            RECT btnRc{ x1 - 188, y0 + 4, x1 - 8, y1 - 4 };
            const bool isCap = (capAct == i);
            wchar_t keyLbl[64] = {};
            if (isCap) {
                wcscpy_s(keyLbl, ru ? L"Нажмите..." : L"Press key...");
            } else {
                FormatKeyBindW(cfg.keybinds[i], keyLbl, sizeof(keyLbl) / sizeof(keyLbl[0]));
            }
            const int id = nextId++;
            m_widgets.push_back({ id, btnRc, ACT_START_BIND, i, true });
            const bool hov = (id == m_hoverWidgetId);
            COLORREF bFill = isCap ? RGB(175, 108, 22) : (hov ? RGB(44, 72, 108) : RGB(28, 44, 66));
            COLORREF bEdge = isCap ? RGB(255, 210, 90) : (hov ? RGB(120, 220, 255) : RGB(62, 92, 128));
            DrawBox(m_dibDC, btnRc, bFill, bEdge, 6);
            DrawStr(m_dibDC, m_fontSmall, btnRc, keyLbl,
                    isCap ? RGB(255, 250, 220) : RGB(220, 242, 255),
                    DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }

        // Compact 60%/80% + Reset defaults buttons
        addBtn({ 28, 582, 506, 632 }, ACT_PRESET_COMPACT_KEYS, 0,
               ru ? L"Предустановка 60%/80% (Alt + Стрелки / W,S,R)"
                  : L"60%/80% Compact Preset (Alt + Arrows / W,S,R)",
               false, true);
        addBtn({ 518, 582, 996, 632 }, ACT_RESET_DEFAULT_KEYS, 0,
               ru ? L"Сбросить все бинды (F5–F12 + Numpad)"
                  : L"Reset Default Keys (F5–F12 + Numpad)");
    } else {
        // Tab 6: VR Controllers (Multi-Profile Auto/Manual + Shortcuts + Editor VR)
        int y = 124;

        // 0. Live Detected vs Active OpenXR Profile Banner
        {
            int detProf = VR_CTRL_PROF_OCULUS_TOUCH;
            char sysName[256] = {};
            char xrPath[128] = {};
            const int effProf = OpenXRManager::Get().GetEffectiveControllerProfile(
                detProf, sysName, sizeof(sysName), xrPath, sizeof(xrPath));
            const wchar_t* effW = GetCtrlProfileLoc(effProf, ru);
            const wchar_t* detW = GetCtrlProfileLoc(detProf, ru);
            const char* rawHint = (xrPath[0] != '\0') ? xrPath : (sysName[0] != '\0' ? sysName : "N/A");
            std::wstring rawW(rawHint, rawHint + strlen(rawHint));
            wchar_t profMsg[192] = {};
            swprintf_s(profMsg,
                       ru ? L"Активный профиль: %ls   |   Авто OpenXR: %ls   (%ls)"
                          : L"Active Profile: %ls   |   Auto-Detected: %ls   (%ls)",
                       effW, detW, rawW.c_str());
            DrawBox(m_dibDC, { 26, y, static_cast<LONG>(kWidth - 26), y + 34 },
                    RGB(20, 42, 64), RGB(54, 130, 184), 7);
            DrawStr(m_dibDC, m_fontSmall, { 38, y, static_cast<LONG>(kWidth - 38), y + 34 },
                    profMsg, RGB(155, 224, 255), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            y += 40;
        }

        // 1. Controller Profile (Auto / Manual Override)
        {
            RECT r = addRowBox(y, 40);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 530, r.bottom },
                    ru ? L"Профиль контроллеров (OpenXR)" : L"Controller Profile (Auto / Manual)",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 40, 260, ACT_CTRL_PROFILE_STEP, GetCtrlProfileLoc(cfg.controllerProfile, ru));
            y += 46;
        }
        // 2. Enable VR Controllers & Stick Deadzone (2 halves)
        {
            RECT rL{ 26, y, 502, y + 40 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 40 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"VR-контроллеры (UI и гонка)" : L"Enable VR Controllers",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 110, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_CONTROLLERS, 0,
                   cfg.enableControllers ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.enableControllers);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Мёртвая зона стика" : L"Stick Deadzone",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2f", cfg.stickDeadzone);
            addStepper(rR.right - 10, rR.top, 40, 120, ACT_DEADZONE_STEP, buf);
            y += 46;
        }
        // 3. Open VR Menu Combo
        {
            RECT r = addRowBox(y, 40);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 530, r.bottom },
                    ru ? L"Открытие меню VR с контроллеров" : L"VR Controller Menu Toggle",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 40, 300, ACT_MENU_COMBO_STEP, GetMenuComboLoc(cfg.menuCtrlCombo, ru));
            y += 43;
        }
        // Hint note on Tap-vs-Hold
        {
            DrawStr(m_dibDC, m_fontSmall, { 34, y, static_cast<LONG>(kWidth - 34), y + 20 },
                    ru ? L"Короткий клик выполняет обычную кнопку (A — подтвердить / поворот), удержание открывает меню VR."
                       : L"Short tap runs normal button (A: confirm / rotate); hold opens VR Settings without firing normal click.",
                    RGB(145, 200, 235), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            y += 24;
        }
        // 4. Race Shortcut: Recenter VR
        {
            RECT r = addRowBox(y, 40);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Кнопка: Рецентрировать VR" : L"Shortcut: Recenter VR",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 40, 220, ACT_CTRL_RECENTER_STEP, GetCtrlBtnLoc(cfg.ctrlBindRecenter, ru));
            y += 45;
        }
        // 5. Race Shortcut: Next Preset
        {
            RECT r = addRowBox(y, 40);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Кнопка: Следующий пресет камеры" : L"Shortcut: Next Camera Preset",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 40, 220, ACT_CTRL_PRESET_STEP, GetCtrlBtnLoc(cfg.ctrlBindPreset, ru));
            y += 45;
        }
        // 6. Race Shortcut: LHD <-> RHD
        {
            RECT r = addRowBox(y, 40);
            DrawStr(m_dibDC, m_fontRow, { r.left + 16, r.top, 560, r.bottom },
                    ru ? L"Кнопка: Левый / правый руль" : L"Shortcut: Toggle LHD / RHD",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addStepper(r.right - 12, r.top, 40, 220, ACT_CTRL_HAND_STEP, GetCtrlBtnLoc(cfg.ctrlBindHandedness, ru));
            y += 45;
        }
        // 7. Editor VR & Map World Scale
        {
            RECT rL{ 26, y, 502, y + 40 };
            RECT rR{ 522, y, static_cast<LONG>(kWidth - 26), y + 40 };
            DrawBox(m_dibDC, rL, RGB(22, 32, 46), RGB(36, 52, 74), 8);
            DrawBox(m_dibDC, rR, RGB(22, 32, 46), RGB(36, 52, 74), 8);

            DrawStr(m_dibDC, m_fontRow, { rL.left + 14, rL.top, rL.left + 320, rL.bottom },
                    ru ? L"VR-режим в редакторах" : L"Enable VR in Editors",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            addBtn({ rL.right - 110, rL.top + 4, rL.right - 10, rL.bottom - 4 }, ACT_TOGGLE_EDITOR_VR, 0,
                   cfg.enableEditorVR ? (ru ? L"ВКЛ" : L"ON") : (ru ? L"ВЫКЛ" : L"OFF"),
                   cfg.enableEditorVR);

            DrawStr(m_dibDC, m_fontRow, { rR.left + 14, rR.top, rR.left + 215, rR.bottom },
                    ru ? L"Масштаб карты" : L"Map World Scale",
                    RGB(235, 242, 250), DT_SINGLELINE | DT_LEFT | DT_VCENTER);
            swprintf_s(buf, L"%.2fx", cfg.editorMapWorldScale);
            addStepper(rR.right - 10, rR.top, 40, 120, ACT_MAP_SCALE_STEP, buf);
            y += 46;
        }
        // Bottom Reset (580 + 42 = 622 <= 644!)
        addBtn({ 26, y, static_cast<LONG>(kWidth - 26), y + 42 }, ACT_RESET_CONTROLLER_BINDS, 0,
               ru ? L"Сбросить настройки контроллеров по умолчанию" : L"Reset Controller Settings to Defaults");
    }

    // Footer status bar (y=656..692)
    DrawBox(m_dibDC, { 18, static_cast<LONG>(kHeight - 46), static_cast<LONG>(kWidth - 18), static_cast<LONG>(kHeight - 10) },
            RGB(14, 21, 32), RGB(32, 48, 70), 8);

    const ULONGLONG now = GetTickCount64();
    const bool showStatus = (capAct >= 0) || (!m_statusMsg.empty() && (now - m_statusMsgMs) < 3500);
    wchar_t toggleKeyW[64] = {};
    FormatKeyBindW(cfg.keybinds[HK_TOGGLE_MENU], toggleKeyW, sizeof(toggleKeyW) / sizeof(toggleKeyW[0]));
    wchar_t defaultFooter[160] = {};
    swprintf_s(defaultFooter,
               ru ? L"Меню: [%ls] / %ls   |   Esc — закрыть   |   Изменения сразу в tm2_vr.ini"
                  : L"Menu: [%ls] / %ls   |   Esc: close   |   Auto-saved to tm2_vr.ini",
               toggleKeyW, GetMenuComboLoc(cfg.menuCtrlCombo, ru));

    DrawStr(m_dibDC, m_fontSmall,
            { 32, static_cast<LONG>(kHeight - 44), static_cast<LONG>(kWidth - 32), static_cast<LONG>(kHeight - 12) },
            showStatus ? m_statusMsg.c_str() : defaultFooter,
            (capAct >= 0) ? RGB(255, 216, 110) : (showStatus ? RGB(130, 240, 175) : RGB(150, 180, 210)),
            DT_SINGLELINE | DT_LEFT | DT_VCENTER);

    GdiFlush();

    // Fix up alpha + rounded card AA + premultiplied RGB
    uint32_t* px = static_cast<uint32_t*>(m_dibPixels);
    constexpr float kRad = 18.0f;
    constexpr float kHalfW = 0.5f * static_cast<float>(kWidth) - kRad;
    constexpr float kHalfH = 0.5f * static_cast<float>(kHeight) - kRad;
    constexpr float kCenterX = 0.5f * static_cast<float>(kWidth);
    constexpr float kCenterY = 0.5f * static_cast<float>(kHeight);

    for (uint32_t y = 0; y < kHeight; ++y) {
        const float dy = std::fabs((static_cast<float>(y) + 0.5f) - kCenterY) - kHalfH;
        const bool midY = (dy <= 0.0f);
        uint32_t* row = px + static_cast<size_t>(y) * kWidth;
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
            const uint32_t r = (c >> 16) & 0xFFu;
            const uint32_t g = (c >> 8) & 0xFFu;
            const uint32_t b = c & 0xFFu;
            const uint32_t a = (cov * 242u + 127u) / 255u;
            const uint32_t pr = (r * a + 127u) / 255u;
            const uint32_t pg = (g * a + 127u) / 255u;
            const uint32_t pb = (b * a + 127u) / 255u;
            row[x] = (a << 24) | (pr << 16) | (pg << 8) | pb;
        }
    }

    m_context->UpdateSubresource(m_tex, 0, nullptr, m_dibPixels, kWidth * 4u, 0);
    m_dirty.store(false, std::memory_order_release);
}

void VRSettingsUI::BlitToRTV(ID3D11RenderTargetView* rtv, uint32_t vpX, uint32_t vpY, uint32_t vpW, uint32_t vpH,
                             bool targetIsSrgb, bool clearTargetBeforeDraw, float ptrU, float ptrV, bool ptrVisible) {
    if (!m_context || !rtv || !m_vs || !m_ps || !m_tex || vpW == 0 || vpH == 0) return;

    const ULONGLONG now = GetTickCount64();
    if (!m_statusMsg.empty() && m_capturingAction.load(std::memory_order_acquire) < 0 &&
        (now - m_statusMsgMs) >= 3500) {
        m_statusMsg.clear();
        m_dirty.store(true, std::memory_order_release);
    }
    if (m_dirty.load(std::memory_order_acquire)) {
        RebuildCanvasAndUploadLocked();
    }

    SettingsStateBackup guard(m_context);

    if (clearTargetBeforeDraw) {
        const float clr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_context->ClearRenderTargetView(rtv, clr);
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* p = static_cast<SettingsCBData*>(mapped.pData);
        p->cursorU = ptrU;
        p->cursorV = ptrV;
        p->cursorVisible = ptrVisible ? 1.0f : 0.0f;
        p->pad0 = 0.0f;
        p->texW = static_cast<float>(kWidth);
        p->texH = static_cast<float>(kHeight);
        p->isSrgbTarget = targetIsSrgb ? 1.0f : 0.0f;
        p->pad1 = 0.0f;
        m_context->Unmap(m_cb, 0);
    }

    m_context->OMSetRenderTargets(1, &rtv, nullptr);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = static_cast<float>(vpX);
    vp.TopLeftY = static_cast<float>(vpY);
    vp.Width = static_cast<float>(vpW);
    vp.Height = static_cast<float>(vpH);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rs);

    const float bf[4] = { 0, 0, 0, 0 };
    D3D11Hook::CallOriginalOMSetBlendState(
        m_context, clearTargetBeforeDraw ? m_blendReplace : m_blendAlpha, bf, 0xFFFFFFFFu);
    m_context->OMSetDepthStencilState(m_dss, 0);

    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_context->VSSetShader(m_vs, nullptr, 0);
    m_context->PSSetShader(m_ps, nullptr, 0);
    m_context->GSSetShader(nullptr, nullptr, 0);
    m_context->HSSetShader(nullptr, nullptr, 0);
    m_context->DSSetShader(nullptr, nullptr, 0);

    ID3D11ShaderResourceView* srv = targetIsSrgb ? m_srvSrgb : m_srvUnorm;
    m_context->PSSetShaderResources(0, 1, &srv);
    m_context->PSSetSamplers(0, 1, &m_sampler);
    m_context->PSSetConstantBuffers(0, 1, &m_cb);

    m_context->Draw(3, 0);
}

bool VRSettingsUI::RenderToRTV(ID3D11RenderTargetView* targetRTV, uint32_t targetW, uint32_t targetH, bool targetIsSrgb) {
    if (!m_open.load(std::memory_order_acquire) || !targetRTV || targetW == 0 || targetH == 0) return false;
    std::lock_guard<std::mutex> lock(m_uiMutex);
    if (!m_open.load(std::memory_order_acquire) || !m_device || !m_context) return false;

    const bool ptrVis = m_vrPtrValid || m_mousePtrValid;
    const float ptrU = m_vrPtrValid ? m_vrPtrU : m_mousePtrU;
    const float ptrV = m_vrPtrValid ? m_vrPtrV : m_mousePtrV;
    BlitToRTV(targetRTV, 0, 0, targetW, targetH, targetIsSrgb, true, ptrU, ptrV, ptrVis);
    return true;
}

void VRSettingsUI::UpdateDesktopOverlayRect(uint32_t bbW, uint32_t bbH) {
    if (bbW == 0 || bbH == 0) return;
    const float panelAspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
    const float bbAspect = static_cast<float>(bbW) / static_cast<float>(bbH);
    float normH = 0.78f;
    float normW = normH * panelAspect / bbAspect;
    if (normW > 0.90f) {
        normW = 0.90f;
        normH = normW * bbAspect / panelAspect;
    }
    m_deskRectW = normW;
    m_deskRectH = normH;
    m_deskRectL = 0.5f * (1.0f - normW);
    m_deskRectT = 0.5f * (1.0f - normH);
}

void VRSettingsUI::RenderToBackBuffer(ID3D11Texture2D* backBuffer) {
    if (!m_open.load(std::memory_order_acquire) || !backBuffer) return;
    std::lock_guard<std::mutex> lock(m_uiMutex);
    if (!m_open.load(std::memory_order_acquire) || !m_device || !m_context) return;

    D3D11_TEXTURE2D_DESC bbDesc{};
    backBuffer->GetDesc(&bbDesc);
    if (bbDesc.Width < 64 || bbDesc.Height < 64) return;

    UpdateDesktopOverlayRect(bbDesc.Width, bbDesc.Height);

    ID3D11RenderTargetView* bbRTV = nullptr;
    HRESULT hr = S_OK;
    if (IsTypelessFormat(bbDesc.Format)) {
        D3D11_RENDER_TARGET_VIEW_DESC rtvd{};
        rtvd.Format = ResolveTypedRtvFormat(bbDesc.Format);
        rtvd.ViewDimension = (bbDesc.SampleDesc.Count > 1)
            ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        hr = m_device->CreateRenderTargetView(backBuffer, &rtvd, &bbRTV);
    } else {
        hr = m_device->CreateRenderTargetView(backBuffer, nullptr, &bbRTV);
    }
    if (FAILED(hr) || !bbRTV) return;

    D3D11_RENDER_TARGET_VIEW_DESC effRtvDesc{};
    bbRTV->GetDesc(&effRtvDesc);
    const bool isSrgb = IsSrgbFormat(effRtvDesc.Format);

    const uint32_t vpX = static_cast<uint32_t>(std::lround(m_deskRectL * static_cast<float>(bbDesc.Width)));
    const uint32_t vpY = static_cast<uint32_t>(std::lround(m_deskRectT * static_cast<float>(bbDesc.Height)));
    const uint32_t vpW = (std::max)(64u, static_cast<uint32_t>(std::lround(m_deskRectW * static_cast<float>(bbDesc.Width))));
    const uint32_t vpH = (std::max)(64u, static_cast<uint32_t>(std::lround(m_deskRectH * static_cast<float>(bbDesc.Height))));

    // Track physical desktop mouse cursor movement without fighting VR laser hover
    HWND hwnd = nullptr;
    {
        std::lock_guard<std::mutex> hlock(m_hwndMutex);
        hwnd = m_attachedHwnd;
    }
    if (hwnd && IsWindow(hwnd) && !m_vrPtrValid) {
        POINT screenPt{};
        if (GetCursorPos(&screenPt)) {
            if (!m_hasDeskCursorPt) {
                m_lastDeskCursorPt = screenPt;
                m_hasDeskCursorPt = true;
            } else if (screenPt.x != m_lastDeskCursorPt.x || screenPt.y != m_lastDeskCursorPt.y || !OpenXRManager::Get().IsInitialized()) {
                m_lastDeskCursorPt = screenPt;
                POINT pt = screenPt;
                if (ScreenToClient(hwnd, &pt)) {
                    float u = 0.5f, v = 0.5f;
                    bool inside = false;
                    if (ClientPointToPanelUV(hwnd, pt.x, pt.y, u, v, inside) && inside) {
                        m_mousePtrValid = true;
                        m_mousePtrU = u;
                        m_mousePtrV = v;
                        const int px = std::clamp(static_cast<int>(u * kWidth), 0, static_cast<int>(kWidth - 1));
                        const int py = std::clamp(static_cast<int>(v * kHeight), 0, static_cast<int>(kHeight - 1));
                        const int hid = HitTestLocked(px, py);
                        if (hid != m_hoverWidgetId) {
                            m_hoverWidgetId = hid;
                            m_dirty.store(true, std::memory_order_release);
                        }
                    } else {
                        m_mousePtrValid = false;
                        if (m_hoverWidgetId != -1) {
                            m_hoverWidgetId = -1;
                            m_dirty.store(true, std::memory_order_release);
                        }
                    }
                }
            }
        }
    }

    const bool ptrVis = m_mousePtrValid || m_vrPtrValid;
    const float ptrU = m_vrPtrValid ? m_vrPtrU : m_mousePtrU;
    const float ptrV = m_vrPtrValid ? m_vrPtrV : m_mousePtrV;
    BlitToRTV(bbRTV, vpX, vpY, vpW, vpH, isSrgb, false, ptrU, ptrV, ptrVis);

    bbRTV->Release();
}

void VRSettingsUI::TickFlatMode(IDXGISwapChain* swapChain, ID3D11Texture2D* backBuffer) {
    if (!swapChain || !backBuffer) return;

    DXGI_SWAP_CHAIN_DESC sd{};
    if (SUCCEEDED(swapChain->GetDesc(&sd)) && sd.OutputWindow) {
        AttachWindow(sd.OutputWindow);
    }

    // Poll configured menu toggle hotkey in flat monitor mode
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId()) {
        if (IsCapturingKey() || WasKeyCaptureJustFinished()) {
            KeyBind kb{};
            {
                std::lock_guard<std::mutex> lock(GetVRConfigMutex());
                kb = GetVRConfig().keybinds[HK_TOGGLE_MENU];
            }
            const bool down = (kb.vk > 0) && ((GetAsyncKeyState(kb.vk) & 0x8000) != 0) &&
                              (ReadCurrentMods() == kb.mods);
            m_prevFlatMenuKeyDown = down;
        } else {
            KeyBind kb{};
            {
                std::lock_guard<std::mutex> lock(GetVRConfigMutex());
                kb = GetVRConfig().keybinds[HK_TOGGLE_MENU];
            }
            const bool down = (kb.vk > 0) && ((GetAsyncKeyState(kb.vk) & 0x8000) != 0) &&
                              (ReadCurrentMods() == kb.mods);
            if (down && !m_prevFlatMenuKeyDown) {
                ToggleOpen();
            }
            m_prevFlatMenuKeyDown = down;
        }
    } else {
        m_prevFlatMenuKeyDown = false;
    }

    if (!IsOpen()) return;
    if (IsCapturingKey()) {
        PollKeyCaptureFallback();
    }

    ID3D11Device* dev = nullptr;
    if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&dev))) && dev) {
        ID3D11DeviceContext* ctx = nullptr;
        dev->GetImmediateContext(&ctx);
        if (ctx) {
            Initialize(dev, ctx);
            ctx->Release();
        }
        dev->Release();
    }

    RenderToBackBuffer(backBuffer);
}

bool VRSettingsUI::UpdateVRPointer(bool hitValid, float u, float v, bool triggerDown,
                                   bool& outHapticClick, bool& outHapticHover) {
    outHapticClick = false;
    outHapticHover = false;

    bool needRecenter = false;
    int startReposMode = 0;
    bool openAfter = true;
    {
        std::lock_guard<std::mutex> lock(m_uiMutex);
        if (!m_open.load(std::memory_order_acquire)) {
            m_prevVrTrig = false;
            m_vrPtrValid = false;
            m_vrRepeatWidgetId = -1;
            return false;
        }

        const ULONGLONG now = GetTickCount64();
        m_vrPtrValid = hitValid;
        if (hitValid) {
            m_vrPtrU = std::clamp(u, 0.0f, 1.0f);
            m_vrPtrV = std::clamp(v, 0.0f, 1.0f);
            const int px = std::clamp(static_cast<int>(m_vrPtrU * kWidth), 0, static_cast<int>(kWidth - 1));
            const int py = std::clamp(static_cast<int>(m_vrPtrV * kHeight), 0, static_cast<int>(kHeight - 1));
            const int hid = HitTestLocked(px, py);
            if (hid != m_hoverWidgetId) {
                if (hid != -1) outHapticHover = true;
                m_hoverWidgetId = hid;
                m_dirty.store(true, std::memory_order_release);
            }

            if (triggerDown && !m_prevVrTrig) {
                if (hid != -1) {
                    for (const auto& w : m_widgets) {
                        if (w.id == hid) {
                            ExecuteWidgetActionLocked(w.action, w.param, needRecenter, startReposMode);
                            outHapticClick = true;
                            if (IsRepeatableAction(w.action)) {
                                m_vrRepeatWidgetId = hid;
                                m_vrRepeatNextMs = now + 380;
                            } else {
                                m_vrRepeatWidgetId = -1;
                            }
                            break;
                        }
                    }
                }
            } else if (triggerDown && m_vrRepeatWidgetId != -1 && m_vrRepeatWidgetId == hid && now >= m_vrRepeatNextMs) {
                for (const auto& w : m_widgets) {
                    if (w.id == hid && IsRepeatableAction(w.action)) {
                        ExecuteWidgetActionLocked(w.action, w.param, needRecenter, startReposMode);
                        outHapticHover = true;
                        m_vrRepeatNextMs = now + 95;
                        break;
                    }
                }
            } else if (!triggerDown) {
                m_vrRepeatWidgetId = -1;
            }
        } else {
            if (m_hoverWidgetId != -1) {
                m_hoverWidgetId = -1;
                m_dirty.store(true, std::memory_order_release);
            }
            m_vrRepeatWidgetId = -1;
        }

        m_prevVrTrig = triggerDown;
        openAfter = m_open.load(std::memory_order_acquire);
    }

    if (needRecenter) {
        OpenXRManager::Get().RecenterAll();
    }
    if (startReposMode != 0) {
        OpenXRManager::Get().StartRepositionMode(startReposMode);
    }
    return openAfter;
}

void VRSettingsUI::ClearVRPointer() {
    std::lock_guard<std::mutex> lock(m_uiMutex);
    m_vrPtrValid = false;
    m_prevVrTrig = false;
    m_vrRepeatWidgetId = -1;
}

void VRSettingsUI::PollKeyCaptureFallback() {
    if (!IsCapturingKey()) return;
    if ((GetTickCount64() - m_captureStartMs.load(std::memory_order_acquire)) < 140) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) return;

    std::lock_guard<std::mutex> lock(m_uiMutex);
    if (!IsCapturingKey()) return;

    const uint8_t mods = ReadCurrentMods();
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        CompleteKeyCaptureLocked(VK_ESCAPE, 0);
        return;
    }
    for (int vk = 8; vk <= 254; ++vk) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON ||
            vk == VK_XBUTTON1 || vk == VK_XBUTTON2 || vk == VK_ESCAPE) {
            continue;
        }
        if (IsModifierVK(vk)) continue;
        if (GetAsyncKeyState(vk) & 0x8000) {
            CompleteKeyCaptureLocked(vk, mods);
            return;
        }
    }
}

bool VRSettingsUI::ClientPointToPanelUV(HWND hwnd, int clientX, int clientY,
                                        float& outU, float& outV, bool& outInside) const {
    outU = 0.5f;
    outV = 0.5f;
    outInside = false;
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    const int cw = rc.right - rc.left;
    const int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0 || m_deskRectW <= 1e-4f || m_deskRectH <= 1e-4f) return false;

    const float nx = static_cast<float>(clientX) / static_cast<float>(cw);
    const float ny = static_cast<float>(clientY) / static_cast<float>(ch);
    const float u = (nx - m_deskRectL) / m_deskRectW;
    const float v = (ny - m_deskRectT) / m_deskRectH;
    outU = u;
    outV = v;
    outInside = (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f);
    return true;
}

LRESULT CALLBACK VRSettingsUI::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return VRSettingsUI::Get().HandleWndProc(hwnd, msg, wp, lp);
}

LRESULT VRSettingsUI::HandleWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_hwndMutex);
        orig = m_origWndProc;
    }

    if (m_open.load(std::memory_order_acquire)) {
        if (msg == WM_MOUSEMOVE) {
            const int cx = static_cast<int>(static_cast<short>(LOWORD(lp)));
            const int cy = static_cast<int>(static_cast<short>(HIWORD(lp)));
            std::lock_guard<std::mutex> lock(m_uiMutex);
            float u = 0.5f, v = 0.5f;
            bool inside = false;
            if (ClientPointToPanelUV(hwnd, cx, cy, u, v, inside) && inside) {
                m_mousePtrValid = true;
                m_mousePtrU = u;
                m_mousePtrV = v;
                const int px = std::clamp(static_cast<int>(u * kWidth), 0, static_cast<int>(kWidth - 1));
                const int py = std::clamp(static_cast<int>(v * kHeight), 0, static_cast<int>(kHeight - 1));
                const int hid = HitTestLocked(px, py);
                if (hid != m_hoverWidgetId) {
                    m_hoverWidgetId = hid;
                    m_dirty.store(true, std::memory_order_release);
                }
                return 0;
            }
            m_mousePtrValid = false;
            if (m_hoverWidgetId != -1) {
                m_hoverWidgetId = -1;
                m_dirty.store(true, std::memory_order_release);
            }
        } else if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            const int cx = static_cast<int>(static_cast<short>(LOWORD(lp)));
            const int cy = static_cast<int>(static_cast<short>(HIWORD(lp)));
            bool needRecenter = false;
            int startReposMode = 0;
            bool consumed = false;
            {
                std::lock_guard<std::mutex> lock(m_uiMutex);
                float u = 0.5f, v = 0.5f;
                bool inside = false;
                if (ClientPointToPanelUV(hwnd, cx, cy, u, v, inside) && inside) {
                    consumed = true;
                    m_mousePtrValid = true;
                    m_mousePtrU = u;
                    m_mousePtrV = v;
                    const int px = std::clamp(static_cast<int>(u * kWidth), 0, static_cast<int>(kWidth - 1));
                    const int py = std::clamp(static_cast<int>(v * kHeight), 0, static_cast<int>(kHeight - 1));
                    const int hid = HitTestLocked(px, py);
                    m_hoverWidgetId = hid;
                    m_pressedWidgetId = hid;
                    if (hid != -1) {
                        for (const auto& w : m_widgets) {
                            if (w.id == hid) {
                                ExecuteWidgetActionLocked(w.action, w.param, needRecenter, startReposMode);
                                break;
                            }
                        }
                    } else if (m_capturingAction.load(std::memory_order_acquire) >= 0) {
                        m_capturingAction.store(-1, std::memory_order_release);
                        m_captureFinishMs.store(GetTickCount64(), std::memory_order_release);
                        m_dirty.store(true, std::memory_order_release);
                    }
                }
            }
            if (needRecenter) {
                OpenXRManager::Get().RecenterAll();
            }
            if (startReposMode != 0) {
                OpenXRManager::Get().StartRepositionMode(startReposMode);
            }
            if (consumed) return 0;
        } else if (msg == WM_LBUTTONUP) {
            const int cx = static_cast<int>(static_cast<short>(LOWORD(lp)));
            const int cy = static_cast<int>(static_cast<short>(HIWORD(lp)));
            std::lock_guard<std::mutex> lock(m_uiMutex);
            m_pressedWidgetId = -1;
            float u = 0.5f, v = 0.5f;
            bool inside = false;
            if (ClientPointToPanelUV(hwnd, cx, cy, u, v, inside) && inside) {
                return 0;
            }
        } else if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_MOUSEWHEEL) {
            const int cx = static_cast<int>(static_cast<short>(LOWORD(lp)));
            const int cy = static_cast<int>(static_cast<short>(HIWORD(lp)));
            std::lock_guard<std::mutex> lock(m_uiMutex);
            float u = 0.5f, v = 0.5f;
            bool inside = false;
            if (ClientPointToPanelUV(hwnd, cx, cy, u, v, inside) && inside) {
                return 0;
            }
        } else if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
            const int vk = static_cast<int>(wp);
            const bool isRepeat = (lp & (1LL << 30)) != 0;
            if (IsCapturingKey()) {
                if (!isRepeat && !IsModifierVK(vk)) {
                    std::lock_guard<std::mutex> lock(m_uiMutex);
                    CompleteKeyCaptureLocked(vk, ReadCurrentMods());
                }
                return 0;
            }
            if (vk == VK_ESCAPE) {
                SetOpen(false);
                return 0;
            }
        } else if (msg == WM_CHAR || msg == WM_SYSCHAR) {
            if (IsCapturingKey() || WasKeyCaptureJustFinished()) {
                return 0;
            }
        } else if (msg == WM_SYSCOMMAND && (wp & 0xFFF0u) == SC_KEYMENU) {
            if (IsCapturingKey() || WasKeyCaptureJustFinished()) {
                return 0;
            }
        }
    }

    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp)
                : DefWindowProcW(hwnd, msg, wp, lp);
}
