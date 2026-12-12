#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "log.h"

enum VRForceMode : int {
    VR_FORCE_AUTO = 0,
    VR_FORCE_AER = 1,
    VR_FORCE_QUAD = 2
};

enum EditorUiMode : int {
    EDITOR_UI_WRIST = 0,
    EDITOR_UI_DESK = 1,
    EDITOR_UI_FULL = 2,
    EDITOR_UI_HIDDEN = 3
};

enum VRUiLanguage : int {
    VR_LANG_AUTO = 0,
    VR_LANG_EN = 1,
    VR_LANG_RU = 2
};

enum VRDriveSteerMode : int {
    VR_STEER_THUMBSTICK = 0,
    VR_STEER_AIR_WHEEL = 1
};

enum VRComfortVignette : int {
    VR_VIGNETTE_OFF = 0,
    VR_VIGNETTE_LOW = 1,
    VR_VIGNETTE_MED = 2,
    VR_VIGNETTE_HIGH = 3
};

enum VRMenuCtrlCombo : int {
    VR_MENU_CTRL_OFF = 0,
    VR_MENU_CTRL_BOTH_TRIGS = 1,
    VR_MENU_CTRL_Y_PLUS_B = 2,
    VR_MENU_CTRL_X_PLUS_A = 3,
    VR_MENU_CTRL_MENU_HOLD = 4,
    VR_MENU_CTRL_BOTH_GRIPS = 5,
    VR_MENU_CTRL_BTN_A = 6,
    VR_MENU_CTRL_HOLD_A = 7,
    VR_MENU_CTRL_COUNT = 8
};

enum RaceHudPanelId : int {
    HUD_PANEL_SPEED = 0,
    HUD_PANEL_TIMER = 1,
    HUD_PANEL_CHECKPOINTS = 2,
    HUD_PANEL_RANK = 3,
    HUD_PANEL_WHEELS = 4,
    HUD_PANEL_COMPASS = 5,
    HUD_PANEL_SPLIT_BAR = 6,
    HUD_PANEL_COUNT = 7
};

constexpr int REPOS_MODE_WHEEL = HUD_PANEL_COUNT + 1;

enum VRDesktopMirrorMode : int {
    VR_MIRROR_RAW = 0,
    VR_MIRROR_STABILIZED = 1,
    VR_MIRROR_SINGLE_EYE = 2,
    VR_MIRROR_OFF = 3,
    VR_MIRROR_COUNT = 4
};

enum VRControllerProfile : int {
    VR_CTRL_PROF_AUTO = 0,
    VR_CTRL_PROF_OCULUS_TOUCH = 1,
    VR_CTRL_PROF_PICO = 2,
    VR_CTRL_PROF_VALVE_INDEX = 3,
    VR_CTRL_PROF_HTC_VIVE = 4,
    VR_CTRL_PROF_WMR_REVERB = 5,
    VR_CTRL_PROF_COUNT = 6
};

struct HudPanelPose {
    float offX = 0.0f;
    float offY = -0.18f;
    float offZ = -0.78f;
    float pitchDeg = -14.0f;
    float yawDeg = 0.0f;
    float width = 0.34f;
};

inline HudPanelPose GetDefaultHudPanelPose(int idx) {
    switch (idx) {
        case HUD_PANEL_SPEED:
            return { 0.00f, -0.18f, -0.78f, -14.0f, 0.0f, 0.34f };
        case HUD_PANEL_TIMER:
            return { 0.00f,  0.20f, -0.82f,  10.0f, 0.0f, 0.30f };
        case HUD_PANEL_CHECKPOINTS:
            return { 0.34f,  0.12f, -0.82f,   4.0f, -18.0f, 0.28f };
        case HUD_PANEL_RANK:
            return { -0.34f, 0.12f, -0.82f,   4.0f,  18.0f, 0.28f };
        case HUD_PANEL_WHEELS:
            return {  0.34f, -0.14f, -0.80f, -10.0f, -18.0f, 0.24f };
        case HUD_PANEL_COMPASS:
            return { -0.34f, -0.14f, -0.80f, -10.0f,  18.0f, 0.24f };
        case HUD_PANEL_SPLIT_BAR:
            return {  0.00f,  0.26f, -0.85f,  14.0f,   0.0f, 0.42f };
        default:
            return { 0.00f, -0.18f, -0.78f, -14.0f, 0.0f, 0.34f };
    }
}

enum VRCtrlButton : int {
    VR_CTRL_BTN_OFF = 0,
    VR_CTRL_BTN_L3 = 1,
    VR_CTRL_BTN_R3 = 2,
    VR_CTRL_BTN_Y = 3,
    VR_CTRL_BTN_X = 4,
    VR_CTRL_BTN_A = 5,
    VR_CTRL_BTN_B = 6,
    VR_CTRL_BTN_LGRIP = 7,
    VR_CTRL_BTN_RGRIP = 8,
    VR_CTRL_BTN_COUNT = 9
};

enum KeyModFlags : uint8_t {
    KEYMOD_NONE = 0,
    KEYMOD_CTRL = 1,
    KEYMOD_ALT = 2,
    KEYMOD_SHIFT = 4
};

struct KeyBind {
    int vk = 0;
    uint8_t mods = 0;
    bool operator==(const KeyBind& o) const { return vk == o.vk && mods == o.mods; }
};

enum VRHotkeyAction : int {
    HK_TOGGLE_MENU = 0,
    HK_CYCLE_RES,
    HK_TOGGLE_HANDEDNESS,
    HK_RECENTER,
    HK_TOGGLE_QUAD,
    HK_CYCLE_PRESET,
    HK_CYCLE_HORIZON,
    HK_TOGGLE_HUD_LOCK,
    HK_SEAT_LEFT,
    HK_SEAT_RIGHT,
    HK_SEAT_UP,
    HK_SEAT_DOWN,
    HK_SEAT_FWD,
    HK_SEAT_BACK,
    HK_SEAT_RESET,
    HK_COUNT
};

inline bool IsCockpitCameraPreset(int presetIndex) {
    return (presetIndex >= 0 && presetIndex <= 2); // 0=LHD, 1=RHD, 2=Center
}

inline bool IsRussianUiEffective(int uiLanguage) {
    if (uiLanguage == VR_LANG_RU) return true;
    if (uiLanguage == VR_LANG_EN) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN;
}

inline void InitDefaultKeybinds(KeyBind out[HK_COUNT]) {
    if (!out) return;
    out[HK_TOGGLE_MENU]       = { VK_F5,       KEYMOD_NONE };
    out[HK_CYCLE_RES]         = { VK_F6,       KEYMOD_NONE };
    out[HK_TOGGLE_HANDEDNESS] = { VK_F7,       KEYMOD_NONE };
    out[HK_RECENTER]          = { VK_F8,       KEYMOD_NONE };
    out[HK_TOGGLE_QUAD]       = { VK_F9,       KEYMOD_NONE };
    out[HK_CYCLE_PRESET]      = { VK_F10,      KEYMOD_NONE };
    out[HK_CYCLE_HORIZON]     = { VK_F11,      KEYMOD_NONE };
    out[HK_TOGGLE_HUD_LOCK]   = { VK_F12,      KEYMOD_NONE };
    out[HK_SEAT_LEFT]         = { VK_NUMPAD4,  KEYMOD_NONE };
    out[HK_SEAT_RIGHT]        = { VK_NUMPAD6,  KEYMOD_NONE };
    out[HK_SEAT_UP]           = { VK_NUMPAD8,  KEYMOD_NONE };
    out[HK_SEAT_DOWN]         = { VK_NUMPAD2,  KEYMOD_NONE };
    out[HK_SEAT_FWD]          = { VK_ADD,      KEYMOD_NONE };
    out[HK_SEAT_BACK]         = { VK_SUBTRACT, KEYMOD_NONE };
    out[HK_SEAT_RESET]        = { VK_NUMPAD5,  KEYMOD_NONE };
}

