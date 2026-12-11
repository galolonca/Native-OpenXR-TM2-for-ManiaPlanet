#include "game_hooks.h"
#include "openxr_manager.h"
#include "vr_config.h"
#include "log.h"
#include "MinHook.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {

// Verified RVAs for ManiaPlanet.exe (2019.11.19.1850)
constexpr uintptr_t RVA_HeavyUpdate             = 0x719650;
constexpr uintptr_t RVA_BeginCamRender          = 0x5D08C0;
constexpr uintptr_t RVA_EndCamRender            = 0x5D1160;
constexpr uintptr_t RVA_RenderOverlaysInner     = 0x5BDA80;
constexpr uintptr_t RVA_CamGetLoc               = 0x1CCE00;
constexpr uintptr_t RVA_CamSetLoc               = 0x1CE350;
constexpr uintptr_t RVA_CamGetFrustum           = 0x1CEBF0;
constexpr uintptr_t RVA_CamSetFrustum           = 0x1CE030;
constexpr uintptr_t RVA_GetSwapChainTargetSize  = 0x5F5D50;
constexpr uintptr_t RVA_VehicleInternal_Update  = 0xD6EF10;
constexpr uintptr_t RVA_TrackManiaRace_Update   = 0xD725D0;
constexpr uintptr_t RVA_TrackManiaRace2_Update  = 0xD73540;
constexpr uintptr_t RVA_TrackManiaRace3_Update  = 0xD75E80;
constexpr uintptr_t RVA_SetupPickRay            = 0x5E4A70;
constexpr uintptr_t RVA_GetCameraResult         = 0x8DF040;
constexpr uintptr_t RVA_MwIdToCStr              = 0x285710;
constexpr uintptr_t RVA_CollectionIdToCStr      = 0x6B7EA0;

constexpr uint32_t INVALID_ENTITY_ID = 0x0FF00000u;

// Verified struct offsets
constexpr size_t OFF_APP_ACTIVE_MENUS_COUNT = 0x180;
constexpr size_t OFF_APP_ROOT_MAP           = 0x378;
constexpr size_t OFF_APP_CURRENT_PLAYGROUND = 0x3F8;
constexpr size_t OFF_APP_EDITOR             = 0x7C8;
constexpr size_t OFF_APP_LOADED_TITLE       = 0x8B8;
constexpr size_t OFF_TITLE_ID               = 0x18;
constexpr size_t OFF_MAP_COLLECTION_ID      = 0x54;
constexpr size_t OFF_MAP_VEHICLE_NAME       = 0x5C;
constexpr size_t OFF_MAP_TITLE_ID           = 0x74;
constexpr size_t OFF_CAM_IS_OVERLAY_3D      = 0x230;
constexpr size_t OFF_CAM_PICKER             = 0x288;
constexpr size_t OFF_CAM_FOV_RECT           = 0x2F0;
constexpr size_t OFF_CAM_FOV_RECT_ENABLE    = 0x30C;
constexpr size_t OFF_VP_PICKER              = 0x3D0;
constexpr size_t OFF_VP_RENDER_STATE        = 0x13C8;
constexpr size_t OFF_RS_PICK_NDC            = 0x6FC;
constexpr size_t OFF_RS_PICK_VALID          = 0x714;
constexpr size_t OFF_RS_PICK_ORIGIN         = 0x718;
constexpr size_t OFF_RS_PICK_DIR            = 0x724;
constexpr size_t OFF_RS_PICK_FRUSTUM        = 0x730;
constexpr size_t OFF_RS_CUBEMAP_FACE        = 0x778;
constexpr size_t OFF_PICKER_MODE            = 0x1C;
constexpr size_t OFF_PICKER_NDC             = 0x48;
constexpr size_t OFF_PICKER_DIR             = 0x50;
constexpr size_t OFF_PICKER_ORIGIN          = 0x5C;
constexpr size_t OFF_CAMCTRL_HIDE_DIST      = 0x5C;
constexpr size_t OFF_CAMCTRL_HIDE_ENT       = 0x78;
constexpr size_t OFF_CAMCTRL_TARGET_INFO    = 0xB0;
constexpr size_t OFF_TARGET_CHASSIS_LOC     = 0x30;
constexpr size_t OFF_CAMRES_HIDE_DIST       = 0x3C;
constexpr size_t OFF_CAMRES_HIDE_ENT        = 0x58;

struct GmNat2 {
    uint32_t x;
    uint32_t y;
};
static_assert(sizeof(GmNat2) == 8, "GmNat2 size mismatch");

using PFN_HeavyUpdate            = void(__fastcall*)(void* app);
using PFN_BeginCamRender         = void(__fastcall*)(void* vp, void* cam, void* backup);
using PFN_EndCamRender           = void(__fastcall*)(void* vp, void* cam, void* backup);
using PFN_RenderOverlaysInner    = void(__fastcall*)(void* vp, void* rect, uint32_t layerAfter3D, void* a4);
using PFN_CamGetLoc              = GmIso4*(__fastcall*)(void* cam);
using PFN_CamSetLoc              = void(__fastcall*)(void* cam, const GmIso4* loc, uint16_t flag);
using PFN_CamGetFrustum          = void(__fastcall*)(void* cam, GmFrustum* outFrustum);
using PFN_CamSetFrustum          = void(__fastcall*)(void* cam, const GmFrustum* frustum);
using PFN_GetSwapChainTargetSize = GmNat2*(__fastcall*)(void* vp, GmNat2* outSize);
using PFN_CamCtrlUpdate          = void(__fastcall*)(void* camCtrl, void* timeCtx);
using PFN_SetupPickRay           = void(__fastcall*)(void* vp, void* cam, void* overlay);
using PFN_GetCameraResult        = int(__fastcall*)(void* camCtrl, void* outResult);
using PFN_MwIdToCStr             = const char*(__fastcall*)(const uint32_t* pMwId);
using PFN_CollectionIdToCStr     = const char*(__fastcall*)(const uint32_t* pCollId);

PFN_HeavyUpdate            g_origHeavyUpdate            = nullptr;
PFN_BeginCamRender         g_origBeginCamRender         = nullptr;
PFN_EndCamRender           g_origEndCamRender           = nullptr;
PFN_RenderOverlaysInner    g_origRenderOverlaysInner    = nullptr;
PFN_GetSwapChainTargetSize g_origGetSwapChainTargetSize = nullptr;
PFN_CamCtrlUpdate          g_origVehicleInternalUpdate  = nullptr;
PFN_CamCtrlUpdate          g_origTrackManiaRaceUpdate   = nullptr;
PFN_CamCtrlUpdate          g_origTrackManiaRace2Update  = nullptr;
PFN_CamCtrlUpdate          g_origTrackManiaRace3Update  = nullptr;
PFN_SetupPickRay           g_origSetupPickRay           = nullptr;
PFN_GetCameraResult        g_origGetCameraResult        = nullptr;

PFN_CamGetLoc          g_fnCamGetLoc          = nullptr;
PFN_CamSetLoc          g_fnCamSetLoc          = nullptr;
PFN_CamGetFrustum      g_fnCamGetFrustum      = nullptr;
PFN_CamSetFrustum      g_fnCamSetFrustum      = nullptr;
PFN_MwIdToCStr         g_fnMwIdToCStr         = nullptr;
PFN_CollectionIdToCStr g_fnCollectionIdToCStr = nullptr;

std::atomic<bool>  g_installed{ false };
std::atomic<bool>  g_loggedFirstOverrideMenu{ false };
std::atomic<bool>  g_loggedFirstOverrideRace{ false };
std::atomic<bool>  g_loggedFirstChassis{ false };
std::atomic<bool>  g_loggedResOverride{ false };
std::atomic<bool>  g_loggedSecondaryMenuCam{ false };
std::atomic<bool>  g_loggedOverlay3dMenuCam{ false };
std::atomic<bool>  g_loggedMenuPickDecouple{ false };
std::atomic<bool>  g_loggedPreventCarHide{ false };
std::atomic<bool>  g_loggedCamPickerRestore{ false };
std::atomic<uint32_t> g_leakedStackLogCount{ 0 };
std::atomic<void*> g_app{ nullptr };

void*     g_lastMenuPickCam = nullptr;
ULONGLONG g_lastMenuPickCamMs = 0;
bool      g_hasLastMenuOrigPick = false;
float     g_lastMenuOrigPickNdcX = 0.0f;
float     g_lastMenuOrigPickNdcY = 0.0f;
float     g_lastMenuOrigPickTanX = 0.0f;
float     g_lastMenuOrigPickTanY = 0.0f;
ULONGLONG g_lastMenuOrigPickMs = 0;