inline void ApplyCompactKeybinds(KeyBind out[HK_COUNT]) {
    if (!out) return;
    out[HK_SEAT_LEFT]  = { VK_LEFT,  KEYMOD_ALT };
    out[HK_SEAT_RIGHT] = { VK_RIGHT, KEYMOD_ALT };
    out[HK_SEAT_UP]    = { VK_UP,    KEYMOD_ALT };
    out[HK_SEAT_DOWN]  = { VK_DOWN,  KEYMOD_ALT };
    out[HK_SEAT_FWD]   = { 'W',      KEYMOD_ALT };
    out[HK_SEAT_BACK]  = { 'S',      KEYMOD_ALT };
    out[HK_SEAT_RESET] = { 'R',      KEYMOD_ALT };
}

inline const char* GetHotkeyIniName(int action) {
    switch (action) {
        case HK_TOGGLE_MENU:       return "toggleMenu";
        case HK_CYCLE_RES:         return "cycleRes";
        case HK_TOGGLE_HANDEDNESS: return "toggleHandedness";
        case HK_RECENTER:          return "recenter";
        case HK_TOGGLE_QUAD:       return "toggleQuad";
        case HK_CYCLE_PRESET:      return "cyclePreset";
        case HK_CYCLE_HORIZON:     return "cycleHorizon";
        case HK_TOGGLE_HUD_LOCK:   return "toggleHudLock";
        case HK_SEAT_LEFT:         return "seatLeft";
        case HK_SEAT_RIGHT:        return "seatRight";
        case HK_SEAT_UP:           return "seatUp";
        case HK_SEAT_DOWN:         return "seatDown";
        case HK_SEAT_FWD:          return "seatFwd";
        case HK_SEAT_BACK:         return "seatBack";
        case HK_SEAT_RESET:        return "seatReset";
        default:                   return "unknown";
    }
}

inline void FormatKeyBindW(const KeyBind& kb, wchar_t* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    if (kb.vk <= 0) {
        swprintf_s(out, cap, L"---");
        return;
    }

    wchar_t buf[64] = {};
    if (kb.mods & KEYMOD_CTRL)  wcscat_s(buf, L"Ctrl+");
    if (kb.mods & KEYMOD_ALT)   wcscat_s(buf, L"Alt+");
    if (kb.mods & KEYMOD_SHIFT) wcscat_s(buf, L"Shift+");

    wchar_t kname[32] = {};
    const int vk = kb.vk;
    if (vk >= VK_F1 && vk <= VK_F24) {
        swprintf_s(kname, L"F%d", (vk - VK_F1) + 1);
    } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        swprintf_s(kname, L"Num %d", vk - VK_NUMPAD0);
    } else if (vk >= 'A' && vk <= 'Z') {
        swprintf_s(kname, L"%c", static_cast<wchar_t>(vk));
    } else if (vk >= '0' && vk <= '9') {
        swprintf_s(kname, L"%c", static_cast<wchar_t>(vk));
    } else {
        switch (vk) {
            case VK_ADD:        wcscpy_s(kname, L"Num +"); break;
            case VK_SUBTRACT:   wcscpy_s(kname, L"Num -"); break;
            case VK_MULTIPLY:   wcscpy_s(kname, L"Num *"); break;
            case VK_DIVIDE:     wcscpy_s(kname, L"Num /"); break;
            case VK_DECIMAL:    wcscpy_s(kname, L"Num ."); break;
            case VK_LEFT:       wcscpy_s(kname, L"Left"); break;
            case VK_RIGHT:      wcscpy_s(kname, L"Right"); break;
            case VK_UP:         wcscpy_s(kname, L"Up"); break;
            case VK_DOWN:       wcscpy_s(kname, L"Down"); break;
            case VK_INSERT:     wcscpy_s(kname, L"Ins"); break;
            case VK_DELETE:     wcscpy_s(kname, L"Del"); break;
            case VK_HOME:       wcscpy_s(kname, L"Home"); break;
            case VK_END:        wcscpy_s(kname, L"End"); break;
            case VK_PRIOR:      wcscpy_s(kname, L"PgUp"); break;
            case VK_NEXT:       wcscpy_s(kname, L"PgDn"); break;
            case VK_SPACE:      wcscpy_s(kname, L"Space"); break;
            case VK_TAB:        wcscpy_s(kname, L"Tab"); break;
            case VK_RETURN:     wcscpy_s(kname, L"Enter"); break;
            case VK_BACK:       wcscpy_s(kname, L"Bksp"); break;
            case VK_PAUSE:      wcscpy_s(kname, L"Pause"); break;
            case VK_OEM_PLUS:   wcscpy_s(kname, L"+"); break;
            case VK_OEM_MINUS:  wcscpy_s(kname, L"-"); break;
            case VK_OEM_COMMA:  wcscpy_s(kname, L","); break;
            case VK_OEM_PERIOD: wcscpy_s(kname, L"."); break;
            case VK_OEM_1:      wcscpy_s(kname, L";"); break;
            case VK_OEM_2:      wcscpy_s(kname, L"/"); break;
            case VK_OEM_3:      wcscpy_s(kname, L"~"); break;
            case VK_OEM_4:      wcscpy_s(kname, L"["); break;
            case VK_OEM_5:      wcscpy_s(kname, L"\\"); break;
            case VK_OEM_6:      wcscpy_s(kname, L"]"); break;
            case VK_OEM_7:      wcscpy_s(kname, L"'"); break;
            default: {
                UINT sc = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
                if (sc != 0) {
                    LPARAM lp = static_cast<LPARAM>(sc) << 16;
                    if (vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_PRIOR || vk == VK_NEXT ||
                        vk == VK_END || vk == VK_HOME || vk == VK_LEFT || vk == VK_UP ||
                        vk == VK_RIGHT || vk == VK_DOWN || vk == VK_INSERT || vk == VK_DELETE ||
                        vk == VK_DIVIDE) {
                        lp |= (1LL << 24);
                    }
                    if (GetKeyNameTextW(static_cast<LONG>(lp), kname, static_cast<int>(sizeof(kname) / sizeof(kname[0]))) <= 0) {
                        swprintf_s(kname, L"VK%d", vk);
                    }
                } else {
                    swprintf_s(kname, L"VK%d", vk);
                }
                break;
            }
        }
    }

    wcscat_s(buf, kname);
    wcsncpy_s(out, cap, buf, _TRUNCATE);
}

struct ModeCameraProfile {
    int presetIndex = 0; // 0=Cockpit LHD, 1=Cockpit RHD, 2=Cockpit Center, 3=Hood, 4=Game Cam Default
    float horizonLock = 0.00f;
    float offsetX[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float offsetY[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float offsetZ[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };

    // Per-car Modular Race HUD panel poses
    HudPanelPose hudPanels[HUD_PANEL_COUNT];

    // Per-car Air Steering Wheel pose (local to recentered head frame)
    float wheelOffX = 0.00f;
    float wheelOffY = -0.26f;
    float wheelOffZ = -0.42f;
    float wheelPitchDeg = 22.0f;
    float wheelRadius = 0.165f;

    ModeCameraProfile() {
        for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
            hudPanels[i] = GetDefaultHudPanelPose(i);
        }
    }
};

struct VRConfig {
    int configVersion = 4;
    int forceMode = VR_FORCE_AUTO;
    int presetIndex = 0; // 0=Cockpit LHD, 1=Cockpit RHD, 2=Cockpit Center, 3=Hood, 4=Game Cam Default
    float cockpitLateral = 0.34f;
    float cockpitHeight = 1.02f;
    float cockpitForward = -0.18f;
    float hoodHeight = 1.18f;
    float hoodForward = 0.55f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float offsetZ = 0.0f;
    float worldScale = 1.0f;
    float ipdScale = 1.0f;
    float horizonLock = 0.00f;
    float nearZ = 0.03f;
    float quadDistance = 2.2f;
    float quadWidth = 2.6f;
    float quadHeightOffset = 0.0f;
    float hudDistance = 1.85f;
    float hudWidth = 1.85f;
    float hudHeightOffset = -0.04f;
    bool hudHeadLocked = false;
    bool showCursor = true;
    bool disableVsync = true;
    bool nativeVrResolution = true;
    float vrResolutionScale = 1.00f;
    int desktopMirrorMode = VR_MIRROR_STABILIZED;
    float desktopMirrorZoom = 1.15f;
    float casSharpening = 0.0f; // [EXP] AMD CAS Sharpening [0..1]
    bool enableControllers = true;
    int controllerProfile = VR_CTRL_PROF_AUTO;
    float stickDeadzone = 0.06f;
    bool disableCarGlassReflections = true;
    bool showControllersInMenu = true;
    bool enableEditorVR = true;
    int editorUiMode = EDITOR_UI_WRIST;
    int painterUiMode = EDITOR_UI_WRIST;
    int meshUiMode = EDITOR_UI_FULL;
    float editorUiDistance = 1.70f;
    float editorUiWidth = 2.20f;
    float editorMapWorldScale = 1.0f;

    // Air Steering Wheel, Modular Race HUD Panels, Smart Haptics, Comfort & Hints
    int driveSteerMode = VR_STEER_THUMBSTICK;
    float airWheelRangeDeg = 180.0f;
    float airWheelLinearity = 1.15f;
    bool airWheelFfb = true;
    bool airWheelStickyGrip = false;
    bool airWheelLedStrip = true;
    float wheelOffX = 0.00f;
    float wheelOffY = -0.26f;
    float wheelOffZ = -0.42f;
    float wheelPitchDeg = 22.0f;
    float wheelRadius = 0.165f;

    bool hideStandardRaceHud = false;
    bool cockpitOnlyWheelAndHud = false;
    bool autoRestoreHudOutsideCockpit = true;
    bool hudPanelEnabled[HUD_PANEL_COUNT] = { true, false, false, false, false, false, false };
    float hudPanelOpacity = 0.90f;
    bool hudMinimalStyle = false;
    bool showPerfStats = false;
    HudPanelPose hudPanels[HUD_PANEL_COUNT];

    bool enableDrivingHaptics = true;
    float drivingHapticsStrength = 0.75f;
    int comfortVignette = VR_VIGNETTE_OFF;
    float gForceHeadStrength = 0.0f;   // [EXP]
    float lookToApexStrength = 0.0f;   // [EXP]
    bool enableHapticRaceCues = false; // [EXP]
    bool showEditorHints = true;

    int uiLanguage = VR_LANG_AUTO;
    int menuCtrlCombo = VR_MENU_CTRL_BTN_A;
    int ctrlBindRecenter = VR_CTRL_BTN_L3;
    int ctrlBindPreset = VR_CTRL_BTN_R3;
    int ctrlBindHandedness = VR_CTRL_BTN_Y;
    KeyBind keybinds[HK_COUNT];

    std::string activeProfileKey = "Default";
    std::map<std::string, ModeCameraProfile> modeProfiles;
    bool hadSavedProfilesOnLoad = false;

    VRConfig() {
        InitDefaultKeybinds(keybinds);
        for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
            hudPanels[i] = GetDefaultHudPanelPose(i);
        }
    }
};

inline std::atomic<bool>& GetDisableCarGlassReflectionsAtomic() {
    static std::atomic<bool> val{ true };
    return val;
}

inline std::atomic<int>& GetActivePresetAtomic() {
    static std::atomic<int> val{ 0 };
    return val;
}

inline std::mutex& GetVRConfigMutex() {
    static std::mutex mtx;
    return mtx;
}

inline VRConfig& GetVRConfig() {
    static VRConfig cfg;
    return cfg;
}

inline const char* GetVRConfigPath() {
    static char s_path[MAX_PATH] = {};
    static bool s_init = false;
    if (!s_init) {
        char userProfile[MAX_PATH] = {};
        DWORD len = GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
        if (len > 0 && len < MAX_PATH - 40) {
            snprintf(s_path, sizeof(s_path), "%s\\Documents\\Maniaplanet\\tm2_vr.ini", userProfile);
        } else {
            snprintf(s_path, sizeof(s_path), "tm2_vr.ini");
        }
        s_init = true;
    }
    return s_path;
}

inline std::string SanitizeProfileKey(const char* raw) {
    if (!raw) return {};
    std::string res;
    res.reserve(64);
    bool prevUnderscore = true;
    for (const char* p = raw; *p != '\0' && res.size() < 64; ++p) {
        unsigned char uc = static_cast<unsigned char>(*p);
        bool allowed = (std::isalnum(uc) != 0) || uc == '.' || uc == '_' || uc == '@' || uc == '-';
        if (allowed) {
            if (uc == '_') {
                if (!prevUnderscore) {
                    res.push_back('_');
                    prevUnderscore = true;
                }
            } else {
                res.push_back(static_cast<char>(uc));
                prevUnderscore = false;
            }
        } else if (!prevUnderscore) {
            res.push_back('_');
            prevUnderscore = true;
        }
    }
    while (!res.empty() && res.back() == '_') {
        res.pop_back();
    }
    return res;
}

inline const char* GetPresetDisplayName(int idx) {
    switch (((idx % 5) + 5) % 5) {
        case 0:  return "Cockpit LHD (Left-Hand Drive)";
        case 1:  return "Cockpit RHD (Right-Hand Drive)";
        case 2:  return "Cockpit Center (Formula)";
        case 3:  return "Hood / Bonnet";
        default: return "Game Cam Default";
    }
}

inline HudPanelPose ClampHudPanelPose(const HudPanelPose& src) {
    HudPanelPose dst = src;
    dst.offX     = std::clamp(dst.offX, -1.5f, 1.5f);
    dst.offY     = std::clamp(dst.offY, -1.2f, 1.2f);
    dst.offZ     = std::clamp(dst.offZ, -2.5f, -0.25f);
    dst.pitchDeg = std::clamp(dst.pitchDeg, -75.0f, 75.0f);
    dst.yawDeg   = std::clamp(dst.yawDeg, -75.0f, 75.0f);
    dst.width    = std::clamp(dst.width, 0.16f, 1.00f);
    return dst;
}

inline void ResetHudPanelPlacementUnlocked(VRConfig& cfg, int panelIdx) {
    if (panelIdx < 0 || panelIdx >= HUD_PANEL_COUNT) return;
    cfg.hudPanels[panelIdx] = GetDefaultHudPanelPose(panelIdx);
}

inline void ResetAllHudPanelsPlacementUnlocked(VRConfig& cfg) {
    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
        cfg.hudPanels[i] = GetDefaultHudPanelPose(i);
    }
}

inline void ResetTelemetryPlacementUnlocked(VRConfig& cfg) {
    ResetHudPanelPlacementUnlocked(cfg, HUD_PANEL_SPEED);
}

inline void ResetWheelPlacementUnlocked(VRConfig& cfg) {
    cfg.wheelOffX = 0.00f;
    cfg.wheelOffY = -0.26f;
    cfg.wheelOffZ = -0.42f;
    cfg.wheelPitchDeg = 22.0f;
    cfg.wheelRadius = 0.165f;
}

inline void ApplyProfileToConfigUnlocked(VRConfig& cfg, const ModeCameraProfile& prof) {
    int p = std::clamp(prof.presetIndex, 0, 4);
    cfg.presetIndex = p;
    cfg.horizonLock = std::clamp(prof.horizonLock, 0.0f, 1.0f);
    cfg.offsetX = prof.offsetX[p];
    cfg.offsetY = prof.offsetY[p];
    cfg.offsetZ = prof.offsetZ[p];

    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
        cfg.hudPanels[i] = ClampHudPanelPose(prof.hudPanels[i]);
    }

    cfg.wheelOffX = std::clamp(prof.wheelOffX, -0.8f, 0.8f);
    cfg.wheelOffY = std::clamp(prof.wheelOffY, -0.8f, 0.4f);
    cfg.wheelOffZ = std::clamp(prof.wheelOffZ, -0.95f, -0.18f);
    cfg.wheelPitchDeg = std::clamp(prof.wheelPitchDeg, -20.0f, 70.0f);
    cfg.wheelRadius = std::clamp(prof.wheelRadius, 0.10f, 0.28f);
}