std::mutex g_diagMutex;
bool       g_hasMenuDiag = false;
float      g_prevRawL = 0.0f, g_prevRawR = 0.0f, g_prevRawB = 0.0f, g_prevRawT = 0.0f;
float      g_prevEffL = 0.0f, g_prevEffR = 0.0f, g_prevEffB = 0.0f, g_prevEffT = 0.0f;
uint32_t   g_prevFovRectEn = 0;
float      g_prevMenuFarZ = 0.0f;

std::mutex g_chassisMutex;
GmIso4     g_carChassis{};
ULONGLONG  g_carChassisMs = 0;

struct ScopedIntGuard {
    int& val;
    explicit ScopedIntGuard(int& v) : val(v) { ++val; }
    ~ScopedIntGuard() { --val; }
    ScopedIntGuard(const ScopedIntGuard&) = delete;
    ScopedIntGuard& operator=(const ScopedIntGuard&) = delete;
};

// Isolated SEH memory helpers (no C++ objects on stack)
bool SafeReadPtr(const void* addr, void** outVal) {
    if (!addr || !outVal) return false;
    __try {
        *outVal = *reinterpret_cast<void* const*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadU32(const void* addr, uint32_t* outVal) {
    if (!addr || !outVal) return false;
    __try {
        *outVal = *reinterpret_cast<const uint32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteU32(void* addr, uint32_t val) {
    if (!addr) return false;
    __try {
        *reinterpret_cast<uint32_t*>(addr) = val;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadFloat4(const void* addr, float out[4]) {
    if (!addr || !out) return false;
    __try {
        const float* p = static_cast<const float*>(addr);
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadFloat2(const void* addr, float out[2]) {
    if (!addr || !out) return false;
    __try {
        const float* p = static_cast<const float*>(addr);
        out[0] = p[0];
        out[1] = p[1];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteFloat(void* addr, float val) {
    if (!addr) return false;
    __try {
        *reinterpret_cast<float*>(addr) = val;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteFloat2(void* addr, float a, float b) {
    if (!addr) return false;
    __try {
        float* p = static_cast<float*>(addr);
        p[0] = a;
        p[1] = b;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteFloat3(void* addr, float a, float b, float c) {
    if (!addr) return false;
    __try {
        float* p = static_cast<float*>(addr);
        p[0] = a;
        p[1] = b;
        p[2] = c;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadFrustum(const void* addr, GmFrustum* out) {
    if (!addr || !out) return false;
    __try {
        *out = *reinterpret_cast<const GmFrustum*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteFrustum(void* addr, const GmFrustum& f) {
    if (!addr) return false;
    __try {
        *reinterpret_cast<GmFrustum*>(addr) = f;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadCamViewportRect(const void* cam, float outRect[4]) {
    if (!cam || !outRect) return false;
    __try {
        const uintptr_t* tlsArray = reinterpret_cast<const uintptr_t*>(__readgsqword(0x58));
        if (!tlsArray) return false;
        const char* tlsBlock = reinterpret_cast<const char*>(tlsArray[0]);
        if (!tlsBlock) return false;
        const uint32_t tlsSlot = *reinterpret_cast<const uint32_t*>(tlsBlock + 0x20);
        if (tlsSlot >= 8) return false;
        const float* p = reinterpret_cast<const float*>(
            static_cast<const char*>(cam) + (static_cast<size_t>(tlsSlot) + 10u) * 40u);
        outRect[0] = p[0];
        outRect[1] = p[1];
        outRect[2] = p[2];
        outRect[3] = p[3];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCheckIsInRace(void* app) {
    if (!app) return false;
    __try {
        const char* base = static_cast<const char*>(app);
        void* playground = *reinterpret_cast<void* const*>(base + OFF_APP_CURRENT_PLAYGROUND);
        void* editor = *reinterpret_cast<void* const*>(base + OFF_APP_EDITOR);
        uint32_t activeMenus = *reinterpret_cast<const uint32_t*>(base + OFF_APP_ACTIVE_MENUS_COUNT);
        return (playground != nullptr && editor == nullptr && activeMenus == 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadTargetChassis(void* camCtrl, GmIso4* outLoc) {
    if (!camCtrl || !outLoc) return false;
    __try {
        void* targetInfo = *reinterpret_cast<void* const*>(
            static_cast<const char*>(camCtrl) + OFF_CAMCTRL_TARGET_INFO);
        if (!targetInfo) return false;
        const GmIso4* loc = reinterpret_cast<const GmIso4*>(
            static_cast<const char*>(targetInfo) + OFF_TARGET_CHASSIS_LOC);
        *outLoc = *loc;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCopyCStr(const char* src, char* dst, size_t dstCap) {
    if (!dst || dstCap == 0) return false;
    dst[0] = '\0';
    if (reinterpret_cast<uintptr_t>(src) <= 0x10000) return false;
    __try {
        size_t i = 0;
        for (; i + 1 < dstCap; ++i) {
            unsigned char ch = static_cast<unsigned char>(src[i]);
            if (ch == '\0') break;
            if (ch < 0x20 || ch > 0x7E) {
                dst[0] = '\0';
                return false;
            }
            dst[i] = static_cast<char>(ch);
        }
        dst[i] = '\0';
        return (i > 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        dst[0] = '\0';
        return false;
    }
}

bool SafeResolveMwId(uint32_t mwId, char* dst, size_t dstCap) {
    if (!dst || dstCap == 0) return false;
    dst[0] = '\0';
    if (!g_fnMwIdToCStr || (mwId & 0xC0000000u) != 0x40000000u) return false;
    const char* resolved = nullptr;
    __try {
        resolved = g_fnMwIdToCStr(&mwId);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return SafeCopyCStr(resolved, dst, dstCap);
}

bool SafeReadModeComponents(void* app,
                            char* outLoadedTitle, size_t capLT,
                            char* outMapTitle, size_t capMT,
                            char* outVehicle, size_t capV,
                            char* outColl, size_t capC,
                            bool* outHasMap) {
    if (outLoadedTitle && capLT > 0) outLoadedTitle[0] = '\0';
    if (outMapTitle && capMT > 0) outMapTitle[0] = '\0';
    if (outVehicle && capV > 0) outVehicle[0] = '\0';
    if (outColl && capC > 0) outColl[0] = '\0';
    if (outHasMap) *outHasMap = false;
    if (reinterpret_cast<uintptr_t>(app) <= 0x10000) return false;

    bool hasLoadedTitle = false;
    uint32_t loadedTitleId = 0;
    bool hasMap = false;
    uint32_t mapTitleId = 0;
    uint32_t vehMwId = 0;
    uint32_t collId = 0;

    __try {
        const char* base = static_cast<const char*>(app);
        void* loadedTitle = *reinterpret_cast<void* const*>(base + OFF_APP_LOADED_TITLE);
        if (reinterpret_cast<uintptr_t>(loadedTitle) > 0x10000) {
            loadedTitleId = *reinterpret_cast<const uint32_t*>(
                static_cast<const char*>(loadedTitle) + OFF_TITLE_ID);
            hasLoadedTitle = true;
        }
        void* rootMap = *reinterpret_cast<void* const*>(base + OFF_APP_ROOT_MAP);
        if (reinterpret_cast<uintptr_t>(rootMap) > 0x10000) {
            const char* mapBase = static_cast<const char*>(rootMap);
            hasMap = true;
            mapTitleId = *reinterpret_cast<const uint32_t*>(mapBase + OFF_MAP_TITLE_ID);
            vehMwId    = *reinterpret_cast<const uint32_t*>(mapBase + OFF_MAP_VEHICLE_NAME);
            collId     = *reinterpret_cast<const uint32_t*>(mapBase + OFF_MAP_COLLECTION_ID);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }

    if (outHasMap) *outHasMap = hasMap;
    if (hasLoadedTitle && outLoadedTitle) {
        SafeResolveMwId(loadedTitleId, outLoadedTitle, capLT);
    }
    if (hasMap) {
        if (outMapTitle) SafeResolveMwId(mapTitleId, outMapTitle, capMT);
        if (outVehicle)  SafeResolveMwId(vehMwId, outVehicle, capV);
        if (outColl && g_fnCollectionIdToCStr) {
            const char* cstr = nullptr;
            __try {
                cstr = g_fnCollectionIdToCStr(&collId);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                cstr = nullptr;
            }
            SafeCopyCStr(cstr, outColl, capC);
        }
    }
    return true;
}

bool CheckPrologue(const char* name, uintptr_t addr, const uint8_t* expected, size_t len) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi)) == 0 ||
        mbi.State != MEM_COMMIT) {
        LOG("Prologue check failed for %s: unreadable address 0x%llX", name, static_cast<unsigned long long>(addr));
        return false;
    }
    if (memcmp(reinterpret_cast<const void*>(addr), expected, len) != 0) {
        const uint8_t* actual = reinterpret_cast<const uint8_t*>(addr);
        LOG("Prologue mismatch for %s at 0x%llX: got %02X %02X %02X %02X %02X %02X %02X %02X",
            name, static_cast<unsigned long long>(addr),
            actual[0], actual[1], actual[2], actual[3], actual[4], actual[5], actual[6], actual[7]);
        return false;
    }
    return true;
}

struct Vec3 {
    float x, y, z;
    Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
};

float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

float LenSq(const Vec3& v) {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

Vec3 Normalize(const Vec3& v, const Vec3& fallback = { 0.0f, 0.0f, 1.0f }) {
    float l2 = LenSq(v);
    if (l2 < 1e-8f) return fallback;
    float inv = 1.0f / std::sqrt(l2);
    return { v.x * inv, v.y * inv, v.z * inv };
}

Vec3 LerpVec(const Vec3& a, const Vec3& b, float t) {
    return {
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t
    };
}

struct Quat {
    float x, y, z, w;
};

Quat NormalizeQuat(const Quat& q) {
    float n2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (n2 < 1e-8f) return { 0.0f, 0.0f, 0.0f, 1.0f };
    float inv = 1.0f / std::sqrt(n2);
    return { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
}

Quat MulQuat(const Quat& a, const Quat& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

Vec3 RotateVec(const Quat& q, const Vec3& v) {
    Vec3 u{ q.x, q.y, q.z };
    Vec3 t = Cross(u, v) * 2.0f;
    return v + (t * q.w) + Cross(u, t);
}

struct CamOverrideEntry {
    void* vp;
    void* cam;
    void* backup;
    GmIso4 origLoc;
    GmFrustum rawFrustum;
    uint32_t origFovRectEnable;
    GmFrustum effFrustum;
    GmFrustum vrFrustum;
    Vec3 anchorLeft;
    Vec3 anchorUp;
    Vec3 anchorDir;
    Vec3 anchorPos;
    Vec3 vrLeft;
    Vec3 vrUp;
    Vec3 vrDir;
    Vec3 vrPos;
    bool isMenuOverride;
    bool hasSavedOrigPickRay;
    float origPickNdcX;
    float origPickNdcY;
    float origPickTanX;
    float origPickTanY;
};

constexpr int kMaxOverrideDepth = 32;
thread_local CamOverrideEntry t_stack[kMaxOverrideDepth];
thread_local int t_depth = 0;
thread_local int t_overlayDepth = 0;

void RestoreCamPickerOrigRay(void* cam, float ndcX, float ndcY, float tanX, float tanY) {
    if (!cam) return;
    void* camPicker = nullptr;
    if (SafeReadPtr(static_cast<const char*>(cam) + OFF_CAM_PICKER, &camPicker) && camPicker) {
        char* camPickerBase = static_cast<char*>(camPicker);
        SafeWriteFloat2(camPickerBase + OFF_PICKER_NDC,    ndcX, ndcY);
        SafeWriteFloat3(camPickerBase + OFF_PICKER_DIR,    tanX, tanY, 1.0f);
        SafeWriteFloat3(camPickerBase + OFF_PICKER_ORIGIN, 0.0f, 0.0f, 0.0f);
    }
}

void RestoreCameraEntryState(const CamOverrideEntry& e) {
    g_fnCamSetLoc(e.cam, &e.origLoc, 0);
    g_fnCamSetFrustum(e.cam, &e.rawFrustum);
    SafeWriteU32(static_cast<char*>(e.cam) + OFF_CAM_FOV_RECT_ENABLE, e.origFovRectEnable);
    if (e.isMenuOverride && e.hasSavedOrigPickRay) {
        RestoreCamPickerOrigRay(e.cam, e.origPickNdcX, e.origPickNdcY, e.origPickTanX, e.origPickTanY);
        if (!g_loggedCamPickerRestore.exchange(true, std::memory_order_relaxed)) {
            LOG("Restoring menu camPicker to origLoc ray on EndCamRender/Overlay boundaries");
        }
    }
}

void SuppressVehicleHideInVR(void* camCtrl, void* outResult) {
    if (!OpenXRManager::Get().IsStereoOverrideActive() || !GameHooks::IsInRace()) {
        return;
    }

    if (camCtrl) {
        uint32_t hideEnt = INVALID_ENTITY_ID;
        void* pEnt = static_cast<char*>(camCtrl) + OFF_CAMCTRL_HIDE_ENT;
        if (SafeReadU32(pEnt, &hideEnt) && hideEnt != INVALID_ENTITY_ID) {
            SafeWriteU32(pEnt, INVALID_ENTITY_ID);
            SafeWriteFloat(static_cast<char*>(camCtrl) + OFF_CAMCTRL_HIDE_DIST, -1.0f);
            if (!g_loggedPreventCarHide.exchange(true, std::memory_order_relaxed)) {
                LOG("Prevented VR car hiding on stunt/internal camera (camCtrl cleared entity 0x%08X)", hideEnt);
            }
        }
    }

    if (outResult) {
        uint32_t hideEnt = INVALID_ENTITY_ID;
        void* pEnt = static_cast<char*>(outResult) + OFF_CAMRES_HIDE_ENT;
        if (SafeReadU32(pEnt, &hideEnt) && hideEnt != INVALID_ENTITY_ID) {
            SafeWriteU32(pEnt, INVALID_ENTITY_ID);
            SafeWriteFloat(static_cast<char*>(outResult) + OFF_CAMRES_HIDE_DIST, -1.0f);
            if (!g_loggedPreventCarHide.exchange(true, std::memory_order_relaxed)) {
                LOG("Prevented VR car hiding on stunt/internal camera (camResult cleared entity 0x%08X)", hideEnt);
            }
        }
    }
}

void CaptureCarChassisFromCamCtrl(void* camCtrl) {
    GmIso4 loc{};
    if (!SafeReadTargetChassis(camCtrl, &loc)) return;

    const float* f = &loc.xx;
    for (int i = 0; i < 12; ++i) {
        if (!std::isfinite(f[i])) return;
    }

    const float lenL2 = loc.xx * loc.xx + loc.yx * loc.yx + loc.zx * loc.zx;
    const float lenU2 = loc.xy * loc.xy + loc.yy * loc.yy + loc.zy * loc.zy;
    const float lenD2 = loc.xz * loc.xz + loc.yz * loc.yz + loc.zz * loc.zz;
    if (lenL2 < 0.25f || lenL2 > 4.0f ||
        lenU2 < 0.25f || lenU2 > 4.0f ||
        lenD2 < 0.25f || lenD2 > 4.0f) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_chassisMutex);
        g_carChassis = loc;
        g_carChassisMs = GetTickCount64();
    }

    if (!g_loggedFirstChassis.exchange(true, std::memory_order_relaxed)) {
        LOG("Captured car chassis transform (TargetInfo+0x30): pos=(%.2f, %.2f, %.2f)",
            loc.tx, loc.ty, loc.tz);
    }
}

void __fastcall Hooked_VehicleInternalUpdate(void* camCtrl, void* timeCtx) {
    g_origVehicleInternalUpdate(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRaceUpdate(void* camCtrl, void* timeCtx) {
    g_origTrackManiaRaceUpdate(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRace2Update(void* camCtrl, void* timeCtx) {
    g_origTrackManiaRace2Update(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRace3Update(void* camCtrl, void* timeCtx) {
    g_origTrackManiaRace3Update(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

int __fastcall Hooked_GetCameraResult(void* camCtrl, void* outResult) {
    int ret = g_origGetCameraResult(camCtrl, outResult);
    if (camCtrl && OpenXRManager::Get().IsStereoOverrideActive() && GameHooks::IsInRace()) {
        CaptureCarChassisFromCamCtrl(camCtrl);
        SuppressVehicleHideInVR(camCtrl, outResult);
    }
    return ret;
}

GmNat2* __fastcall Hooked_GetSwapChainTargetSize(void* vp, GmNat2* outSize) {
    GmNat2* ret = g_origGetSwapChainTargetSize(vp, outSize);
    uint32_t vrW = 0, vrH = 0;
    if (ret && OpenXRManager::Get().GetDesiredRenderSize(vrW, vrH)) {
        if (!g_loggedResOverride.exchange(true, std::memory_order_relaxed)) {
            LOG("Overriding ManiaPlanet SwapChainTargetSize %ux%u -> %ux%u (native VR resolution)",
                ret->x, ret->y, vrW, vrH);
        }
        ret->x = vrW;
        ret->y = vrH;
    }
    return ret;
}

void __fastcall Hooked_HeavyUpdate(void* app) {
    g_app.store(app, std::memory_order_relaxed);
    g_origHeavyUpdate(app);
}

void __fastcall Hooked_RenderOverlaysInner(void* vp, void* rect, uint32_t layerAfter3D, void* a4) {
    const int prevDepth = t_overlayDepth;
    ScopedIntGuard overlayGuard(t_overlayDepth);

    if (layerAfter3D == 1 && prevDepth == 0 && !GameHooks::IsInRace()) {
        if (g_hasLastMenuOrigPick && g_lastMenuPickCam && (GetTickCount64() - g_lastMenuOrigPickMs) < 250) {
            RestoreCamPickerOrigRay(g_lastMenuPickCam,
                                    g_lastMenuOrigPickNdcX, g_lastMenuOrigPickNdcY,
                                    g_lastMenuOrigPickTanX, g_lastMenuOrigPickTanY);
        }
    }

    if (layerAfter3D == 1 && prevDepth == 0 && OpenXRManager::Get().ShouldSeparateUI()) {
        OpenXRManager::UIOverlayCaptureState cap{};
        bool active = OpenXRManager::Get().BeginUIOverlayCapture(cap);
        g_origRenderOverlaysInner(vp, rect, layerAfter3D, a4);
        if (active) {
            OpenXRManager::Get().EndUIOverlayCapture(cap);
        }
        return;
    }
    g_origRenderOverlaysInner(vp, rect, layerAfter3D, a4);
}

void LogMenuCamIfChanged(const GmFrustum& rawF, const GmFrustum& effF,
                         uint32_t fovRectEn, const float fovRect[4], const float vpRect[4],
                         float dirY, float leftY) {
    bool shouldLog = false;
    {
        std::lock_guard<std::mutex> lock(g_diagMutex);
        if (!g_hasMenuDiag ||
            fovRectEn != g_prevFovRectEn ||
            std::fabs(effF.farZ - g_prevMenuFarZ) > 1.0f ||
            std::fabs(rawF.tanLeft   - g_prevRawL) > 0.03f ||
            std::fabs(rawF.tanRight  - g_prevRawR) > 0.03f ||
            std::fabs(rawF.tanBottom - g_prevRawB) > 0.03f ||
            std::fabs(rawF.tanTop    - g_prevRawT) > 0.03f ||
            std::fabs(effF.tanLeft   - g_prevEffL) > 0.03f ||
            std::fabs(effF.tanRight  - g_prevEffR) > 0.03f ||
            std::fabs(effF.tanBottom - g_prevEffB) > 0.03f ||
            std::fabs(effF.tanTop    - g_prevEffT) > 0.03f) {
            g_hasMenuDiag = true;
            g_prevFovRectEn = fovRectEn;
            g_prevMenuFarZ = effF.farZ;
            g_prevRawL = rawF.tanLeft;   g_prevRawR = rawF.tanRight;
            g_prevRawB = rawF.tanBottom; g_prevRawT = rawF.tanTop;
            g_prevEffL = effF.tanLeft;   g_prevEffR = effF.tanRight;
            g_prevEffB = effF.tanBottom; g_prevEffT = effF.tanTop;
            shouldLog = true;
        }
    }
    if (shouldLog) {
        LOG("MenuCam: raw=(%.3f,%.3f,%.3f,%.3f) eff=(%.3f,%.3f,%.3f,%.3f) "
            "fovRectEn=%u fovRect=(%.2f,%.2f,%.2f,%.2f) vpRect=(%.2f,%.2f,%.2f,%.2f) "
            "near=%.3f far=%.1f dirY=%.3f leftY=%.3f",
            rawF.tanLeft, rawF.tanRight, rawF.tanBottom, rawF.tanTop,
            effF.tanLeft, effF.tanRight, effF.tanBottom, effF.tanTop,
            fovRectEn,
            fovRect[0], fovRect[1], fovRect[2], fovRect[3],
            vpRect[0], vpRect[1], vpRect[2], vpRect[3],
            effF.nearZ, effF.farZ, dirY, leftY);
    }
}

void __fastcall Hooked_BeginCamRender(void* vp, void* cam, void* backup) {
    // Never override 3D Manialink / overlay cameras rendered onto the UI quad
    if (t_overlayDepth > 0 || !vp || !cam) {
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    // Skip cubemap / environment reflection passes
    void* renderState = nullptr;
    if (SafeReadPtr(static_cast<const char*>(vp) + OFF_VP_RENDER_STATE, &renderState) && renderState) {
        uint32_t face = 6;
        if (SafeReadU32(static_cast<const char*>(renderState) + OFF_RS_CUBEMAP_FACE, &face) && face < 6) {
            g_origBeginCamRender(vp, cam, backup);
            return;
        }
    }

    // Skip 3D HUD/overlay cameras
    uint32_t isOverlay3d = 0;
    if (SafeReadU32(static_cast<const char*>(cam) + OFF_CAM_IS_OVERLAY_3D, &isOverlay3d) && isOverlay3d != 0) {
        if (!GameHooks::IsInRace() && !g_loggedOverlay3dMenuCam.exchange(true, std::memory_order_relaxed)) {
            GmFrustum ovF{};
            g_fnCamGetFrustum(cam, &ovF);
            LOG("Secondary MenuCam (isOverlay3d=%u): ortho=%u near=%.3f far=%.1f eff=(%.3f,%.3f,%.3f,%.3f)",
                isOverlay3d, ovF.isOrtho, ovF.nearZ, ovF.farZ,
                ovF.tanLeft, ovF.tanRight, ovF.tanBottom, ovF.tanTop);
        }
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    // Capture original camera state BEFORE calling g_origBeginCamRender so
    // rawFrustum vs effFrustum (FovRect) and InvLoc inside renderState stay exact.
    uint32_t origFovRectEnable = 0;
    SafeReadU32(static_cast<const char*>(cam) + OFF_CAM_FOV_RECT_ENABLE, &origFovRectEnable);

    GmFrustum effFrustum{};
    g_fnCamGetFrustum(cam, &effFrustum);
    GmFrustum rawFrustum = effFrustum;
    if (origFovRectEnable != 0) {
        SafeWriteU32(static_cast<char*>(cam) + OFF_CAM_FOV_RECT_ENABLE, 0);
        g_fnCamGetFrustum(cam, &rawFrustum);
        SafeWriteU32(static_cast<char*>(cam) + OFF_CAM_FOV_RECT_ENABLE, origFovRectEnable);
    }

    if (effFrustum.isOrtho != 0 || effFrustum.farZ < 10.0f) {
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    GmIso4* pLoc = g_fnCamGetLoc(cam);
    if (!pLoc) {
        g_origBeginCamRender(vp, cam, backup);
        return;
    }
    GmIso4 origLoc = *pLoc;

    float vpRect[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
    if (!SafeReadCamViewportRect(cam, vpRect) ||
        !std::isfinite(vpRect[0]) || !std::isfinite(vpRect[1]) ||
        !std::isfinite(vpRect[2]) || !std::isfinite(vpRect[3])) {
        vpRect[0] = -1.0f; vpRect[1] = -1.0f; vpRect[2] = 1.0f; vpRect[3] = 1.0f;
    }

    float fovRect[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
    if (!SafeReadFloat4(static_cast<const char*>(cam) + OFF_CAM_FOV_RECT, fovRect) ||
        !std::isfinite(fovRect[0]) || !std::isfinite(fovRect[1]) ||
        !std::isfinite(fovRect[2]) || !std::isfinite(fovRect[3])) {
        fovRect[0] = -1.0f; fovRect[1] = -1.0f; fovRect[2] = 1.0f; fovRect[3] = 1.0f;
    }

    const bool fullScreenVp = (vpRect[2] - vpRect[0]) >= 1.8f && (vpRect[3] - vpRect[1]) >= 1.8f;
    const bool inRace = GameHooks::IsInRace();

    if (!inRace) {
        if (effFrustum.farZ >= 100.0f && fullScreenVp) {
            const float spanX = effFrustum.tanRight - effFrustum.tanLeft;
            const float spanY = effFrustum.tanTop - effFrustum.tanBottom;
            if (std::isfinite(effFrustum.tanLeft) && std::isfinite(effFrustum.tanRight) &&
                std::isfinite(effFrustum.tanBottom) && std::isfinite(effFrustum.tanTop) &&
                spanX > 0.1f && spanY > 0.1f) {
                const float aspect = spanX / spanY;
                if (aspect >= 1.2f && aspect <= 2.4f) {
                    const ULONGLONG nowMs = GetTickCount64();
                    if (g_lastMenuPickCam == nullptr || (nowMs - g_lastMenuPickCamMs) > 1000 || cam == g_lastMenuPickCam) {
                        OpenXRManager::Get().UpdateMenuCameraFrustum(
                            effFrustum.tanLeft, effFrustum.tanRight,
                            effFrustum.tanBottom, effFrustum.tanTop);
                    }
                }
            }
            const Vec3 origLeft = Normalize({ origLoc.xx, origLoc.yx, origLoc.zx }, { 1.0f, 0.0f, 0.0f });
            const Vec3 origDir  = Normalize({ origLoc.xz, origLoc.yz, origLoc.zz }, { 0.0f, 0.0f, 1.0f });
            LogMenuCamIfChanged(rawFrustum, effFrustum, origFovRectEnable, fovRect, vpRect,
                                origDir.y, origLeft.y);
        } else if (effFrustum.farZ >= 10.0f) {
            if (!g_loggedSecondaryMenuCam.exchange(true, std::memory_order_relaxed)) {
                LOG("Secondary MenuCam (fullScreen=%d, far=%.1f): vpRect=(%.2f,%.2f,%.2f,%.2f) eff=(%.3f,%.3f,%.3f,%.3f)",
                    fullScreenVp ? 1 : 0, effFrustum.farZ,
                    vpRect[0], vpRect[1], vpRect[2], vpRect[3],
                    effFrustum.tanLeft, effFrustum.tanRight, effFrustum.tanBottom, effFrustum.tanTop);
            }
            if (!fullScreenVp) {
                g_origBeginCamRender(vp, cam, backup);
                return;
            }
        }
    }

    OpenXRManager::Get().NotifyWorldRendered();

    if (!OpenXRManager::Get().IsStereoOverrideActive()) {
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    uint32_t eyeIdx = 0;
    XrPosef eyePose{};
    XrFovf eyeFov{};
    XrVector3f headPos{};
    XrVector3f recenterPos{};
    float recenterYaw = 0.0f;
    if (!OpenXRManager::Get().GetEyeRenderData(eyeIdx, eyePose, eyeFov, headPos, recenterPos, recenterYaw)) {
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    VRConfig cfg;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        cfg = GetVRConfig();
    }

    GmIso4 baseLoc = origLoc;
    float baseLat = 0.0f;
    float baseHeight = 0.0f;
    float baseFwd = 0.0f;

    if (inRace && cfg.presetIndex >= 0 && cfg.presetIndex <= 3) {
        GmIso4 chassis{};
        bool chassisFresh = false;
        {
            std::lock_guard<std::mutex> lock(g_chassisMutex);
            if (g_carChassisMs != 0 && (GetTickCount64() - g_carChassisMs) < 150) {
                chassis = g_carChassis;
                chassisFresh = true;
            }
        }
        if (chassisFresh) {
            baseLoc = chassis;
            if (cfg.presetIndex == 0) { // Cockpit LHD
                baseLat = cfg.cockpitLateral;
                baseHeight = cfg.cockpitHeight;
                baseFwd = cfg.cockpitForward;
            } else if (cfg.presetIndex == 1) { // Cockpit RHD
                baseLat = -cfg.cockpitLateral;
                baseHeight = cfg.cockpitHeight;
                baseFwd = cfg.cockpitForward;
            } else if (cfg.presetIndex == 2) { // Cockpit Center
                baseLat = 0.0f;
                baseHeight = cfg.cockpitHeight;
                baseFwd = cfg.cockpitForward;
            } else { // Hood / Bonnet
                baseLat = 0.0f;
                baseHeight = cfg.hoodHeight;
                baseFwd = cfg.hoodForward;
            }
        }
    }

    Vec3 carLeft = Normalize({ baseLoc.xx, baseLoc.yx, baseLoc.zx }, { 1.0f, 0.0f, 0.0f });
    Vec3 carUp   = Normalize({ baseLoc.xy, baseLoc.yy, baseLoc.zy }, { 0.0f, 1.0f, 0.0f });
    Vec3 carDir  = Normalize({ baseLoc.xz, baseLoc.yz, baseLoc.zz }, { 0.0f, 0.0f, 1.0f });
    Vec3 carPos  = { baseLoc.tx, baseLoc.ty, baseLoc.tz };

    Vec3 anchorLeft = carLeft;
    Vec3 anchorUp   = carUp;
    Vec3 anchorDir  = carDir;

    if (!inRace) {
        Vec3 worldUp{ 0.0f, 1.0f, 0.0f };
        Vec3 flatLeft = Cross(worldUp, carDir);
        if (LenSq(flatLeft) > 1e-4f) {
            anchorDir  = carDir;
            anchorLeft = Normalize(flatLeft, carLeft);
            anchorUp   = Normalize(Cross(anchorDir, anchorLeft), carUp);
        }
    } else if (cfg.horizonLock > 0.001f) {
        Vec3 flatDir{ carDir.x, 0.0f, carDir.z };
        float flatLen = std::sqrt(LenSq(flatDir));
        if (flatLen > 0.1f && carUp.y > 0.05f) {
            float upFactor = std::clamp((carUp.y - 0.05f) / 0.45f, 0.0f, 1.0f);
            float dirFactor = std::clamp((flatLen - 0.1f) / 0.3f, 0.0f, 1.0f);
            float effLock = cfg.horizonLock * dirFactor * upFactor;

            Vec3 horizDir{ flatDir.x / flatLen, 0.0f, flatDir.z / flatLen };
            Vec3 horizUp{ 0.0f, 1.0f, 0.0f };
            anchorDir = Normalize(LerpVec(carDir, horizDir, effLock), carDir);
            anchorUp  = Normalize(LerpVec(carUp, horizUp, effLock), carUp);
            Vec3 crossL = Cross(anchorUp, anchorDir);
            if (LenSq(crossL) > 1e-4f) {
                anchorLeft = Normalize(crossL, carLeft);
                anchorUp   = Normalize(Cross(anchorDir, anchorLeft), carUp);
            } else {
                anchorLeft = carLeft;
                anchorUp   = carUp;
                anchorDir  = carDir;
            }
        }
    }

    Vec3 seatPos = inRace
        ? (carPos + (carLeft * (baseLat - cfg.offsetX)) + (carUp * (baseHeight + cfg.offsetY)) + (carDir * (baseFwd + cfg.offsetZ)))
        : carPos;

    // Seated recenter rotation around +Y in OpenXR space
    Quat unyaw{ 0.0f, std::sin(-0.5f * recenterYaw), 0.0f, std::cos(-0.5f * recenterYaw) };
    Vec3 relPosXR{};
    if (inRace) {
        // Scale IPD around center head position in OpenXR tracking space
        Vec3 scaledEyeXR{
            headPos.x + (eyePose.position.x - headPos.x) * cfg.ipdScale,
            headPos.y + (eyePose.position.y - headPos.y) * cfg.ipdScale,
            headPos.z + (eyePose.position.z - headPos.z) * cfg.ipdScale
        };
        relPosXR = RotateVec(unyaw, {
            scaledEyeXR.x - recenterPos.x,
            scaledEyeXR.y - recenterPos.y,
            scaledEyeXR.z - recenterPos.z
        });
    } else {
        // Pin Menu head-center to origLoc.t (zero recenter translation drift against
        // near-camera 3D panels) and scale pure eye IPD to match D=3.6m UI quad stereo.
        constexpr float kMenuIpdScale = 0.15f;
        Vec3 eyeOnlyXR{
            (eyePose.position.x - headPos.x) * cfg.ipdScale * kMenuIpdScale,
            (eyePose.position.y - headPos.y) * cfg.ipdScale * kMenuIpdScale,
            (eyePose.position.z - headPos.z) * cfg.ipdScale * kMenuIpdScale
        };
        relPosXR = RotateVec(unyaw, eyeOnlyXR);
    }

    Quat eyeQ = NormalizeQuat({
        eyePose.orientation.x, eyePose.orientation.y, eyePose.orientation.z, eyePose.orientation.w
    });
    Quat relQuatXR = NormalizeQuat(MulQuat(unyaw, eyeQ));

    // Convert OpenXR (+X Right, +Y Up, -Z Fwd) -> GameBox (+X Left, +Y Up, +Z Fwd)
    Vec3 pTM = Vec3{ -relPosXR.x, relPosXR.y, -relPosXR.z } * cfg.worldScale;
    Quat qTM = NormalizeQuat({ -relQuatXR.x, relQuatXR.y, -relQuatXR.z, relQuatXR.w });

    Vec3 worldPos = seatPos + (anchorLeft * pTM.x) + (anchorUp * pTM.y) + (anchorDir * pTM.z);

    Vec3 localLeft = RotateVec(qTM, { 1.0f, 0.0f, 0.0f });
    Vec3 localUp   = RotateVec(qTM, { 0.0f, 1.0f, 0.0f });
    Vec3 localDir  = RotateVec(qTM, { 0.0f, 0.0f, 1.0f });

    Vec3 worldLeft = Normalize((anchorLeft * localLeft.x) + (anchorUp * localLeft.y) + (anchorDir * localLeft.z), anchorLeft);
    Vec3 worldUp   = Normalize((anchorLeft * localUp.x)   + (anchorUp * localUp.y)   + (anchorDir * localUp.z),   anchorUp);
    Vec3 worldDir  = Normalize((anchorLeft * localDir.x)  + (anchorUp * localDir.y)  + (anchorDir * localDir.z),  anchorDir);

    GmIso4 vrLoc{};
    vrLoc.xx = worldLeft.x; vrLoc.xy = worldUp.x; vrLoc.xz = worldDir.x;
    vrLoc.yx = worldLeft.y; vrLoc.yy = worldUp.y; vrLoc.yz = worldDir.y;
    vrLoc.zx = worldLeft.z; vrLoc.zy = worldUp.z; vrLoc.zz = worldDir.z;
    vrLoc.tx = worldPos.x;  vrLoc.ty = worldPos.y;  vrLoc.tz = worldPos.z;

    GmFrustum vrFrustum = rawFrustum;
    vrFrustum.isOrtho   = 0;
    // GameBox view space has +X = Left and ShaderProj (0x5EB080) negates X into D3D11 NDC:
    // D3D11 right edge (+1) maps to viewX/viewZ = tanLeft (-tan(angleRight)),
    // D3D11 left  edge (-1) maps to viewX/viewZ = tanRight (-tan(angleLeft)).
    vrFrustum.tanLeft   = -std::tan(eyeFov.angleRight);
    vrFrustum.tanRight  = -std::tan(eyeFov.angleLeft);
    vrFrustum.tanBottom = std::tan(eyeFov.angleDown);
    vrFrustum.tanTop    = std::tan(eyeFov.angleUp);
    vrFrustum.nearZ     = std::clamp(cfg.nearZ, 0.01f, 0.5f);

    if (t_depth >= kMaxOverrideDepth) {
        uint32_t warnIdx = g_leakedStackLogCount.fetch_add(1, std::memory_order_relaxed);
        if (warnIdx < 5 || (warnIdx % 300) == 0) {
            LOG("WARNING: CamOverride stack full (%d/%d); skipping VR override for cam=%p",
                t_depth, kMaxOverrideDepth, cam);
        }
        g_origBeginCamRender(vp, cam, backup);
        return;
    }

    t_stack[t_depth++] = {
        vp, cam, backup,
        origLoc, rawFrustum, origFovRectEnable,
        effFrustum, vrFrustum,
        anchorLeft, anchorUp, anchorDir, seatPos,
        worldLeft, worldUp, worldDir, worldPos,
        !inRace,
        false, 0.0f, 0.0f, 0.0f, 0.0f
    };

    // Apply VR pose/frustum BEFORE BeginCamRender so renderState+0x824/0x854 receive vrInvLoc
    g_fnCamSetLoc(cam, &vrLoc, 0);
    g_fnCamSetFrustum(cam, &vrFrustum);
    SafeWriteU32(static_cast<char*>(cam) + OFF_CAM_FOV_RECT_ENABLE, 0);

    g_origBeginCamRender(vp, cam, backup);

    // Re-apply frustum & FovRectEnable=0 after BeginCamRender so 0x5D1070 aspect scaling cannot distort OpenXR FOV
    g_fnCamSetFrustum(cam, &vrFrustum);
    SafeWriteU32(static_cast<char*>(cam) + OFF_CAM_FOV_RECT_ENABLE, 0);

    if (inRace) {
        if (!g_loggedFirstOverrideRace.exchange(true, std::memory_order_relaxed)) {
            LOG("First 6DoF VR stereo camera override applied (mode=Race, eye=%u, near=%.3f, far=%.1f)",
                eyeIdx, rawFrustum.nearZ, rawFrustum.farZ);
        }
    } else {
        if (!g_loggedFirstOverrideMenu.exchange(true, std::memory_order_relaxed)) {
            LOG("First 6DoF VR stereo camera override applied (mode=Menu, eye=%u, near=%.3f, far=%.1f)",
                eyeIdx, rawFrustum.nearZ, rawFrustum.farZ);
        }
    }

    OpenXRManager::Get().NotifyEyeRendered(eyeIdx);
}

void __fastcall Hooked_EndCamRender(void* vp, void* cam, void* backup) {
    g_origEndCamRender(vp, cam, backup);

    if (t_depth > 0 && t_stack[t_depth - 1].cam == cam && t_stack[t_depth - 1].vp == vp) {
        RestoreCameraEntryState(t_stack[--t_depth]);
    } else if (t_depth > 0) {
        // Fallback linear scan if nested out of order
        for (int i = t_depth - 1; i >= 0; --i) {
            if (t_stack[i].cam == cam && t_stack[i].vp == vp) {
                const CamOverrideEntry e = t_stack[i];
                for (int j = i; j < t_depth - 1; ++j) t_stack[j] = t_stack[j + 1];
                --t_depth;
                RestoreCameraEntryState(e);
                break;
            }
        }
    }
}

void __fastcall Hooked_SetupPickRay(void* vp, void* cam, void* overlay) {
    g_origSetupPickRay(vp, cam, overlay);

    if (!vp || !cam || t_depth <= 0) {
        return;
    }

    CamOverrideEntry* entry = nullptr;
    for (int i = t_depth - 1; i >= 0; --i) {
        if (t_stack[i].cam == cam && t_stack[i].vp == vp) {
            entry = &t_stack[i];
            break;
        }
    }
    if (!entry || !entry->isMenuOverride ||
        entry->effFrustum.isOrtho != 0 || entry->vrFrustum.isOrtho != 0) {
        return;
    }

    void* renderState = nullptr;
    void* vpPicker = nullptr;
    if (!SafeReadPtr(static_cast<const char*>(vp) + OFF_VP_RENDER_STATE, &renderState) || !renderState ||
        !SafeReadPtr(static_cast<const char*>(vp) + OFF_VP_PICKER, &vpPicker) || !vpPicker) {
        return;
    }

    uint32_t pickValid = 0;
    if (!SafeReadU32(static_cast<const char*>(renderState) + OFF_RS_PICK_VALID, &pickValid) || pickValid == 0) {
        return;
    }

    uint32_t pickMode = 0;
    if (!SafeReadU32(static_cast<const char*>(vpPicker) + OFF_PICKER_MODE, &pickMode) || pickMode != 0) {
        return;
    }

    float origPickNDC[2] = {};
    if (!SafeReadFloat2(static_cast<const char*>(renderState) + OFF_RS_PICK_NDC, origPickNDC) ||
        !std::isfinite(origPickNDC[0]) || !std::isfinite(origPickNDC[1])) {
        return;
    }

    const float effSpanX = entry->effFrustum.tanRight - entry->effFrustum.tanLeft;
    const float effSpanY = entry->effFrustum.tanTop   - entry->effFrustum.tanBottom;
    const float vrSpanX  = entry->vrFrustum.tanRight  - entry->vrFrustum.tanLeft;
    const float vrSpanY  = entry->vrFrustum.tanTop    - entry->vrFrustum.tanBottom;
    if (!std::isfinite(effSpanX) || !std::isfinite(effSpanY) ||
        !std::isfinite(vrSpanX)  || !std::isfinite(vrSpanY)  ||
        effSpanX <= 1e-4f || effSpanY <= 1e-4f ||
        vrSpanX  <= 1e-4f || vrSpanY  <= 1e-4f) {
        return;
    }

    const float origTanX = entry->effFrustum.tanLeft   + 0.5f * (origPickNDC[0] + 1.0f) * effSpanX;
    const float origTanY = entry->effFrustum.tanBottom + 0.5f * (origPickNDC[1] + 1.0f) * effSpanY;

    const ULONGLONG nowMs = GetTickCount64();
    g_lastMenuPickCam = cam;
    g_lastMenuPickCamMs = nowMs;
    OpenXRManager::Get().UpdateMenuCameraFrustum(
        entry->effFrustum.tanLeft, entry->effFrustum.tanRight,
        entry->effFrustum.tanBottom, entry->effFrustum.tanTop);

    entry->hasSavedOrigPickRay = true;
    entry->origPickNdcX = origPickNDC[0];
    entry->origPickNdcY = origPickNDC[1];
    entry->origPickTanX = origTanX;
    entry->origPickTanY = origTanY;

    g_hasLastMenuOrigPick = true;
    g_lastMenuOrigPickNdcX = origPickNDC[0];
    g_lastMenuOrigPickNdcY = origPickNDC[1];
    g_lastMenuOrigPickTanX = origTanX;
    g_lastMenuOrigPickTanY = origTanY;
    g_lastMenuOrigPickMs = nowMs;

    // 3D Manialink overlays (0x5B9A90) transform camPicker (cam + 0x288) by origLoc (restored by EndCamRender),
    // so camPicker must keep the un-rotated origLoc ray even when the headset looks away (>90 deg).
    RestoreCamPickerOrigRay(cam, origPickNDC[0], origPickNDC[1], origTanX, origTanY);

    const Vec3 vWorld = (entry->anchorLeft * origTanX) + (entry->anchorUp * origTanY) + entry->anchorDir;
    const Vec3 vVr{
        Dot(entry->vrLeft, vWorld),
        Dot(entry->vrUp,   vWorld),
        Dot(entry->vrDir,  vWorld)
    };

    if (!std::isfinite(vVr.x) || !std::isfinite(vVr.y) || !std::isfinite(vVr.z) || vVr.z <= 0.05f) {
        SafeWriteU32(static_cast<char*>(renderState) + OFF_RS_PICK_VALID, 0);
        return;
    }

    const float vrTanX = vVr.x / vVr.z;
    const float vrTanY = vVr.y / vVr.z;
    const float vrPickNdcX = 2.0f * (vrTanX - entry->vrFrustum.tanLeft)   / vrSpanX - 1.0f;
    const float vrPickNdcY = 2.0f * (vrTanY - entry->vrFrustum.tanBottom) / vrSpanY - 1.0f;

    const Vec3 deltaW{
        entry->anchorPos.x - entry->vrPos.x,
        entry->anchorPos.y - entry->vrPos.y,
        entry->anchorPos.z - entry->vrPos.z
    };
    const Vec3 originVr{
        Dot(entry->vrLeft, deltaW),
        Dot(entry->vrUp,   deltaW),
        Dot(entry->vrDir,  deltaW)
    };

    if (!std::isfinite(vrPickNdcX) || !std::isfinite(vrPickNdcY) ||
        !std::isfinite(originVr.x) || !std::isfinite(originVr.y) || !std::isfinite(originVr.z)) {
        return;
    }

    char* rsBase = static_cast<char*>(renderState);
    SafeWriteFloat2(rsBase + OFF_RS_PICK_NDC,    vrPickNdcX, vrPickNdcY);
    SafeWriteFloat3(rsBase + OFF_RS_PICK_ORIGIN, originVr.x, originVr.y, originVr.z);
    SafeWriteFloat3(rsBase + OFF_RS_PICK_DIR,    vrTanX, vrTanY, 1.0f);

    GmFrustum pickF{};
    if (SafeReadFrustum(rsBase + OFF_RS_PICK_FRUSTUM, &pickF) && pickF.isOrtho == 0) {
        pickF.tanLeft   = vrTanX - 0.02f;
        pickF.tanRight  = vrTanX + 0.02f;
        pickF.tanBottom = vrTanY - 0.02f;
        pickF.tanTop    = vrTanY + 0.02f;
        SafeWriteFrustum(rsBase + OFF_RS_PICK_FRUSTUM, pickF);
    }

    char* vpPickerBase = static_cast<char*>(vpPicker);
    SafeWriteFloat2(vpPickerBase + OFF_PICKER_NDC,    vrPickNdcX, vrPickNdcY);
    SafeWriteFloat3(vpPickerBase + OFF_PICKER_DIR,    vrTanX, vrTanY, 1.0f);
    SafeWriteFloat3(vpPickerBase + OFF_PICKER_ORIGIN, originVr.x, originVr.y, originVr.z);

    if (!g_loggedMenuPickDecouple.exchange(true, std::memory_order_relaxed)) {
        LOG("Decoupled 3D menu picking ray from VR head pose (SetupPickRay hook active)");
    }
}

} // namespace

namespace GameHooks {

bool Install() {
    if (g_installed.load()) return true;

    HMODULE exeMod = GetModuleHandleW(nullptr);
    if (!exeMod) return false;
    uintptr_t base = reinterpret_cast<uintptr_t>(exeMod);

    const uint8_t pHeavy[8] = { 0x4C, 0x8B, 0xDC, 0x56, 0x57, 0x41, 0x56, 0x48 };
    const uint8_t pBegin[8] = { 0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57, 0x41, 0x54 };
    const uint8_t pEnd[8]   = { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41 };
    const uint8_t pGetL[8]  = { 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00 };
    const uint8_t pSetL[8]  = { 0x48, 0x83, 0xEC, 0x28, 0x4C, 0x8B, 0xD1, 0xB9 };
    const uint8_t pGetF[8]  = { 0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00, 0x65 };
    const uint8_t pSetF[8]  = { 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00 };

    if (!CheckPrologue("HeavyUpdate",    base + RVA_HeavyUpdate,    pHeavy, 8) ||
        !CheckPrologue("BeginCamRender", base + RVA_BeginCamRender, pBegin, 8) ||
        !CheckPrologue("EndCamRender",   base + RVA_EndCamRender,   pEnd,   8) ||
        !CheckPrologue("CamGetLoc",      base + RVA_CamGetLoc,      pGetL,  8) ||
        !CheckPrologue("CamSetLoc",      base + RVA_CamSetLoc,      pSetL,  8) ||
        !CheckPrologue("CamGetFrustum",  base + RVA_CamGetFrustum,  pGetF,  8) ||
        !CheckPrologue("CamSetFrustum",  base + RVA_CamSetFrustum,  pSetF,  8)) {
        LOG("WARNING: ManiaPlanet.exe version mismatch; disabling native camera hooks (Menu Quad fallback only).");
        return false;
    }

    g_fnCamGetLoc     = reinterpret_cast<PFN_CamGetLoc>(base + RVA_CamGetLoc);
    g_fnCamSetLoc     = reinterpret_cast<PFN_CamSetLoc>(base + RVA_CamSetLoc);
    g_fnCamGetFrustum = reinterpret_cast<PFN_CamGetFrustum>(base + RVA_CamGetFrustum);
    g_fnCamSetFrustum = reinterpret_cast<PFN_CamSetFrustum>(base + RVA_CamSetFrustum);

    MH_STATUS mhInit = MH_Initialize();
    if (mhInit != MH_OK && mhInit != MH_ERROR_ALREADY_INITIALIZED) {
        LOG("ERROR: MH_Initialize failed in GameHooks::Install (%d)", static_cast<int>(mhInit));
        return false;
    }

    auto hookFn = [](const char* label, uintptr_t target, void* detour, void** orig) -> bool {
        MH_STATUS st = MH_CreateHook(reinterpret_cast<void*>(target), detour, orig);
        if (st != MH_OK) {
            LOG("ERROR: MH_CreateHook(%s) failed (%d)", label, static_cast<int>(st));
            return false;
        }
        st = MH_EnableHook(reinterpret_cast<void*>(target));
        if (st != MH_OK) {
            LOG("ERROR: MH_EnableHook(%s) failed (%d)", label, static_cast<int>(st));
            return false;
        }
        LOG("Hooked %s at 0x%llX", label, static_cast<unsigned long long>(target));
        return true;
    };

    if (!hookFn("HeavyUpdate",    base + RVA_HeavyUpdate,    reinterpret_cast<void*>(Hooked_HeavyUpdate),    reinterpret_cast<void**>(&g_origHeavyUpdate)) ||
        !hookFn("BeginCamRender", base + RVA_BeginCamRender, reinterpret_cast<void*>(Hooked_BeginCamRender), reinterpret_cast<void**>(&g_origBeginCamRender)) ||
        !hookFn("EndCamRender",   base + RVA_EndCamRender,   reinterpret_cast<void*>(Hooked_EndCamRender),   reinterpret_cast<void**>(&g_origEndCamRender))) {
        return false;
    }

    auto tryOptionalHook = [&](const char* label, uintptr_t rva, const uint8_t* prologue, void* detour, void** orig) {
        if (CheckPrologue(label, base + rva, prologue, 8)) {
            if (!hookFn(label, base + rva, detour, orig)) {
                LOG("WARNING: Could not hook %s; optional feature disabled.", label);
            }
        } else {
            LOG("WARNING: %s prologue mismatch; optional feature disabled.", label);
        }
    };

    const uint8_t pOverlays[8]    = { 0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55 };
    const uint8_t pTargetSize[8]  = { 0x83, 0xB9, 0x5C, 0x02, 0x00, 0x00, 0x00, 0x74 };
    const uint8_t pVehInternal[8] = { 0x40, 0x55, 0x53, 0x41, 0x57, 0x48, 0x8D, 0x6C };
    const uint8_t pTmRace[8]      = { 0x4C, 0x8B, 0xDC, 0x55, 0x53, 0x56, 0x49, 0x8D };
    const uint8_t pTmRace2[8]     = { 0x4C, 0x8B, 0xDC, 0x55, 0x53, 0x56, 0x49, 0x8D };
    const uint8_t pTmRace3[8]     = { 0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57, 0x41, 0x54 };
    const uint8_t pPick[8]        = { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x7C };
    const uint8_t pCamRes[8]      = { 0x0F, 0x10, 0x41, 0x20, 0x0F, 0x11, 0x02, 0x0F };

    tryOptionalHook("RenderOverlaysInner",    RVA_RenderOverlaysInner,    pOverlays,
                    reinterpret_cast<void*>(Hooked_RenderOverlaysInner),    reinterpret_cast<void**>(&g_origRenderOverlaysInner));
    tryOptionalHook("GetSwapChainTargetSize", RVA_GetSwapChainTargetSize, pTargetSize,
                    reinterpret_cast<void*>(Hooked_GetSwapChainTargetSize), reinterpret_cast<void**>(&g_origGetSwapChainTargetSize));
    tryOptionalHook("VehicleInternalUpdate",  RVA_VehicleInternal_Update, pVehInternal,
                    reinterpret_cast<void*>(Hooked_VehicleInternalUpdate),  reinterpret_cast<void**>(&g_origVehicleInternalUpdate));
    tryOptionalHook("TrackManiaRaceUpdate",   RVA_TrackManiaRace_Update,  pTmRace,
                    reinterpret_cast<void*>(Hooked_TrackManiaRaceUpdate),   reinterpret_cast<void**>(&g_origTrackManiaRaceUpdate));
    tryOptionalHook("TrackManiaRace2Update",  RVA_TrackManiaRace2_Update, pTmRace2,
                    reinterpret_cast<void*>(Hooked_TrackManiaRace2Update),  reinterpret_cast<void**>(&g_origTrackManiaRace2Update));
    tryOptionalHook("TrackManiaRace3Update",  RVA_TrackManiaRace3_Update, pTmRace3,
                    reinterpret_cast<void*>(Hooked_TrackManiaRace3Update),  reinterpret_cast<void**>(&g_origTrackManiaRace3Update));
    tryOptionalHook("SetupPickRay",           RVA_SetupPickRay,           pPick,
                    reinterpret_cast<void*>(Hooked_SetupPickRay),           reinterpret_cast<void**>(&g_origSetupPickRay));
    tryOptionalHook("GetCameraResult",        RVA_GetCameraResult,        pCamRes,
                    reinterpret_cast<void*>(Hooked_GetCameraResult),        reinterpret_cast<void**>(&g_origGetCameraResult));

    const uint8_t pMwId[8] = { 0x8B, 0x11, 0x8B, 0xC2, 0x25, 0x00, 0x00, 0x00 };
    const uint8_t pColl[8] = { 0x8B, 0x11, 0x33, 0xC0, 0x48, 0x8D, 0x0D, 0x25 };
    if (CheckPrologue("MwIdToCStr", base + RVA_MwIdToCStr, pMwId, 8)) {
        g_fnMwIdToCStr = reinterpret_cast<PFN_MwIdToCStr>(base + RVA_MwIdToCStr);
    } else {
        LOG("WARNING: MwIdToCStr prologue mismatch; per-mode profile detection limited.");
    }
    if (CheckPrologue("CollectionIdToCStr", base + RVA_CollectionIdToCStr, pColl, 8)) {
        g_fnCollectionIdToCStr = reinterpret_cast<PFN_CollectionIdToCStr>(base + RVA_CollectionIdToCStr);
    } else {
        LOG("WARNING: CollectionIdToCStr prologue mismatch; collection fallback disabled.");
    }

    g_installed.store(true);
    LOG("Native ManiaPlanet 4 camera, cockpit & resolution hooks installed successfully!");
    return true;
}

void Uninstall() {
    g_installed.store(false);
    g_loggedFirstOverrideMenu.store(false);
    g_loggedFirstOverrideRace.store(false);
    g_loggedFirstChassis.store(false);
    g_loggedResOverride.store(false);
    g_loggedSecondaryMenuCam.store(false);
    g_loggedOverlay3dMenuCam.store(false);
    g_loggedMenuPickDecouple.store(false);
    g_loggedPreventCarHide.store(false);
    g_loggedCamPickerRestore.store(false);
    g_leakedStackLogCount.store(0);
    g_app.store(nullptr);
    g_lastMenuPickCam = nullptr;
    g_lastMenuPickCamMs = 0;
    g_hasLastMenuOrigPick = false;
    g_lastMenuOrigPickNdcX = 0.0f;
    g_lastMenuOrigPickNdcY = 0.0f;
    g_lastMenuOrigPickTanX = 0.0f;
    g_lastMenuOrigPickTanY = 0.0f;
    g_lastMenuOrigPickMs = 0;
    g_fnMwIdToCStr = nullptr;
    g_fnCollectionIdToCStr = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_diagMutex);
        g_hasMenuDiag = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_chassisMutex);
        g_carChassisMs = 0;
    }
}

bool IsInstalled() {
    return g_installed.load(std::memory_order_relaxed);
}

bool IsInRace() {
    void* app = g_app.load(std::memory_order_relaxed);
    return SafeCheckIsInRace(app);
}

void OnFrameEnd() {
    if (t_depth > 0) {
        uint32_t warnIdx = g_leakedStackLogCount.fetch_add(1, std::memory_order_relaxed);
        if (warnIdx < 5 || (warnIdx % 300) == 0) {
            LOG("WARNING: Unmatched BeginCamRender without EndCamRender at frame end (depth=%d); unwinding stack",
                t_depth);
        }
        for (int i = t_depth - 1; i >= 0; --i) {
            RestoreCameraEntryState(t_stack[i]);
        }
        t_depth = 0;
    }
    if (IsInRace()) {
        g_hasLastMenuOrigPick = false;
        g_lastMenuPickCam = nullptr;
    }
}

bool GetActiveModeKey(char* outBuf, size_t bufSize) {
    if (!outBuf || bufSize < 2) return false;
    outBuf[0] = '\0';

    void* app = g_app.load(std::memory_order_relaxed);
    if (!app) return false;

    char loadedTitle[96] = {};
    char mapTitle[96] = {};
    char vehicle[64] = {};
    char coll[64] = {};
    bool hasMap = false;

    if (!SafeReadModeComponents(app,
                                loadedTitle, sizeof(loadedTitle),
                                mapTitle, sizeof(mapTitle),
                                vehicle, sizeof(vehicle),
                                coll, sizeof(coll),
                                &hasMap)) {
        return false;
    }

    auto isPlaceholder = [](const char* s) -> bool {
        return !s || s[0] == '\0' ||
               _stricmp(s, "Unassigned") == 0 ||
               _stricmp(s, "Default") == 0 ||
               _stricmp(s, "None") == 0 ||
               _stricmp(s, "ManiaPlanet") == 0;
    };

    if (!hasMap && isPlaceholder(loadedTitle)) {
        return false;
    }

    const char* primary = !isPlaceholder(loadedTitle) ? loadedTitle
                        : (!isPlaceholder(mapTitle) ? mapTitle
                        : (!isPlaceholder(coll) ? coll : ""));
    const char* veh = !isPlaceholder(vehicle) ? vehicle
                    : (!isPlaceholder(coll) ? coll : "");

    if (primary[0] != '\0' && veh[0] != '\0' && _stricmp(primary, veh) != 0) {
        snprintf(outBuf, bufSize, "%s_%s", primary, veh);
    } else if (primary[0] != '\0') {
        snprintf(outBuf, bufSize, "%s", primary);
    } else if (veh[0] != '\0') {
        snprintf(outBuf, bufSize, "%s", veh);
    } else {
        return false;
    }

    return outBuf[0] != '\0';
}

} // namespace GameHooks