inline void SyncActiveProfileFromConfigUnlocked(VRConfig& cfg) {
    if (cfg.activeProfileKey.empty()) {
        cfg.activeProfileKey = "Default";
    }
    int p = std::clamp(cfg.presetIndex, 0, 4);
    cfg.presetIndex = p;
    ModeCameraProfile& prof = cfg.modeProfiles[cfg.activeProfileKey];
    prof.presetIndex = p;
    prof.horizonLock = std::clamp(cfg.horizonLock, 0.0f, 1.0f);
    prof.offsetX[p] = cfg.offsetX;
    prof.offsetY[p] = cfg.offsetY;
    prof.offsetZ[p] = cfg.offsetZ;

    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
        prof.hudPanels[i] = ClampHudPanelPose(cfg.hudPanels[i]);
    }

    prof.wheelOffX = std::clamp(cfg.wheelOffX, -0.8f, 0.8f);
    prof.wheelOffY = std::clamp(cfg.wheelOffY, -0.8f, 0.4f);
    prof.wheelOffZ = std::clamp(cfg.wheelOffZ, -0.95f, -0.18f);
    prof.wheelPitchDeg = std::clamp(cfg.wheelPitchDeg, -20.0f, 70.0f);
    prof.wheelRadius = std::clamp(cfg.wheelRadius, 0.10f, 0.28f);
}

inline void WriteHudPanelIni(FILE* f, int idx, const HudPanelPose& p) {
    if (idx == HUD_PANEL_SPEED) {
        fprintf(f, "telemetryOffX=%.3f\n", p.offX);
        fprintf(f, "telemetryOffY=%.3f\n", p.offY);
        fprintf(f, "telemetryOffZ=%.3f\n", p.offZ);
        fprintf(f, "telemetryPitchDeg=%.2f\n", p.pitchDeg);
        fprintf(f, "telemetryYawDeg=%.2f\n", p.yawDeg);
        fprintf(f, "telemetryWidth=%.3f\n", p.width);
    } else {
        fprintf(f, "hudPanel%d_offX=%.3f\n", idx, p.offX);
        fprintf(f, "hudPanel%d_offY=%.3f\n", idx, p.offY);
        fprintf(f, "hudPanel%d_offZ=%.3f\n", idx, p.offZ);
        fprintf(f, "hudPanel%d_pitch=%.2f\n", idx, p.pitchDeg);
        fprintf(f, "hudPanel%d_yaw=%.2f\n", idx, p.yawDeg);
        fprintf(f, "hudPanel%d_width=%.3f\n", idx, p.width);
    }
}

inline float ReadIniFloat(const char* section, const char* key, float defVal, const char* path) {
    char defStr[32] = {};
    char outStr[64] = {};
    snprintf(defStr, sizeof(defStr), "%.6f", defVal);
    GetPrivateProfileStringA(section, key, defStr, outStr, sizeof(outStr), path);
    char* endPtr = nullptr;
    float v = strtof(outStr, &endPtr);
    if (endPtr == outStr) return defVal;
    return v;
}

inline HudPanelPose ReadHudPanelIni(const char* section, int idx, const HudPanelPose& defVal, const char* path) {
    HudPanelPose out = defVal;
    if (idx == HUD_PANEL_SPEED) {
        out.offX     = ReadIniFloat(section, "telemetryOffX", defVal.offX, path);
        out.offY     = ReadIniFloat(section, "telemetryOffY", defVal.offY, path);
        out.offZ     = ReadIniFloat(section, "telemetryOffZ", defVal.offZ, path);
        out.pitchDeg = ReadIniFloat(section, "telemetryPitchDeg", defVal.pitchDeg, path);
        out.yawDeg   = ReadIniFloat(section, "telemetryYawDeg", defVal.yawDeg, path);
        out.width    = ReadIniFloat(section, "telemetryWidth", defVal.width, path);
    } else {
        char kX[32], kY[32], kZ[32], kP[32], kYaw[32], kW[32];
        snprintf(kX, sizeof(kX), "hudPanel%d_offX", idx);
        snprintf(kY, sizeof(kY), "hudPanel%d_offY", idx);
        snprintf(kZ, sizeof(kZ), "hudPanel%d_offZ", idx);
        snprintf(kP, sizeof(kP), "hudPanel%d_pitch", idx);
        snprintf(kYaw, sizeof(kYaw), "hudPanel%d_yaw", idx);
        snprintf(kW, sizeof(kW), "hudPanel%d_width", idx);
        out.offX     = ReadIniFloat(section, kX, defVal.offX, path);
        out.offY     = ReadIniFloat(section, kY, defVal.offY, path);
        out.offZ     = ReadIniFloat(section, kZ, defVal.offZ, path);
        out.pitchDeg = ReadIniFloat(section, kP, defVal.pitchDeg, path);
        out.yawDeg   = ReadIniFloat(section, kYaw, defVal.yawDeg, path);
        out.width    = ReadIniFloat(section, kW, defVal.width, path);
    }
    return ClampHudPanelPose(out);
}

inline void SaveVRConfigUnlocked(const VRConfig& cfg) {
    const char* path = GetVRConfigPath();
    FILE* f = nullptr;
    if (fopen_s(&f, path, "w") != 0 || !f) {
        LOG("WARNING: Could not write config file %s", path);
        return;
    }
    fprintf(f, "[VR]\n");
    fprintf(f, "configVersion=%d\n", cfg.configVersion);
    fprintf(f, "forceMode=%d\n", cfg.forceMode);
    fprintf(f, "presetIndex=%d\n", cfg.presetIndex);
    fprintf(f, "cockpitLateral=%.3f\n", cfg.cockpitLateral);
    fprintf(f, "cockpitHeight=%.3f\n", cfg.cockpitHeight);
    fprintf(f, "cockpitForward=%.3f\n", cfg.cockpitForward);
    fprintf(f, "hoodHeight=%.3f\n", cfg.hoodHeight);
    fprintf(f, "hoodForward=%.3f\n", cfg.hoodForward);
    fprintf(f, "offsetX=%.3f\n", cfg.offsetX);
    fprintf(f, "offsetY=%.3f\n", cfg.offsetY);
    fprintf(f, "offsetZ=%.3f\n", cfg.offsetZ);
    fprintf(f, "worldScale=%.3f\n", cfg.worldScale);
    fprintf(f, "ipdScale=%.3f\n", cfg.ipdScale);
    fprintf(f, "horizonLock=%.3f\n", cfg.horizonLock);
    fprintf(f, "nearZ=%.3f\n", cfg.nearZ);
    fprintf(f, "quadDistance=%.3f\n", cfg.quadDistance);
    fprintf(f, "quadWidth=%.3f\n", cfg.quadWidth);
    fprintf(f, "quadHeightOffset=%.3f\n", cfg.quadHeightOffset);
    fprintf(f, "hudDistance=%.3f\n", cfg.hudDistance);
    fprintf(f, "hudWidth=%.3f\n", cfg.hudWidth);
    fprintf(f, "hudHeightOffset=%.3f\n", cfg.hudHeightOffset);
    fprintf(f, "hudHeadLocked=%d\n", cfg.hudHeadLocked ? 1 : 0);
    fprintf(f, "showCursor=%d\n", cfg.showCursor ? 1 : 0);
    fprintf(f, "disableVsync=%d\n", cfg.disableVsync ? 1 : 0);
    fprintf(f, "nativeVrResolution=%d\n", cfg.nativeVrResolution ? 1 : 0);
    fprintf(f, "vrResolutionScale=%.3f\n", cfg.vrResolutionScale);
    fprintf(f, "desktopMirrorMode=%d\n", std::clamp(cfg.desktopMirrorMode, 0, VR_MIRROR_COUNT - 1));
    fprintf(f, "desktopMirrorZoom=%.3f\n", std::clamp(cfg.desktopMirrorZoom, 1.00f, 1.40f));
    fprintf(f, "casSharpening=%.3f\n", std::clamp(cfg.casSharpening, 0.0f, 1.0f));
    fprintf(f, "enableControllers=%d\n", cfg.enableControllers ? 1 : 0);
    fprintf(f, "controllerProfile=%d\n", std::clamp(cfg.controllerProfile, 0, VR_CTRL_PROF_COUNT - 1));
    fprintf(f, "stickDeadzone=%.3f\n", cfg.stickDeadzone);
    fprintf(f, "disableCarGlassReflections=%d\n", cfg.disableCarGlassReflections ? 1 : 0);
    fprintf(f, "showControllersInMenu=%d\n", cfg.showControllersInMenu ? 1 : 0);
    fprintf(f, "enableEditorVR=%d\n", cfg.enableEditorVR ? 1 : 0);
    fprintf(f, "editorUiMode=%d\n", std::clamp(cfg.editorUiMode, 0, 3));
    fprintf(f, "painterUiMode=%d\n", std::clamp(cfg.painterUiMode, 0, 3));
    fprintf(f, "meshUiMode=%d\n", std::clamp(cfg.meshUiMode, 0, 3));
    fprintf(f, "editorUiDistance=%.3f\n", cfg.editorUiDistance);
    fprintf(f, "editorUiWidth=%.3f\n", cfg.editorUiWidth);
    fprintf(f, "editorMapWorldScale=%.3f\n", cfg.editorMapWorldScale);
    fprintf(f, "driveSteerMode=%d\n", std::clamp(cfg.driveSteerMode, 0, 1));
    fprintf(f, "airWheelRangeDeg=%.1f\n", cfg.airWheelRangeDeg);
    fprintf(f, "airWheelLinearity=%.3f\n", cfg.airWheelLinearity);
    fprintf(f, "airWheelFfb=%d\n", cfg.airWheelFfb ? 1 : 0);
    fprintf(f, "airWheelStickyGrip=%d\n", cfg.airWheelStickyGrip ? 1 : 0);
    fprintf(f, "airWheelLedStrip=%d\n", cfg.airWheelLedStrip ? 1 : 0);
    fprintf(f, "wheelOffX=%.3f\n", cfg.wheelOffX);
    fprintf(f, "wheelOffY=%.3f\n", cfg.wheelOffY);
    fprintf(f, "wheelOffZ=%.3f\n", cfg.wheelOffZ);
    fprintf(f, "wheelPitchDeg=%.2f\n", cfg.wheelPitchDeg);
    fprintf(f, "wheelRadius=%.3f\n", cfg.wheelRadius);
    fprintf(f, "hideStandardRaceHud=%d\n", cfg.hideStandardRaceHud ? 1 : 0);
    fprintf(f, "cockpitOnlyWheelAndHud=%d\n", cfg.cockpitOnlyWheelAndHud ? 1 : 0);
    fprintf(f, "autoRestoreHudOutsideCockpit=%d\n", cfg.autoRestoreHudOutsideCockpit ? 1 : 0);
    fprintf(f, "enableTelemetryHud=%d\n", cfg.hudPanelEnabled[HUD_PANEL_SPEED] ? 1 : 0);
    for (int i = 1; i < HUD_PANEL_COUNT; ++i) {
        fprintf(f, "hudPanel%d_enabled=%d\n", i, cfg.hudPanelEnabled[i] ? 1 : 0);
    }
    fprintf(f, "hudPanelOpacity=%.3f\n", std::clamp(cfg.hudPanelOpacity, 0.0f, 1.0f));
    fprintf(f, "hudMinimalStyle=%d\n", cfg.hudMinimalStyle ? 1 : 0);
    fprintf(f, "showPerfStats=%d\n", cfg.showPerfStats ? 1 : 0);
    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
        WriteHudPanelIni(f, i, ClampHudPanelPose(cfg.hudPanels[i]));
    }
    fprintf(f, "enableDrivingHaptics=%d\n", cfg.enableDrivingHaptics ? 1 : 0);
    fprintf(f, "drivingHapticsStrength=%.3f\n", cfg.drivingHapticsStrength);
    fprintf(f, "comfortVignette=%d\n", std::clamp(cfg.comfortVignette, 0, 3));
    fprintf(f, "gForceHeadStrength=%.3f\n", std::clamp(cfg.gForceHeadStrength, 0.0f, 1.0f));
    fprintf(f, "lookToApexStrength=%.3f\n", std::clamp(cfg.lookToApexStrength, 0.0f, 1.0f));
    fprintf(f, "enableHapticRaceCues=%d\n", cfg.enableHapticRaceCues ? 1 : 0);
    fprintf(f, "showEditorHints=%d\n", cfg.showEditorHints ? 1 : 0);
    fprintf(f, "uiLanguage=%d\n", std::clamp(cfg.uiLanguage, 0, 2));
    fprintf(f, "menuCtrlCombo=%d\n", std::clamp(cfg.menuCtrlCombo, 0, VR_MENU_CTRL_COUNT - 1));
    fprintf(f, "ctrlBindRecenter=%d\n", std::clamp(cfg.ctrlBindRecenter, 0, VR_CTRL_BTN_COUNT - 1));
    fprintf(f, "ctrlBindPreset=%d\n", std::clamp(cfg.ctrlBindPreset, 0, VR_CTRL_BTN_COUNT - 1));
    fprintf(f, "ctrlBindHandedness=%d\n", std::clamp(cfg.ctrlBindHandedness, 0, VR_CTRL_BTN_COUNT - 1));
    GetDisableCarGlassReflectionsAtomic().store(cfg.disableCarGlassReflections, std::memory_order_relaxed);
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);

    fprintf(f, "\n[Keybinds]\n");
    for (int i = 0; i < HK_COUNT; ++i) {
        fprintf(f, "%s=%d,%u\n", GetHotkeyIniName(i),
                std::clamp(cfg.keybinds[i].vk, 0, 255),
                static_cast<unsigned int>(cfg.keybinds[i].mods & 0x07u));
    }

    for (const auto& kv : cfg.modeProfiles) {
        if (kv.first.empty()) continue;
        const ModeCameraProfile& prof = kv.second;
        fprintf(f, "\n[Profile.%s]\n", kv.first.c_str());
        fprintf(f, "presetIndex=%d\n", std::clamp(prof.presetIndex, 0, 4));
        fprintf(f, "horizonLock=%.3f\n", std::clamp(prof.horizonLock, 0.0f, 1.0f));
        for (int i = 0; i < 5; ++i) {
            fprintf(f, "p%d_offsetX=%.3f\n", i, prof.offsetX[i]);
            fprintf(f, "p%d_offsetY=%.3f\n", i, prof.offsetY[i]);
            fprintf(f, "p%d_offsetZ=%.3f\n", i, prof.offsetZ[i]);
        }
        for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
            WriteHudPanelIni(f, i, ClampHudPanelPose(prof.hudPanels[i]));
        }
        fprintf(f, "wheelOffX=%.3f\n", prof.wheelOffX);
        fprintf(f, "wheelOffY=%.3f\n", prof.wheelOffY);
        fprintf(f, "wheelOffZ=%.3f\n", prof.wheelOffZ);
        fprintf(f, "wheelPitchDeg=%.2f\n", prof.wheelPitchDeg);
        fprintf(f, "wheelRadius=%.3f\n", prof.wheelRadius);
    }
    fclose(f);
}

inline void SaveVRConfig() {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    SaveVRConfigUnlocked(GetVRConfig());
}

inline void ResetActiveCarProfileUnlocked(VRConfig& cfg) {
    if (cfg.activeProfileKey.empty()) {
        cfg.activeProfileKey = "Default";
    }
    ModeCameraProfile fresh{};
    cfg.modeProfiles[cfg.activeProfileKey] = fresh;
    ApplyProfileToConfigUnlocked(cfg, fresh);
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);
    SaveVRConfigUnlocked(cfg);
    LOG("Reset car/mode profile [%s] to defaults", cfg.activeProfileKey.c_str());
}

inline void LoadVRConfig() {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    VRConfig& cfg = GetVRConfig();
    const char* path = GetVRConfigPath();

    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        cfg.activeProfileKey = "Default";
        cfg.modeProfiles.clear();
        SyncActiveProfileFromConfigUnlocked(cfg);
        SaveVRConfigUnlocked(cfg);
        LOG("Created default VR config at %s", path);
        return;
    }

    int loadedVersion = static_cast<int>(GetPrivateProfileIntA("VR", "configVersion", 1, path));
    cfg.forceMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "forceMode", cfg.forceMode, path)), 0, 2);
    cfg.presetIndex = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "presetIndex", cfg.presetIndex, path)), 0, 4);
    cfg.cockpitLateral = std::clamp(ReadIniFloat("VR", "cockpitLateral", cfg.cockpitLateral, path), 0.05f, 0.80f);
    cfg.cockpitHeight = std::clamp(ReadIniFloat("VR", "cockpitHeight", cfg.cockpitHeight, path), 0.30f, 2.20f);
    cfg.cockpitForward = std::clamp(ReadIniFloat("VR", "cockpitForward", cfg.cockpitForward, path), -1.50f, 1.50f);
    cfg.hoodHeight = std::clamp(ReadIniFloat("VR", "hoodHeight", cfg.hoodHeight, path), 0.50f, 2.50f);
    cfg.hoodForward = std::clamp(ReadIniFloat("VR", "hoodForward", cfg.hoodForward, path), -0.50f, 2.00f);
    cfg.offsetX = std::clamp(ReadIniFloat("VR", "offsetX", cfg.offsetX, path), -2.5f, 2.5f);
    cfg.offsetY = std::clamp(ReadIniFloat("VR", "offsetY", cfg.offsetY, path), -2.0f, 5.0f);
    cfg.offsetZ = std::clamp(ReadIniFloat("VR", "offsetZ", cfg.offsetZ, path), -10.0f, 5.0f);
    cfg.worldScale = std::clamp(ReadIniFloat("VR", "worldScale", cfg.worldScale, path), 0.2f, 3.0f);
    cfg.ipdScale = std::clamp(ReadIniFloat("VR", "ipdScale", cfg.ipdScale, path), 0.0f, 2.5f);
    cfg.horizonLock = std::clamp(ReadIniFloat("VR", "horizonLock", cfg.horizonLock, path), 0.0f, 1.0f);
    cfg.nearZ = std::clamp(ReadIniFloat("VR", "nearZ", cfg.nearZ, path), 0.01f, 0.5f);
    cfg.quadDistance = std::clamp(ReadIniFloat("VR", "quadDistance", cfg.quadDistance, path), 0.8f, 6.0f);
    cfg.quadWidth = std::clamp(ReadIniFloat("VR", "quadWidth", cfg.quadWidth, path), 0.6f, 8.0f);
    cfg.quadHeightOffset = std::clamp(ReadIniFloat("VR", "quadHeightOffset", cfg.quadHeightOffset, path), -1.5f, 1.5f);
    cfg.hudDistance = std::clamp(ReadIniFloat("VR", "hudDistance", cfg.hudDistance, path), 0.8f, 5.0f);
    cfg.hudWidth = std::clamp(ReadIniFloat("VR", "hudWidth", cfg.hudWidth, path), 0.6f, 5.0f);
    cfg.hudHeightOffset = std::clamp(ReadIniFloat("VR", "hudHeightOffset", cfg.hudHeightOffset, path), -1.0f, 1.0f);
    cfg.hudHeadLocked = (GetPrivateProfileIntA("VR", "hudHeadLocked", cfg.hudHeadLocked ? 1 : 0, path) != 0);
    cfg.showCursor = (GetPrivateProfileIntA("VR", "showCursor", cfg.showCursor ? 1 : 0, path) != 0);
    cfg.disableVsync = (GetPrivateProfileIntA("VR", "disableVsync", cfg.disableVsync ? 1 : 0, path) != 0);
    cfg.nativeVrResolution = (GetPrivateProfileIntA("VR", "nativeVrResolution", cfg.nativeVrResolution ? 1 : 0, path) != 0);
    cfg.vrResolutionScale = std::clamp(ReadIniFloat("VR", "vrResolutionScale", cfg.vrResolutionScale, path), 0.50f, 1.50f);
    cfg.desktopMirrorMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "desktopMirrorMode", cfg.desktopMirrorMode, path)), 0, VR_MIRROR_COUNT - 1);
    cfg.desktopMirrorZoom = std::clamp(ReadIniFloat("VR", "desktopMirrorZoom", cfg.desktopMirrorZoom, path), 1.00f, 1.40f);
    cfg.casSharpening = std::clamp(ReadIniFloat("VR", "casSharpening", cfg.casSharpening, path), 0.0f, 1.0f);
    cfg.enableControllers = (GetPrivateProfileIntA("VR", "enableControllers", cfg.enableControllers ? 1 : 0, path) != 0);
    cfg.controllerProfile = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "controllerProfile", cfg.controllerProfile, path)), 0, VR_CTRL_PROF_COUNT - 1);
    cfg.stickDeadzone = std::clamp(ReadIniFloat("VR", "stickDeadzone", cfg.stickDeadzone, path), 0.0f, 0.35f);
    cfg.disableCarGlassReflections = (GetPrivateProfileIntA("VR", "disableCarGlassReflections", cfg.disableCarGlassReflections ? 1 : 0, path) != 0);
    cfg.showControllersInMenu = (GetPrivateProfileIntA("VR", "showControllersInMenu", cfg.showControllersInMenu ? 1 : 0, path) != 0);
    cfg.enableEditorVR = (GetPrivateProfileIntA("VR", "enableEditorVR", cfg.enableEditorVR ? 1 : 0, path) != 0);
    cfg.editorUiMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "editorUiMode", cfg.editorUiMode, path)), 0, 3);
    cfg.painterUiMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "painterUiMode", cfg.painterUiMode, path)), 0, 3);
    cfg.meshUiMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "meshUiMode", cfg.meshUiMode, path)), 0, 3);
    cfg.editorUiDistance = std::clamp(ReadIniFloat("VR", "editorUiDistance", cfg.editorUiDistance, path), 0.8f, 4.0f);
    cfg.editorUiWidth = std::clamp(ReadIniFloat("VR", "editorUiWidth", cfg.editorUiWidth, path), 0.8f, 4.5f);
    cfg.editorMapWorldScale = std::clamp(ReadIniFloat("VR", "editorMapWorldScale", cfg.editorMapWorldScale, path), 0.25f, 10.0f);
    cfg.driveSteerMode = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "driveSteerMode", cfg.driveSteerMode, path)), 0, 1);
    cfg.airWheelRangeDeg = std::clamp(ReadIniFloat("VR", "airWheelRangeDeg", cfg.airWheelRangeDeg, path), 90.0f, 270.0f);
    cfg.airWheelLinearity = std::clamp(ReadIniFloat("VR", "airWheelLinearity", cfg.airWheelLinearity, path), 0.70f, 1.80f);
    cfg.airWheelFfb = (GetPrivateProfileIntA("VR", "airWheelFfb", cfg.airWheelFfb ? 1 : 0, path) != 0);
    cfg.airWheelStickyGrip = (GetPrivateProfileIntA("VR", "airWheelStickyGrip", cfg.airWheelStickyGrip ? 1 : 0, path) != 0);
    cfg.airWheelLedStrip = (GetPrivateProfileIntA("VR", "airWheelLedStrip", cfg.airWheelLedStrip ? 1 : 0, path) != 0);
    cfg.wheelOffX = std::clamp(ReadIniFloat("VR", "wheelOffX", cfg.wheelOffX, path), -0.8f, 0.8f);
    cfg.wheelOffY = std::clamp(ReadIniFloat("VR", "wheelOffY", cfg.wheelOffY, path), -0.8f, 0.4f);
    cfg.wheelOffZ = std::clamp(ReadIniFloat("VR", "wheelOffZ", cfg.wheelOffZ, path), -0.95f, -0.18f);
    cfg.wheelPitchDeg = std::clamp(ReadIniFloat("VR", "wheelPitchDeg", cfg.wheelPitchDeg, path), -20.0f, 70.0f);
    cfg.wheelRadius = std::clamp(ReadIniFloat("VR", "wheelRadius", cfg.wheelRadius, path), 0.10f, 0.28f);
    cfg.hideStandardRaceHud = (GetPrivateProfileIntA("VR", "hideStandardRaceHud", cfg.hideStandardRaceHud ? 1 : 0, path) != 0);
    cfg.cockpitOnlyWheelAndHud = (GetPrivateProfileIntA("VR", "cockpitOnlyWheelAndHud", cfg.cockpitOnlyWheelAndHud ? 1 : 0, path) != 0);
    cfg.autoRestoreHudOutsideCockpit = (GetPrivateProfileIntA("VR", "autoRestoreHudOutsideCockpit", cfg.autoRestoreHudOutsideCockpit ? 1 : 0, path) != 0);
    cfg.hudPanelEnabled[HUD_PANEL_SPEED] = (GetPrivateProfileIntA("VR", "enableTelemetryHud", cfg.hudPanelEnabled[HUD_PANEL_SPEED] ? 1 : 0, path) != 0);
    for (int i = 1; i < HUD_PANEL_COUNT; ++i) {
        char kEn[32] = {};
        snprintf(kEn, sizeof(kEn), "hudPanel%d_enabled", i);
        cfg.hudPanelEnabled[i] = (GetPrivateProfileIntA("VR", kEn, cfg.hudPanelEnabled[i] ? 1 : 0, path) != 0);
    }
    cfg.hudPanelOpacity = std::clamp(ReadIniFloat("VR", "hudPanelOpacity", cfg.hudPanelOpacity, path), 0.0f, 1.0f);
    cfg.hudMinimalStyle = (GetPrivateProfileIntA("VR", "hudMinimalStyle", cfg.hudMinimalStyle ? 1 : 0, path) != 0);
    cfg.showPerfStats = (GetPrivateProfileIntA("VR", "showPerfStats", cfg.showPerfStats ? 1 : 0, path) != 0);
    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
        cfg.hudPanels[i] = ReadHudPanelIni("VR", i, GetDefaultHudPanelPose(i), path);
    }
    cfg.enableDrivingHaptics = (GetPrivateProfileIntA("VR", "enableDrivingHaptics", cfg.enableDrivingHaptics ? 1 : 0, path) != 0);
    cfg.drivingHapticsStrength = std::clamp(ReadIniFloat("VR", "drivingHapticsStrength", cfg.drivingHapticsStrength, path), 0.0f, 1.50f);
    cfg.comfortVignette = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "comfortVignette", cfg.comfortVignette, path)), 0, 3);
    cfg.gForceHeadStrength = std::clamp(ReadIniFloat("VR", "gForceHeadStrength", cfg.gForceHeadStrength, path), 0.0f, 1.0f);
    cfg.lookToApexStrength = std::clamp(ReadIniFloat("VR", "lookToApexStrength", cfg.lookToApexStrength, path), 0.0f, 1.0f);
    cfg.enableHapticRaceCues = (GetPrivateProfileIntA("VR", "enableHapticRaceCues", cfg.enableHapticRaceCues ? 1 : 0, path) != 0);
    cfg.showEditorHints = (GetPrivateProfileIntA("VR", "showEditorHints", cfg.showEditorHints ? 1 : 0, path) != 0);
    cfg.uiLanguage = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "uiLanguage", cfg.uiLanguage, path)), 0, 2);
    cfg.menuCtrlCombo = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "menuCtrlCombo", cfg.menuCtrlCombo, path)), 0, VR_MENU_CTRL_COUNT - 1);
    cfg.ctrlBindRecenter = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "ctrlBindRecenter", cfg.ctrlBindRecenter, path)), 0, VR_CTRL_BTN_COUNT - 1);
    cfg.ctrlBindPreset = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "ctrlBindPreset", cfg.ctrlBindPreset, path)), 0, VR_CTRL_BTN_COUNT - 1);
    cfg.ctrlBindHandedness = std::clamp(static_cast<int>(GetPrivateProfileIntA("VR", "ctrlBindHandedness", cfg.ctrlBindHandedness, path)), 0, VR_CTRL_BTN_COUNT - 1);

    InitDefaultKeybinds(cfg.keybinds);
    for (int i = 0; i < HK_COUNT; ++i) {
        char defBuf[32] = {};
        char valBuf[64] = {};
        snprintf(defBuf, sizeof(defBuf), "%d,%u",
                 cfg.keybinds[i].vk, static_cast<unsigned int>(cfg.keybinds[i].mods & 0x07u));
        GetPrivateProfileStringA("Keybinds", GetHotkeyIniName(i), defBuf, valBuf, sizeof(valBuf), path);
        int vk = cfg.keybinds[i].vk;
        unsigned int mods = cfg.keybinds[i].mods;
        if (sscanf_s(valBuf, "%d,%u", &vk, &mods) >= 1) {
            cfg.keybinds[i].vk = std::clamp(vk, 0, 255);
            cfg.keybinds[i].mods = static_cast<uint8_t>(mods & 0x07u);
        }
    }

    if (loadedVersion < 2) {
        cfg.configVersion = 4;
        cfg.presetIndex = 0; // Cockpit LHD
        cfg.horizonLock = 0.00f;
        cfg.nearZ = 0.03f;
        cfg.offsetX = 0.0f;
        cfg.offsetY = 0.0f;
        cfg.offsetZ = 0.0f;
        cfg.nativeVrResolution = true;
        cfg.vrResolutionScale = 1.00f;
        cfg.enableControllers = true;
        if (cfg.menuCtrlCombo == VR_MENU_CTRL_BOTH_TRIGS) {
            cfg.menuCtrlCombo = VR_MENU_CTRL_BTN_A;
        }
    } else if (loadedVersion < 3) {
        cfg.configVersion = 4;
        if (cfg.menuCtrlCombo == VR_MENU_CTRL_BOTH_TRIGS) {
            cfg.menuCtrlCombo = VR_MENU_CTRL_BTN_A;
        }
    } else {
        cfg.configVersion = 4;
    }

    cfg.modeProfiles.clear();
    cfg.hadSavedProfilesOnLoad = false;
    std::vector<char> secBuf(65536, '\0');
    DWORD secLen = GetPrivateProfileSectionNamesA(secBuf.data(), static_cast<DWORD>(secBuf.size()), path);
    if (secLen > 0) {
        const char* cur = secBuf.data();
        while (*cur != '\0') {
            if (_strnicmp(cur, "Profile.", 8) == 0) {
                std::string key = SanitizeProfileKey(cur + 8);
                if (!key.empty()) {
                    ModeCameraProfile prof{};
                    prof.presetIndex = std::clamp(
                        static_cast<int>(GetPrivateProfileIntA(cur, "presetIndex", cfg.presetIndex, path)), 0, 4);
                    prof.horizonLock = std::clamp(ReadIniFloat(cur, "horizonLock", cfg.horizonLock, path), 0.0f, 1.0f);
                    for (int i = 0; i < 5; ++i) {
                        char kx[24], ky[24], kz[24];
                        snprintf(kx, sizeof(kx), "p%d_offsetX", i);
                        snprintf(ky, sizeof(ky), "p%d_offsetY", i);
                        snprintf(kz, sizeof(kz), "p%d_offsetZ", i);
                        prof.offsetX[i] = std::clamp(ReadIniFloat(cur, kx, 0.0f, path), -2.5f, 2.5f);
                        prof.offsetY[i] = std::clamp(ReadIniFloat(cur, ky, 0.0f, path), -2.0f, 5.0f);
                        prof.offsetZ[i] = std::clamp(ReadIniFloat(cur, kz, 0.0f, path), -10.0f, 5.0f);
                    }
                    for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
                        prof.hudPanels[i] = ReadHudPanelIni(cur, i, cfg.hudPanels[i], path);
                    }
                    prof.wheelOffX = std::clamp(ReadIniFloat(cur, "wheelOffX", cfg.wheelOffX, path), -0.8f, 0.8f);
                    prof.wheelOffY = std::clamp(ReadIniFloat(cur, "wheelOffY", cfg.wheelOffY, path), -0.8f, 0.4f);
                    prof.wheelOffZ = std::clamp(ReadIniFloat(cur, "wheelOffZ", cfg.wheelOffZ, path), -0.95f, -0.18f);
                    prof.wheelPitchDeg = std::clamp(ReadIniFloat(cur, "wheelPitchDeg", cfg.wheelPitchDeg, path), -20.0f, 70.0f);
                    prof.wheelRadius = std::clamp(ReadIniFloat(cur, "wheelRadius", cfg.wheelRadius, path), 0.10f, 0.28f);
                    cfg.modeProfiles[key] = prof;
                    if (key != "Default") {
                        cfg.hadSavedProfilesOnLoad = true;
                    }
                }
            }
            cur += strlen(cur) + 1;
        }
    }

    if (cfg.modeProfiles.find("Default") == cfg.modeProfiles.end()) {
        ModeCameraProfile defProf{};
        defProf.presetIndex = cfg.presetIndex;
        defProf.horizonLock = cfg.horizonLock;
        defProf.offsetX[cfg.presetIndex] = cfg.offsetX;
        defProf.offsetY[cfg.presetIndex] = cfg.offsetY;
        defProf.offsetZ[cfg.presetIndex] = cfg.offsetZ;
        for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
            defProf.hudPanels[i] = cfg.hudPanels[i];
        }
        defProf.wheelOffX = cfg.wheelOffX;
        defProf.wheelOffY = cfg.wheelOffY;
        defProf.wheelOffZ = cfg.wheelOffZ;
        defProf.wheelPitchDeg = cfg.wheelPitchDeg;
        defProf.wheelRadius = cfg.wheelRadius;
        cfg.modeProfiles["Default"] = defProf;
    } else {
        ApplyProfileToConfigUnlocked(cfg, cfg.modeProfiles["Default"]);
    }
    cfg.activeProfileKey = "Default";

    if (loadedVersion < 3) {
        SaveVRConfigUnlocked(cfg);
        LOG("Migrated VR config from v%d to v3 (Non-colliding A Menu Toggle + Modular Race HUD)", loadedVersion);
    }
    GetDisableCarGlassReflectionsAtomic().store(cfg.disableCarGlassReflections, std::memory_order_relaxed);
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);

    LOG("Loaded VR config from %s (mode=%d, preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f, nativeRes=%d@%.2fx, ctrl=%d, menuCombo=%d, hideRaceHud=%d, profiles=%zu)",
        path, cfg.forceMode, cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock,
        cfg.nativeVrResolution ? 1 : 0, cfg.vrResolutionScale, cfg.enableControllers ? 1 : 0,
        cfg.menuCtrlCombo, cfg.hideStandardRaceHud ? 1 : 0, cfg.modeProfiles.size());
}

inline bool SwitchActiveModeProfile(const char* rawKey, const char* legacyFallbackKey = nullptr) {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    VRConfig& cfg = GetVRConfig();
    std::string key = SanitizeProfileKey(rawKey);
    if (key.empty() || key == cfg.activeProfileKey) {
        return false;
    }

    SyncActiveProfileFromConfigUnlocked(cfg);

    auto it = cfg.modeProfiles.find(key);
    if (it != cfg.modeProfiles.end()) {
        ApplyProfileToConfigUnlocked(cfg, it->second);
        cfg.activeProfileKey = key;
        LOG("Loaded saved camera/cockpit profile [%s]: preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f",
            key.c_str(), cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock);
    } else {
        ModeCameraProfile prof{};
        bool seededFromExisting = false;
        if (legacyFallbackKey && legacyFallbackKey[0] != '\0') {
            std::string legKey = SanitizeProfileKey(legacyFallbackKey);
            auto legIt = (!legKey.empty()) ? cfg.modeProfiles.find(legKey) : cfg.modeProfiles.end();
            if (legIt != cfg.modeProfiles.end()) {
                prof = legIt->second;
                seededFromExisting = true;
            }
        }
        if (!seededFromExisting) {
            auto defIt = cfg.modeProfiles.find("Default");
            if (defIt != cfg.modeProfiles.end()) {
                prof.presetIndex = std::clamp(defIt->second.presetIndex, 0, 4);
                prof.horizonLock = std::clamp(defIt->second.horizonLock, 0.0f, 1.0f);
                for (int i = 0; i < HUD_PANEL_COUNT; ++i) {
                    prof.hudPanels[i] = defIt->second.hudPanels[i];
                }
                prof.wheelOffX = defIt->second.wheelOffX;
                prof.wheelOffY = defIt->second.wheelOffY;
                prof.wheelOffZ = defIt->second.wheelOffZ;
                prof.wheelPitchDeg = defIt->second.wheelPitchDeg;
                prof.wheelRadius = defIt->second.wheelRadius;
            } else {
                prof.presetIndex = std::clamp(cfg.presetIndex, 0, 4);
                prof.horizonLock = std::clamp(cfg.horizonLock, 0.0f, 1.0f);
            }
        }

        if (!cfg.hadSavedProfilesOnLoad &&
            (std::fabs(cfg.offsetX) > 1e-4f || std::fabs(cfg.offsetY) > 1e-4f || std::fabs(cfg.offsetZ) > 1e-4f)) {
            int pCur = std::clamp(cfg.presetIndex, 0, 4);
            prof.presetIndex = pCur;
            prof.horizonLock = std::clamp(cfg.horizonLock, 0.0f, 1.0f);
            prof.offsetX[pCur] = cfg.offsetX;
            prof.offsetY[pCur] = cfg.offsetY;
            prof.offsetZ[pCur] = cfg.offsetZ;
            cfg.hadSavedProfilesOnLoad = true;
        }

        cfg.modeProfiles[key] = prof;
        ApplyProfileToConfigUnlocked(cfg, prof);
        cfg.activeProfileKey = key;
        SaveVRConfigUnlocked(cfg);
        LOG("Created new camera/cockpit profile [%s]%s: preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f",
            key.c_str(), seededFromExisting ? " (inherited seat from mode)" : "",
            cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock);
    }
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);
    return true;
}

inline const char* SetSeatPresetUnlocked(VRConfig& cfg, int idx) {
    SyncActiveProfileFromConfigUnlocked(cfg);
    int newP = ((idx % 5) + 5) % 5;
    ModeCameraProfile& prof = cfg.modeProfiles[cfg.activeProfileKey];
    prof.presetIndex = newP;
    cfg.presetIndex = newP;
    cfg.offsetX = prof.offsetX[newP];
    cfg.offsetY = prof.offsetY[newP];
    cfg.offsetZ = prof.offsetZ[newP];
    SaveVRConfigUnlocked(cfg);
    return GetPresetDisplayName(newP);
}

inline const char* ApplySeatPreset(int idx) {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    return SetSeatPresetUnlocked(GetVRConfig(), idx);
}

inline const char* ToggleCockpitHandedness() {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    VRConfig& cfg = GetVRConfig();
    return SetSeatPresetUnlocked(cfg, (cfg.presetIndex == 0) ? 1 : 0);
}
