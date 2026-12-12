#include "game_hooks.h"
#include "openxr_manager.h"
#include "vr_config.h"
#include "log.h"
#include "MinHook.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <type_traits>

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
constexpr uintptr_t RVA_EditorOrbital_Update    = 0x841F60;
constexpr uintptr_t RVA_EditorOrbital_ComputeLoc= 0x844430;
constexpr uintptr_t RVA_Orbital3d_Update        = 0x8E3270;
constexpr uintptr_t RVA_Painter_Project         = 0xA201B0;
constexpr uintptr_t RVA_Painter_Undo            = 0xA26DE0;
constexpr uintptr_t RVA_Painter_Redo            = 0xA26E80;
constexpr uintptr_t RVA_Painter_ToggleSymmetry  = 0xA221D0;
constexpr uintptr_t RVA_Painter_ToggleColorPicker = 0xA21750;
constexpr uintptr_t RVA_Painter_AdjustScale     = 0xA1EBA0;
constexpr uintptr_t RVA_Painter_AdjustRoll      = 0xA1E7E0;
constexpr uintptr_t RVA_Painter_AdjustOpacity   = 0xA1E830;
constexpr uintptr_t RVA_Painter_AdjustShininess = 0xA1E860;
constexpr uintptr_t RVA_Mesh_ComputeWorldRay    = 0xB502C0;
constexpr uintptr_t RVA_Mesh_GetMousePosNDC     = 0xB508D0;
constexpr uintptr_t RVA_MwIdToCStr              = 0x285710;
constexpr uintptr_t RVA_CollectionIdToCStr      = 0x6B7EA0;
constexpr uintptr_t RVA_SceneFindVehicleVis     = 0x3DEF00;
constexpr uintptr_t RVA_ArenaNow                = 0x1C99808;

constexpr uint32_t INVALID_ENTITY_ID = 0x0FF00000u;

constexpr uint32_t CLSID_CGameCtnEditorCommon = 0x0310E000u;
constexpr uint32_t CLSID_CGameCtnPainter      = 0x030B8000u;
constexpr uint32_t CLSID_CGameEditorMesh      = 0x0328B000u;
constexpr uint32_t CLSID_CGameEditorItem      = 0x0319B000u;
constexpr uint32_t CLSID_CGameEditorVehicle   = 0x0322F000u;
constexpr uint32_t CLSID_CGameCtnMediaTracker = 0x030B1000u;
constexpr uint32_t CLSID_CSceneVehicleVis     = 0x0A018000u;
constexpr uint32_t CLSID_CSystemFidFile       = 0x0B00A000u;
constexpr uint32_t CLSID_CTrackManiaRaceNew   = 0x24016000u;
constexpr uint32_t CLSID_CTrackManiaPlayer    = 0x24031000u;

constexpr size_t OFF_TARGET_SCENE             = 0x00;
constexpr size_t OFF_TARGET_ENTITY_ID         = 0x20;
constexpr size_t OFF_VIS_MODEL                = 0x08;
constexpr size_t OFF_VIS_ASYNC_STATE          = 0x4B4;
constexpr size_t OFF_NOD_FID                  = 0x08;
constexpr size_t OFF_FID_SHORT_FILENAME       = 0xC8;
constexpr size_t OFF_FID_SHORT_LEN            = 0xD0;

// Verified struct offsets
constexpr size_t OFF_APP_ACTIVE_MENUS_COUNT = 0x180;
constexpr size_t OFF_APP_MENUS              = 0x368;
constexpr size_t OFF_APP_ROOT_MAP           = 0x378;
constexpr size_t OFF_APP_CURRENT_PLAYGROUND = 0x3F8;
constexpr size_t OFF_APP_EDITOR             = 0x7C8;
constexpr size_t OFF_APP_LOADED_TITLE       = 0x8B8;
constexpr size_t OFF_MENUS_PAINTER          = 0xB98;
constexpr size_t OFF_MENUS_DIALOG_FRAME_0   = 0x1268; // CControlFrame*[3]: InGameDialog/Dialog/SystemDialog (0x140932DC0)
constexpr size_t OFF_MENUS_INGAME_MENU_DISP = 0x1294; // uint32_t ActiveContext_InGameMenuDisplayed (0x140945E54)
constexpr size_t OFF_MENUS_DIALOG_LAYER_0   = 0x1920; // CUILayer*[3] (0x140933020)
constexpr size_t OFF_MENUS_DIALOG_LAYER_FB  = 0x1928; // CUILayer* fallback (0x140933038)
constexpr size_t OFF_MENUS_CLASSIC_DIALOG   = 0x1938; // ClassicDialog (0x140949FE0 -> 0x1407695B0)
constexpr size_t OFF_UILAYER_VISIBLE        = 0x110;  // uint32_t visible flag (0x14093304F / 0x1407695BC)
constexpr size_t OFF_CLASSIC_DLG_LAYER      = 0x160;  // (0x1407695B0)
constexpr size_t OFF_CLASSIC_DLG_ACTIVE     = 0x2C;   // (0x1407695C5)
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
constexpr size_t OFF_PICKER_HAS_HIT         = 0x18;
constexpr size_t OFF_PICKER_MODE            = 0x1C;
constexpr size_t OFF_PICKER_MOUSE_NDC       = 0x20;
constexpr size_t OFF_PICKER_NDC             = 0x48;
constexpr size_t OFF_PICKER_DIR             = 0x50;
constexpr size_t OFF_PICKER_ORIGIN          = 0x5C;
constexpr size_t OFF_PICKER_HIT_WORLD       = 0x74;
constexpr size_t OFF_PICKER_HIT_MOBIL       = 0x100;
constexpr size_t OFF_CAMCTRL_HIDE_DIST      = 0x5C;
constexpr size_t OFF_CAMCTRL_HIDE_ENT       = 0x78;
constexpr size_t OFF_CAMCTRL_TARGET_INFO    = 0xB0;
constexpr size_t OFF_TARGET_CHASSIS_LOC     = 0x30;
constexpr size_t OFF_CAMRES_HIDE_DIST       = 0x3C;
constexpr size_t OFF_CAMRES_HIDE_ENT        = 0x58;
constexpr size_t OFF_EDORB_VANGLE           = 0xD0;
constexpr size_t OFF_EDORB_HANGLE           = 0xD4;
constexpr size_t OFF_EDORB_DIST             = 0xD8;
constexpr size_t OFF_EDORB_TARGET_X         = 0xDC;
constexpr size_t OFF_ORB3D_RADIUS           = 0xC4;
constexpr size_t OFF_ORB3D_LATITUDE         = 0xC8;
constexpr size_t OFF_ORB3D_LONGITUDE        = 0xCC;
constexpr size_t OFF_ORB3D_RAD_MIN          = 0xD4;
constexpr size_t OFF_ORB3D_RAD_MAX          = 0xD8;
constexpr size_t OFF_ORB3D_LAT_MIN          = 0xDC;
constexpr size_t OFF_ORB3D_LAT_MAX          = 0xE0;
constexpr size_t OFF_ORB3D_PAN_X            = 0x12C;
constexpr size_t OFF_PAINTER_MODE           = 0x18;
constexpr size_t OFF_PAINTER_VIEW_CONT      = 0x138;
constexpr size_t OFF_PAINTER_ROLL           = 0x404;
constexpr size_t OFF_PAINTER_EYEDROPPER     = 0x4C8;
constexpr size_t OFF_PAINTER_SYMMETRY       = 0x4D0;

// Verified Race HUD & UI visibility offsets
constexpr size_t OFF_MAP_IS_LAP             = 0xA8;
constexpr size_t OFF_MAP_NB_LAPS            = 0xAC;
constexpr size_t OFF_MAP_BLOCKS_PTR         = 0x248;
constexpr size_t OFF_MAP_BLOCKS_CNT         = 0x250;
constexpr size_t OFF_MAP_CHALLENGE_PARAMS   = 0x2A8;
constexpr size_t OFF_CPARAMS_BRONZE         = 0x18;
constexpr size_t OFF_CPARAMS_SILVER         = 0x1C;
constexpr size_t OFF_CPARAMS_GOLD           = 0x20;
constexpr size_t OFF_CPARAMS_AUTHOR         = 0x24;
constexpr size_t OFF_BLOCK_INFO             = 0x28;
constexpr size_t OFF_BLOCKINFO_WAYPOINT_TYPE= 0x138;
constexpr size_t OFF_BLOCK_COORD_X          = 0x414;
constexpr size_t OFF_MAP_ANCHORED_PTR       = 0x5A8;
constexpr size_t OFF_MAP_ANCHORED_CNT       = 0x5B0;
constexpr size_t OFF_MAP_GRID_SQ_SIZE       = 0x6E0;
constexpr size_t OFF_MAP_GRID_SQ_HEIGHT     = 0x6E4;
constexpr size_t OFF_MAP_GRID_MODE          = 0x710;
constexpr size_t OFF_ANCHORED_POS           = 0x44;
constexpr size_t OFF_ANCHORED_ITEMMODEL     = 0x130;
constexpr size_t OFF_ITEMMODEL_WAYPOINT     = 0x160;
constexpr size_t OFF_APP_ARENA_MGR          = 0x2D8;
constexpr size_t OFF_PG_UICONFIGS_PTR       = 0x1A0;
constexpr size_t OFF_PG_UICONFIGS_CNT       = 0x1A8;
constexpr size_t OFF_PG_UICONFIG_DEF        = 0x1B0;
constexpr size_t OFF_PG_PLAYERS_CNT         = 0x1C8;
constexpr size_t OFF_PG_RESOURCES           = 0x1E8;
constexpr size_t OFF_PGRES_MAP              = 0x18;
constexpr size_t OFF_PGRES_LANDMARKS_PTR    = 0x68;
constexpr size_t OFF_PGRES_LANDMARKS_CNT    = 0x70;
constexpr size_t STRIDE_LANDMARK            = 0x78;
constexpr size_t OFF_LM_ORDER               = 0x10;
constexpr size_t OFF_LM_POS                 = 0x44;
constexpr size_t OFF_LM_FLAGS               = 0x50;
constexpr size_t OFF_PG_TERMINALS_PTR       = 0xA00;
constexpr size_t OFF_PG_TERMINALS_CNT       = 0xA08;
constexpr size_t OFF_UICFG_SEQUENCE         = 0x50;
constexpr size_t OFF_UICFG_SCORETABLE_VIS   = 0x100;
constexpr size_t OFF_TERM_CTRL_PLAYER       = 0x18;
constexpr size_t OFF_TERM_GUI_PLAYER        = 0x20;
constexpr size_t OFF_PL_INNER_A             = 0x18;
constexpr size_t OFF_PL_RACE_STATE          = 0x2D0;
constexpr size_t OFF_PL_RACE_START          = 0x428;
constexpr size_t OFF_PL_LAP_START           = 0x42C;
constexpr size_t OFF_PL_RANK                = 0x438;
constexpr size_t OFF_PL_RESPAWNS            = 0x458;
constexpr size_t OFF_PL_CP_RACE_PTR         = 0x460;
constexpr size_t OFF_PL_CP_RACE_CNT         = 0x468;
constexpr size_t OFF_PL_CP_LAP_PTR          = 0x480;
constexpr size_t OFF_PL_CP_LAP_CNT          = 0x488;
constexpr size_t OFF_PL_CUR_NB_LAPS         = 0x490;
constexpr size_t OFF_PL_INNER_SCORE         = 0x668;
constexpr size_t OFF_SCORE_BEST_TIME        = 0x60;
constexpr size_t OFF_SCORE_LAPS_NB_CP       = 0x78;
constexpr size_t OFF_SCORE_LAST_RACE_TIME   = 0xA8;
constexpr size_t OFF_SCORE_BEST_RACE        = 0x140;
constexpr size_t OFF_SCORE_PREV_RACE        = 0x150;
constexpr size_t OFF_SCORE_VALID            = 0x244;
constexpr size_t OFF_RR_INNER               = 0x18;
constexpr size_t OFF_RR_TIME                = 0x00;
constexpr size_t OFF_RR_CP_PTR              = 0x10;
constexpr size_t OFF_RR_CP_CNT              = 0x18;

struct CMwClassInfoRaw {
    void* vtbl;
    const char* className;
    uint8_t pad10[8];
    uint32_t classId;
    uint32_t pad1c;
    CMwClassInfoRaw* parent;
};

struct GmNat2 {
    uint32_t x;
    uint32_t y;
};
static_assert(sizeof(GmNat2) == 8, "GmNat2 size mismatch");

struct SceneEntityHandle {
    uint32_t clsid;
    uint32_t pad;
    void* ptr;
};
static_assert(sizeof(SceneEntityHandle) == 16, "SceneEntityHandle size mismatch");

struct RawVehicleVisData {
    float speedMs;
    float inputSteer;
    float inputGas;
    bool  isBraking;
    float engineRpm;
    int32_t engineGear;
    bool  isTurbo;
    float turboRatio;
    bool  isSliding;
    int   wheelsContact;
    int   wheelsSkidding;
    float maxWheelSlip;
    bool  offRoadSurface;
    uint32_t primarySurfaceMat;
    WheelTelemetry wheels[4];
    char  carModelRaw[96];
};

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
using PFN_GetCameraResult         = int(__fastcall*)(void* camCtrl, void* outResult);
using PFN_EditorOrbitalComputeLoc = void(__fastcall*)(void* camCtrl, int flag);
using PFN_PainterProject          = void(__fastcall*)(void* painter, float mouseX, float mouseY, int isApply, uint64_t unusedArg5, int isSymmetryPass);
using PFN_PainterVoid             = void(__fastcall*)(void* painter);
using PFN_PainterFloat            = void(__fastcall*)(void* painter, float delta);
using PFN_MeshComputeWorldRay     = void(__fastcall*)(void* helper, const float* mouseNDC, float* outOriginW, float* outDirW, int isOrtho);
using PFN_MeshGetMousePosNDC      = int(__fastcall*)(void* helper, float* outNdc);
using PFN_MwIdToCStr              = const char*(__fastcall*)(const uint32_t* pMwId);
using PFN_CollectionIdToCStr      = const char*(__fastcall*)(const uint32_t* pCollId);
using PFN_SceneFindVehicleVis     = SceneEntityHandle*(__fastcall*)(SceneEntityHandle* outHandle, void* scene, const void* entityId16, uint32_t targetClsid);

PFN_HeavyUpdate             g_origHeavyUpdate             = nullptr;
PFN_BeginCamRender          g_origBeginCamRender          = nullptr;
PFN_EndCamRender            g_origEndCamRender            = nullptr;
PFN_RenderOverlaysInner     g_origRenderOverlaysInner     = nullptr;
PFN_GetSwapChainTargetSize  g_origGetSwapChainTargetSize  = nullptr;
PFN_CamCtrlUpdate           g_origVehicleInternalUpdate   = nullptr;
PFN_CamCtrlUpdate           g_origTrackManiaRaceUpdate    = nullptr;
PFN_CamCtrlUpdate           g_origTrackManiaRace2Update   = nullptr;
PFN_CamCtrlUpdate           g_origTrackManiaRace3Update   = nullptr;
PFN_CamCtrlUpdate           g_origEditorOrbitalUpdate     = nullptr;
PFN_CamCtrlUpdate           g_origOrbital3dUpdate         = nullptr;
PFN_SetupPickRay            g_origSetupPickRay            = nullptr;
PFN_GetCameraResult         g_origGetCameraResult         = nullptr;
PFN_PainterProject          g_origPainterProject          = nullptr;
PFN_MeshComputeWorldRay     g_origMeshComputeWorldRay     = nullptr;
PFN_MeshGetMousePosNDC      g_origMeshGetMousePosNDC      = nullptr;

PFN_CamGetLoc               g_fnCamGetLoc                 = nullptr;
PFN_CamSetLoc               g_fnCamSetLoc                 = nullptr;
PFN_CamGetFrustum           g_fnCamGetFrustum             = nullptr;
PFN_CamSetFrustum             g_fnCamSetFrustum             = nullptr;
PFN_EditorOrbitalComputeLoc g_fnEditorOrbitalComputeLoc   = nullptr;
PFN_PainterVoid             g_fnPainterUndo               = nullptr;
PFN_PainterVoid             g_fnPainterRedo               = nullptr;
PFN_PainterVoid             g_fnPainterToggleSymmetry     = nullptr;
PFN_PainterVoid             g_fnPainterToggleColorPicker  = nullptr;
PFN_PainterFloat            g_fnPainterAdjustScale        = nullptr;
PFN_PainterFloat            g_fnPainterAdjustRoll         = nullptr;
PFN_PainterFloat            g_fnPainterAdjustOpacity      = nullptr;
PFN_PainterFloat            g_fnPainterAdjustShininess    = nullptr;
PFN_MwIdToCStr              g_fnMwIdToCStr                = nullptr;
PFN_CollectionIdToCStr      g_fnCollectionIdToCStr        = nullptr;
PFN_SceneFindVehicleVis     g_fnSceneFindVehicleVis       = nullptr;

std::atomic<bool>  g_installed{ false };
std::atomic<bool>  g_loggedFirstOverrideMenu{ false };
std::atomic<bool>  g_loggedFirstOverrideRace{ false };
std::atomic<bool>  g_loggedFirstOverrideEditor{ false };
std::atomic<bool>  g_loggedFirstEditorWorldPick{ false };
std::atomic<bool>  g_loggedFirstPainterSpray{ false };
std::atomic<bool>  g_loggedFirstOrbital3d{ false };
std::atomic<bool>  g_loggedFirstEditorOrbital{ false };
std::atomic<bool>  g_loggedFirstMeshRay{ false };
std::atomic<bool>  g_loggedFirstChassis{ false };
std::atomic<bool>  g_loggedFirstTelemetry{ false };
std::atomic<bool>  g_loggedCarModel{ false };
std::atomic<bool>  g_loggedResOverride{ false };
std::atomic<bool>  g_loggedSecondaryMenuCam{ false };
std::atomic<bool>  g_loggedOverlay3dMenuCam{ false };
std::atomic<bool>  g_loggedEditorOverlay3dCam{ false };
std::atomic<bool>  g_loggedMenuPickDecouple{ false };
std::atomic<bool>  g_loggedPreventCarHide{ false };
std::atomic<bool>  g_loggedCamPickerRestore{ false };
std::atomic<uint32_t> g_leakedStackLogCount{ 0 };
std::atomic<void*> g_app{ nullptr };
std::atomic<uintptr_t> g_exeBase{ 0 };
std::atomic<uintptr_t> g_exeSize{ 0 };
std::atomic<uint64_t> g_camTickSeq{ 0 };
std::atomic<uint64_t> g_lastEditorCamSeq{ 0 };
std::atomic<uint64_t> g_lastRaceCamSeq{ 0 };
std::atomic<bool>  g_cachedInEditor{ false };
std::atomic<int>   g_cachedEditorKind{ EDITOR_NONE };
std::atomic<bool>  g_cachedHasActiveMenus{ false };

std::mutex g_editorStateMutex;
char       g_cachedEditorClassName[96] = {};
bool       g_prevLoggedInEditor = false;
int        g_prevLoggedEditorKind = -1;
char       g_prevLoggedEditorClass[96] = {};
bool       g_prevLoggedEditorHasMenu = false;
void*      g_editorBaselinePtr = nullptr;
uint32_t   g_editorBaselineMenus = 0;
PainterLiveState g_painterLiveState{};

std::mutex g_editorCtrlMutex;
bool       g_hasEditorCtrlLoc = false;
GmIso4     g_editorCtrlLoc{};
float      g_editorCtrlPosW[3] = {};
GmFrustum  g_lastPainterProjF{};
bool       g_hasLastPainterProjF = false;
ULONGLONG  g_editorCtrlLocMs = 0;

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

struct Vec3 {
    float x, y, z;
    Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
};

std::mutex g_telemetryMutex;
VehicleTelemetry g_vehicleTelemetry{};
uint64_t   g_vehicleTelemetryMs = 0;
bool       g_hasPrevDerivChassis = false;
GmIso4     g_prevDerivChassis{};
float      g_prevDerivSpeedMs = 0.0f;
LARGE_INTEGER g_prevDerivQpc{};
bool       g_hasPrevVelWorld = false;
Vec3       g_prevVelWorld{};
float      g_smoothGForceLatM = 0.0f;
float      g_smoothGForceVertM = 0.0f;
float      g_smoothGForceLonM = 0.0f;
float      g_smoothLookToApexYaw = 0.0f;
int        g_prevWheelsContact = -1;
int        g_prevEngineGear = -99;
char       g_lastLoggedCarModel[64] = {};

struct MapWaypoint {
    float   x;
    float   y;
    float   z;
    int32_t order;
    uint8_t isFinish;
    uint8_t isCp;
};
constexpr int kMaxCachedWaypoints = 256;

std::mutex g_raceHudMutex;
void*      g_cachedCpMap = nullptr;
uint32_t   g_cachedCpBlockCnt = 0;
int32_t    g_cachedCpCount = 0;
void*      g_cachedWpMap = nullptr;
uint32_t   g_cachedWpBlockCnt = 0;
MapWaypoint g_cachedWaypoints[kMaxCachedWaypoints] = {};
int        g_cachedWaypointCount = 0;
int32_t    g_prevCpProgress = 0;
uint64_t   g_lastCpCrossMs = 0;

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

bool SafeWritePtr(void* addr, void* val) {
    if (!addr) return false;
    __try {
        *reinterpret_cast<void**>(addr) = val;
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

bool SafeReadFloat(const void* addr, float* outVal) {
    if (!addr || !outVal) return false;
    __try {
        *outVal = *reinterpret_cast<const float*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadFloat3(const void* addr, float out[3]) {
    if (!addr || !out) return false;
    __try {
        const float* p = static_cast<const float*>(addr);
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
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
        uint32_t activeMenus = *reinterpret_cast<const uint32_t*>(base + OFF_APP_ACTIVE_MENUS_COUNT);
        return (playground != nullptr && activeMenus == 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadEditorHeader(void* app, void** outPlayground, void** outEditor,
                          uint32_t* outActiveMenus, void** outMenuPainter = nullptr) {
    if (outPlayground) *outPlayground = nullptr;
    if (outEditor) *outEditor = nullptr;
    if (outActiveMenus) *outActiveMenus = 0;
    if (outMenuPainter) *outMenuPainter = nullptr;
    if (reinterpret_cast<uintptr_t>(app) <= 0x10000) return false;
    __try {
        const char* base = static_cast<const char*>(app);
        void* pg = *reinterpret_cast<void* const*>(base + OFF_APP_CURRENT_PLAYGROUND);
        void* ed = *reinterpret_cast<void* const*>(base + OFF_APP_EDITOR);
        uint32_t menus = *reinterpret_cast<const uint32_t*>(base + OFF_APP_ACTIVE_MENUS_COUNT);
        void* menuPainter = nullptr;
        void* menuMgr = *reinterpret_cast<void* const*>(base + OFF_APP_MENUS);
        if (reinterpret_cast<uintptr_t>(menuMgr) > 0x10000) {
            void* mp = *reinterpret_cast<void* const*>(
                static_cast<const char*>(menuMgr) + OFF_MENUS_PAINTER);
            if (reinterpret_cast<uintptr_t>(mp) > 0x10000) {
                menuPainter = mp;
            }
        }
        if (outPlayground) *outPlayground = pg;
        if (outEditor) *outEditor = ed;
        if (outActiveMenus) *outActiveMenus = menus;
        if (outMenuPainter) *outMenuPainter = menuPainter;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeClassifyEditor(void* editor, uintptr_t exeBase, uintptr_t exeSize,
                        int* outKind, char* outClassName, size_t cap) {
    if (outKind) *outKind = EDITOR_NONE;
    if (outClassName && cap > 0) outClassName[0] = '\0';
    if (reinterpret_cast<uintptr_t>(editor) <= 0x10000 || exeBase == 0 || exeSize == 0) {
        return false;
    }
    const uintptr_t exeEnd = exeBase + exeSize;
    __try {
        void** vt = *reinterpret_cast<void***>(editor);
        uintptr_t vtAddr = reinterpret_cast<uintptr_t>(vt);
        if (vtAddr < exeBase || vtAddr + 24 > exeEnd) {
            return false;
        }
        uintptr_t fnAddr = reinterpret_cast<uintptr_t>(vt[2]);
        if (fnAddr < exeBase || fnAddr + 8 > exeEnd) {
            return false;
        }
        const uint8_t* code = reinterpret_cast<const uint8_t*>(fnAddr);
        if (code[0] == 0xE9) {
            int32_t jdisp = 0;
            std::memcpy(&jdisp, code + 1, sizeof(jdisp));
            fnAddr = static_cast<uintptr_t>(static_cast<intptr_t>(fnAddr + 5) + static_cast<intptr_t>(jdisp));
            if (fnAddr < exeBase || fnAddr + 8 > exeEnd) {
                return false;
            }
            code = reinterpret_cast<const uint8_t*>(fnAddr);
        }
        if (code[0] != 0x48 || code[1] != 0x8D || code[2] != 0x05 || code[7] != 0xC3) {
            return false;
        }
        int32_t disp = 0;
        std::memcpy(&disp, code + 3, sizeof(disp));
        const uintptr_t ciAddr = static_cast<uintptr_t>(static_cast<intptr_t>(fnAddr + 7) + static_cast<intptr_t>(disp));
        if (ciAddr < exeBase || ciAddr + sizeof(CMwClassInfoRaw) > exeEnd) {
            return false;
        }
        const CMwClassInfoRaw* ci = reinterpret_cast<const CMwClassInfoRaw*>(ciAddr);

        const char* leafName = ci->className;
        if (leafName && outClassName && cap > 1 &&
            reinterpret_cast<uintptr_t>(leafName) >= exeBase &&
            reinterpret_cast<uintptr_t>(leafName) < exeEnd) {
            size_t i = 0;
            for (; i + 1 < cap; ++i) {
                unsigned char ch = static_cast<unsigned char>(leafName[i]);
                if (ch == '\0') break;
                if (ch < 0x20 || ch > 0x7E) {
                    i = 0;
                    break;
                }
                outClassName[i] = static_cast<char>(ch);
            }
            outClassName[i] = '\0';
        }

        int kind = EDITOR_OTHER;
        const CMwClassInfoRaw* cur = ci;
        for (int hop = 0; hop < 16 && cur != nullptr; ++hop) {
            uintptr_t curAddr = reinterpret_cast<uintptr_t>(cur);
            if (curAddr < exeBase || curAddr + sizeof(CMwClassInfoRaw) > exeEnd) {
                break;
            }
            const uint32_t cid = cur->classId;
            if (cid == CLSID_CGameCtnPainter) {
                kind = EDITOR_PAINTER;
                break;
            }
            if (cid == CLSID_CGameEditorMesh) {
                kind = EDITOR_MESH;
                break;
            }
            if (cid == CLSID_CGameCtnEditorCommon) {
                kind = EDITOR_MAP;
                break;
            }
            if (cid == CLSID_CGameEditorItem || cid == CLSID_CGameEditorVehicle) {
                kind = EDITOR_ITEM_VEHICLE;
                break;
            }
            if (cid == CLSID_CGameCtnMediaTracker) {
                kind = EDITOR_MEDIATRACKER;
                break;
            }
            cur = cur->parent;
        }
        if (outKind) *outKind = kind;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadPainterCam(void* painter, void** outCam) {
    if (outCam) *outCam = nullptr;
    if (reinterpret_cast<uintptr_t>(painter) <= 0x10000) return false;
    __try {
        void* v1 = *reinterpret_cast<void* const*>(static_cast<const char*>(painter) + OFF_PAINTER_VIEW_CONT);
        if (reinterpret_cast<uintptr_t>(v1) <= 0x10000) return false;
        void* v2 = *reinterpret_cast<void* const*>(static_cast<const char*>(v1) + 0xF0);
        if (reinterpret_cast<uintptr_t>(v2) <= 0x10000) return false;
        void* cam = *reinterpret_cast<void* const*>(static_cast<const char*>(v2) + 0x48);
        if (reinterpret_cast<uintptr_t>(cam) <= 0x10000) return false;
        if (outCam) *outCam = cam;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadPickerHit(void* picker, uint32_t* outHasHit, float outHitW[3]) {
    if (outHasHit) *outHasHit = 0;
    if (reinterpret_cast<uintptr_t>(picker) <= 0x10000) return false;
    __try {
        const char* base = static_cast<const char*>(picker);
        uint32_t h = *reinterpret_cast<const uint32_t*>(base + OFF_PICKER_HAS_HIT);
        const float* p = reinterpret_cast<const float*>(base + OFF_PICKER_HIT_WORLD);
        if (outHasHit) *outHasHit = h;
        if (outHitW) {
            outHitW[0] = p[0];
            outHitW[1] = p[1];
            outHitW[2] = p[2];
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadPainterLiveState(void* painter, int* outMode, uint32_t* outSym, uint32_t* outEye) {
    if (outMode) *outMode = 0;
    if (outSym) *outSym = 0;
    if (outEye) *outEye = 0;
    if (reinterpret_cast<uintptr_t>(painter) <= 0x10000) return false;
    __try {
        const char* base = static_cast<const char*>(painter);
        if (outMode) *outMode = *reinterpret_cast<const int*>(base + OFF_PAINTER_MODE);
        if (outSym)  *outSym  = *reinterpret_cast<const uint32_t*>(base + OFF_PAINTER_SYMMETRY);
        if (outEye)  *outEye  = *reinterpret_cast<const uint32_t*>(base + OFF_PAINTER_EYEDROPPER);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallPainterVoid(PFN_PainterVoid fn, void* painter) {
    if (!fn || reinterpret_cast<uintptr_t>(painter) <= 0x10000) return false;
    __try {
        fn(painter);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallPainterFloat(PFN_PainterFloat fn, void* painter, float val) {
    if (!fn || reinterpret_cast<uintptr_t>(painter) <= 0x10000) return false;
    __try {
        fn(painter, val);
        return true;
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

bool SafeObjectHasClassId(const void* obj, uint32_t targetClsid, uintptr_t exeBase, uintptr_t exeSize) {
    if (reinterpret_cast<uintptr_t>(obj) <= 0x10000 || exeBase == 0 || exeSize == 0) {
        return false;
    }
    const uintptr_t exeEnd = exeBase + exeSize;
    __try {
        void** vt = *reinterpret_cast<void** const*>(obj);
        uintptr_t vtAddr = reinterpret_cast<uintptr_t>(vt);
        if (vtAddr < exeBase || vtAddr + 24 > exeEnd) {
            return false;
        }
        uintptr_t fnAddr = reinterpret_cast<uintptr_t>(vt[2]);
        if (fnAddr < exeBase || fnAddr + 8 > exeEnd) {
            return false;
        }
        const uint8_t* code = reinterpret_cast<const uint8_t*>(fnAddr);
        if (code[0] == 0xE9) {
            int32_t jdisp = 0;
            std::memcpy(&jdisp, code + 1, sizeof(jdisp));
            fnAddr = static_cast<uintptr_t>(static_cast<intptr_t>(fnAddr + 5) + static_cast<intptr_t>(jdisp));
            if (fnAddr < exeBase || fnAddr + 8 > exeEnd) {
                return false;
            }
            code = reinterpret_cast<const uint8_t*>(fnAddr);
        }
        if (code[0] != 0x48 || code[1] != 0x8D || code[2] != 0x05 || code[7] != 0xC3) {
            return false;
        }
        int32_t disp = 0;
        std::memcpy(&disp, code + 3, sizeof(disp));
        const uintptr_t ciAddr = static_cast<uintptr_t>(static_cast<intptr_t>(fnAddr + 7) + static_cast<intptr_t>(disp));
        const CMwClassInfoRaw* cur = reinterpret_cast<const CMwClassInfoRaw*>(ciAddr);
        for (int hop = 0; hop < 16 && cur != nullptr; ++hop) {
            uintptr_t curAddr = reinterpret_cast<uintptr_t>(cur);
            if (curAddr < exeBase || curAddr + sizeof(CMwClassInfoRaw) > exeEnd) {
                break;
            }
            if (cur->classId == targetClsid) {
                return true;
            }
            cur = cur->parent;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadNodFidRawPtr(const void* nod, void** outFid) {
    if (outFid) *outFid = nullptr;
    if (reinterpret_cast<uintptr_t>(nod) <= 0x10000 || !outFid) return false;
    __try {
        *outFid = *reinterpret_cast<void* const*>(static_cast<const char*>(nod) + OFF_NOD_FID);
        return reinterpret_cast<uintptr_t>(*outFid) > 0x10000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outFid = nullptr;
        return false;
    }
}

bool SafeReadFidWStr(const void* fid, wchar_t* outW, size_t capW) {
    if (!outW || capW == 0) return false;
    outW[0] = L'\0';
    if (reinterpret_cast<uintptr_t>(fid) <= 0x10000) return false;
    __try {
        const char* base = static_cast<const char*>(fid);
        const wchar_t* wName = *reinterpret_cast<const wchar_t* const*>(base + OFF_FID_SHORT_FILENAME);
        uint32_t wLen = *reinterpret_cast<const uint32_t*>(base + OFF_FID_SHORT_LEN);
        if (reinterpret_cast<uintptr_t>(wName) <= 0x10000 || wLen == 0 || wLen > 256) {
            return false;
        }
        size_t n = (std::min)(static_cast<size_t>(wLen), capW - 1);
        for (size_t i = 0; i < n; ++i) {
            wchar_t ch = wName[i];
            if (ch == L'\0') {
                n = i;
                break;
            }
            outW[i] = ch;
        }
        outW[n] = L'\0';
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outW[0] = L'\0';
        return false;
    }
}

bool ExtractCleanCarStem(const wchar_t* rawW, char* outBuf, size_t cap) {
    if (!rawW || !outBuf || cap < 2) return false;
    outBuf[0] = '\0';

    const wchar_t* stemStart = rawW;
    for (const wchar_t* p = rawW; *p != L'\0'; ++p) {
        if (*p == L'\\' || *p == L'/') {
            stemStart = p + 1;
        }
    }

    char ascii[128] = {};
    size_t n = 0;
    for (const wchar_t* p = stemStart; *p != L'\0' && n + 1 < sizeof(ascii); ++p) {
        unsigned int uc = static_cast<unsigned int>(*p);
        if (uc >= 0x20 && uc <= 0x7E) {
            ascii[n++] = static_cast<char>(uc);
        } else {
            ascii[n++] = '_';
        }
    }
    ascii[n] = '\0';
    if (n == 0 || ascii[0] == '<') return false;

    auto stripSuffix = [&](const char* suffix) {
        const size_t sLen = std::strlen(suffix);
        if (n > sLen && _stricmp(ascii + (n - sLen), suffix) == 0) {
            n -= sLen;
            ascii[n] = '\0';
            return true;
        }
        return false;
    };
    if (!stripSuffix(".Vehicle.Gbx")) {
        if (!stripSuffix(".Item.Gbx")) {
            if (!stripSuffix(".Solid2.Gbx")) {
                if (!stripSuffix(".Mesh.Gbx")) {
                    if (!stripSuffix(".Gbx")) {
                        stripSuffix(".zip");
                    }
                }
            }
        }
    }

    char sanitized[64] = {};
    size_t si = 0;
    bool prevUnd = true;
    for (size_t i = 0; i < n && si + 1 < sizeof(sanitized); ++i) {
        unsigned char c = static_cast<unsigned char>(ascii[i]);
        bool ok = (std::isalnum(c) != 0) || c == '-' || c == '.';
        if (ok) {
            sanitized[si++] = static_cast<char>(c);
            prevUnd = false;
        } else if (!prevUnd) {
            sanitized[si++] = '_';
            prevUnd = true;
        }
    }
    while (si > 0 && sanitized[si - 1] == '_') --si;
    sanitized[si] = '\0';
    if (si == 0) return false;

    if (_stricmp(sanitized, "MainBody") == 0 ||
        _stricmp(sanitized, "Body") == 0 ||
        _stricmp(sanitized, "Car") == 0 ||
        _stricmp(sanitized, "Skin") == 0 ||
        _stricmp(sanitized, "Default") == 0 ||
        _stricmp(sanitized, "Unassigned") == 0 ||
        _stricmp(sanitized, "None") == 0 ||
        _stricmp(sanitized, "CarCommon") == 0 ||
        _stricmp(sanitized, "Vehicle") == 0) {
        return false;
    }

    snprintf(outBuf, cap, "%s", sanitized);
    return outBuf[0] != '\0';
}

bool TryReadFidStemAscii(const void* nod, uintptr_t exeBase, uintptr_t exeSize, char* outBuf, size_t cap) {
    if (!outBuf || cap == 0) return false;
    outBuf[0] = '\0';
    void* fid = nullptr;
    if (!SafeReadNodFidRawPtr(nod, &fid)) return false;
    if (!SafeObjectHasClassId(fid, CLSID_CSystemFidFile, exeBase, exeSize)) return false;
    wchar_t wName[160] = {};
    if (!SafeReadFidWStr(fid, wName, sizeof(wName) / sizeof(wName[0]))) return false;
    return ExtractCleanCarStem(wName, outBuf, cap);
}

bool IsOffRoadMaterialId(uint32_t mat) {
    switch (mat) {
        case 2:  // Grass
        case 5:  // Sand
        case 6:  // Dirt
        case 8:  // DirtRoad
        case 12: // Rock
        case 13: // Water
        case 14: // Wood
        case 17: // WetDirtRoad
        case 20: // WetGrass
        case 21: // Snow
        case 33: // Stone
        case 37: // SlidingWood
        case 49: // Forest
        case 50: // Wheat
            return true;
        default:
            return false;
    }
}

bool SafeReadVehicleVisSnapshot(void* camCtrl, RawVehicleVisData* outRaw, void** outVisModel, void** outSolidModel) {
    if (outVisModel) *outVisModel = nullptr;
    if (outSolidModel) *outSolidModel = nullptr;
    if (!camCtrl || !outRaw || !g_fnSceneFindVehicleVis) return false;
    std::memset(outRaw, 0, sizeof(*outRaw));

    __try {
        void* targetInfo = *reinterpret_cast<void* const*>(
            static_cast<const char*>(camCtrl) + OFF_CAMCTRL_TARGET_INFO);
        if (reinterpret_cast<uintptr_t>(targetInfo) <= 0x10000) return false;

        void* scene = *reinterpret_cast<void* const*>(
            static_cast<const char*>(targetInfo) + OFF_TARGET_SCENE);
        if (reinterpret_cast<uintptr_t>(scene) <= 0x10000) return false;

        alignas(16) uint8_t entId[16] = {};
        std::memcpy(entId, static_cast<const char*>(targetInfo) + OFF_TARGET_ENTITY_ID, 16);

        SceneEntityHandle handle{};
        g_fnSceneFindVehicleVis(&handle, scene, entId, CLSID_CSceneVehicleVis);
        if (handle.clsid != CLSID_CSceneVehicleVis || reinterpret_cast<uintptr_t>(handle.ptr) <= 0x10000) {
            return false;
        }

        const char* vis = static_cast<const char*>(handle.ptr);
        const char* st = vis + OFF_VIS_ASYNC_STATE;

        outRaw->speedMs    = *reinterpret_cast<const float*>(st + 0x74);
        outRaw->inputSteer = *reinterpret_cast<const float*>(st + 0x0C);
        outRaw->inputGas   = *reinterpret_cast<const float*>(st + 0x10);
        outRaw->isBraking  = (*reinterpret_cast<const uint32_t*>(st + 0x18)) != 0;
        outRaw->engineRpm  = *reinterpret_cast<const float*>(st + 0x134);
        outRaw->engineGear = *reinterpret_cast<const int32_t*>(st + 0x140);
        uint32_t turboFlag = *reinterpret_cast<const uint32_t*>(st + 0x150);
        float    turboProg = *reinterpret_cast<const float*>(st + 0x154);
        outRaw->isTurbo    = (turboFlag != 0);
        outRaw->turboRatio = outRaw->isTurbo ? (1.0f - turboProg) : 0.0f;
        outRaw->isSliding  = (*reinterpret_cast<const uint32_t*>(st + 0x15C)) != 0;

        int contact = 0;
        int skidding = 0;
        float maxSlip = 0.0f;
        bool offRoad = false;
        for (int wi = 0; wi < 4; ++wi) {
            const size_t wBase = 0x88 + static_cast<size_t>(wi) * 0x24;
            uint16_t mat16   = *reinterpret_cast<const uint16_t*>(st + wBase + 0x10);
            uint32_t wCont   = *reinterpret_cast<const uint32_t*>(st + wBase + 0x14);
            float    slipVal = *reinterpret_cast<const float*>(st + wBase + 0x18);

            const bool onGround = (wCont != 0);
            const float cleanSlip = (onGround && std::isfinite(slipVal) && slipVal > 0.0f) ? slipVal : 0.0f;
            const bool wheelSkid = onGround && (cleanSlip > 0.05f || outRaw->isSliding);
            const bool wheelOffRoad = onGround && IsOffRoadMaterialId(mat16);

            outRaw->wheels[wi].contact    = onGround;
            outRaw->wheels[wi].skidding   = wheelSkid;
            outRaw->wheels[wi].offRoad    = wheelOffRoad;
            outRaw->wheels[wi].materialId = onGround ? static_cast<uint32_t>(mat16) : 0xFFFFu;
            outRaw->wheels[wi].slipCoef   = cleanSlip;

            if (onGround) {
                ++contact;
                if (IsOffRoadMaterialId(mat16)) {
                    offRoad = true;
                }
                if (wheelSkid) {
                    ++skidding;
                }
                if (cleanSlip > maxSlip) {
                    maxSlip = cleanSlip;
                }
            }
        }
        uint32_t chosenMat = 0xFFFFu;
        for (int wi = 0; wi < 4; ++wi) {
            if (!outRaw->wheels[wi].contact) continue;
            const uint32_t m = outRaw->wheels[wi].materialId;
            if (chosenMat == 0xFFFFu) chosenMat = m;
            if (IsOffRoadMaterialId(m) || m == 3u || m == 7u || m == 26u || m == 30u) {
                chosenMat = m;
                break;
            }
        }
        outRaw->wheelsContact     = contact;
        outRaw->wheelsSkidding    = skidding;
        outRaw->maxWheelSlip      = maxSlip;
        outRaw->offRoadSurface    = offRoad;
        outRaw->primarySurfaceMat = chosenMat;

        void* visModel = *reinterpret_cast<void* const*>(vis + OFF_VIS_MODEL);
        if (outVisModel) *outVisModel = visModel;
        if (reinterpret_cast<uintptr_t>(visModel) > 0x10000 && outSolidModel) {
            *outSolidModel = *reinterpret_cast<void* const*>(static_cast<const char*>(visModel) + 0x28);
        }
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

inline bool IsCanonAddr(const void* p) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return (a >= 0x10000ULL && a < 0x00007FFFFFFFFFFFULL);
}

inline bool HasExeVtable(const void* obj, uintptr_t exeBase, uintptr_t exeEnd) {
    if (!IsCanonAddr(obj) || exeBase == 0 || exeEnd <= exeBase) return false;
    const uintptr_t vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(obj));
    return (vt >= exeBase && vt < exeEnd);
}

bool SafeReadRaceHudPtrs(void* app, uintptr_t exeBase, uintptr_t exeSize,
                         void** outPg, void** outRootMap, void** outPlayer,
                         uint32_t* outActiveMenus, uint32_t* outInGameMenuFlags) {
    if (outPg) *outPg = nullptr;
    if (outRootMap) *outRootMap = nullptr;
    if (outPlayer) *outPlayer = nullptr;
    if (outActiveMenus) *outActiveMenus = 0;
    if (outInGameMenuFlags) *outInGameMenuFlags = 0;
    if (!IsCanonAddr(app) || exeBase == 0 || exeSize == 0) return false;
    const uintptr_t exeEnd = exeBase + exeSize;

    __try {
        const char* appB = static_cast<const char*>(app);
        uint32_t activeMenus = *reinterpret_cast<const uint32_t*>(appB + OFF_APP_ACTIVE_MENUS_COUNT);
        uint32_t menuFlags = 0;
        void* menuMgr = *reinterpret_cast<void* const*>(appB + OFF_APP_MENUS);
        if (HasExeVtable(menuMgr, exeBase, exeEnd)) {
            const char* mB = static_cast<const char*>(menuMgr);
            if (*reinterpret_cast<const uint32_t*>(mB + OFF_MENUS_INGAME_MENU_DISP) != 0u) {
                menuFlags |= 1u;
            }
            void* layerFb = *reinterpret_cast<void* const*>(mB + OFF_MENUS_DIALOG_LAYER_FB);
            for (size_t slot = 0; slot < 3; ++slot) {
                void* frame = *reinterpret_cast<void* const*>(mB + OFF_MENUS_DIALOG_FRAME_0 + slot * sizeof(void*));
                if (!IsCanonAddr(frame)) continue;
                void* layer = *reinterpret_cast<void* const*>(mB + OFF_MENUS_DIALOG_LAYER_0 + slot * sizeof(void*));
                if (!IsCanonAddr(layer)) layer = layerFb;
                if (IsCanonAddr(layer) &&
                    *reinterpret_cast<const uint32_t*>(static_cast<const char*>(layer) + OFF_UILAYER_VISIBLE) != 0u) {
                    menuFlags |= 2u;
                    break;
                }
            }
            void* classicDlg = *reinterpret_cast<void* const*>(mB + OFF_MENUS_CLASSIC_DIALOG);
            if (IsCanonAddr(classicDlg)) {
                const char* dB = static_cast<const char*>(classicDlg);
                void* dLayer = *reinterpret_cast<void* const*>(dB + OFF_CLASSIC_DLG_LAYER);
                const bool layerVis = IsCanonAddr(dLayer) &&
                    (*reinterpret_cast<const uint32_t*>(static_cast<const char*>(dLayer) + OFF_UILAYER_VISIBLE) != 0u);
                const bool dlgActive = (*reinterpret_cast<const uint32_t*>(dB + OFF_CLASSIC_DLG_ACTIVE) != 0u);
                if (layerVis || dlgActive) {
                    menuFlags |= 4u;
                }
            }
        }
        void* rootMap = *reinterpret_cast<void* const*>(appB + OFF_APP_ROOT_MAP);
        void* pg = *reinterpret_cast<void* const*>(appB + OFF_APP_CURRENT_PLAYGROUND);
        if (!HasExeVtable(pg, exeBase, exeEnd)) return false;

        void* player = nullptr;
        const char* pgB = static_cast<const char*>(pg);
        void* const* termsPtr = *reinterpret_cast<void* const* const*>(pgB + OFF_PG_TERMINALS_PTR);
        uint32_t termsCnt = *reinterpret_cast<const uint32_t*>(pgB + OFF_PG_TERMINALS_CNT);
        if (IsCanonAddr(termsPtr) && termsCnt >= 1 && termsCnt < 64) {
            void* term = termsPtr[0];
            if (HasExeVtable(term, exeBase, exeEnd)) {
                const char* termB = static_cast<const char*>(term);
                void* ctrlP = *reinterpret_cast<void* const*>(termB + OFF_TERM_CTRL_PLAYER);
                void* guiP  = *reinterpret_cast<void* const*>(termB + OFF_TERM_GUI_PLAYER);
                if (IsCanonAddr(ctrlP)) player = ctrlP;
                else if (IsCanonAddr(guiP)) player = guiP;
            }
        }

        if (outActiveMenus) *outActiveMenus = activeMenus;
        if (outInGameMenuFlags) *outInGameMenuFlags = menuFlags;
        if (outRootMap) *outRootMap = rootMap;
        if (outPg) *outPg = pg;
        if (outPlayer) *outPlayer = player;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadRaceResultCp(void* rrObj, uintptr_t exeBase, uintptr_t exeEnd,
                          uint32_t cpIndex, int32_t* outTotalTime, int32_t* outCpTime) {
    if (outTotalTime) *outTotalTime = -1;
    if (outCpTime) *outCpTime = -1;
    if (!HasExeVtable(rrObj, exeBase, exeEnd)) return false;
    void* inner = *reinterpret_cast<void* const*>(static_cast<const char*>(rrObj) + OFF_RR_INNER);
    if (!IsCanonAddr(inner)) return false;
    const char* rB = static_cast<const char*>(inner);
    int32_t t = *reinterpret_cast<const int32_t*>(rB + OFF_RR_TIME);
    if (t > 0 && t < 86400000 && outTotalTime) {
        *outTotalTime = t;
    }
    const int32_t* cpArr = *reinterpret_cast<const int32_t* const*>(rB + OFF_RR_CP_PTR);
    uint32_t cpCnt = *reinterpret_cast<const uint32_t*>(rB + OFF_RR_CP_CNT);
    if (cpIndex < cpCnt && cpCnt < 1024u && IsCanonAddr(cpArr)) {
        int32_t v = cpArr[cpIndex];
        if (v > 0 && v < 86400000 && outCpTime) {
            *outCpTime = v;
        }
    }
    return true;
}

bool SafeReadRaceHudSnapshot(void* pg, void* rootMap, void* tmPlayer,
                             uint32_t activeMenus, uint32_t inGameMenuFlags,
                             uintptr_t exeBase, uintptr_t exeSize,
                             void*& ioCachedCpMap, uint32_t& ioCachedCpBlocksCnt, int32_t& ioCachedCpCount,
                             RaceHudData* out) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));
    out->curLap = 1;
    out->totalLaps = 1;
    out->lastCpTimeMs = -1;
    out->bestRaceTimeMs = -1;
    out->prevRaceTimeMs = -1;
    out->authorTimeMs = -1;
    out->goldTimeMs = -1;
    out->silverTimeMs = -1;
    out->bronzeTimeMs = -1;

    if (!IsCanonAddr(pg) || exeBase == 0 || exeSize == 0) return false;
    const uintptr_t exeEnd = exeBase + exeSize;

    __try {
        const char* pgB = static_cast<const char*>(pg);
        out->arenaNowMs = *reinterpret_cast<const int32_t*>(exeBase + RVA_ArenaNow);

        uint32_t playersCnt = *reinterpret_cast<const uint32_t*>(pgB + OFF_PG_PLAYERS_CNT);
        out->playerCount = (playersCnt <= 256u) ? static_cast<int32_t>(playersCnt) : 0;
        out->inGameMenuFlags = inGameMenuFlags;

        // 1) Active local UIConfig (matches CGamePlayground::GetActiveUIConfig at 0x140A47370)
        bool hasUiConfig = false;
        uint32_t uiCnt = *reinterpret_cast<const uint32_t*>(pgB + OFF_PG_UICONFIGS_CNT);
        void* const* uiArr = *reinterpret_cast<void* const* const*>(pgB + OFF_PG_UICONFIGS_PTR);
        void* uiDef = *reinterpret_cast<void* const*>(pgB + OFF_PG_UICONFIG_DEF);
        void* uiCfg = nullptr;
        if (uiCnt >= 1u && IsCanonAddr(uiArr) && HasExeVtable(uiArr[0], exeBase, exeEnd)) {
            uiCfg = uiArr[0];
        } else if (HasExeVtable(uiDef, exeBase, exeEnd)) {
            uiCfg = uiDef;
        }
        if (HasExeVtable(uiCfg, exeBase, exeEnd)) {
            const char* uiB = static_cast<const char*>(uiCfg);
            out->uiSequence = *reinterpret_cast<const int32_t*>(uiB + OFF_UICFG_SEQUENCE);
            out->scoreTableVis = *reinterpret_cast<const int32_t*>(uiB + OFF_UICFG_SCORETABLE_VIS);
            hasUiConfig = true;
        }

        // 2) RootMap metadata, medals, and cached checkpoint block count
        if (HasExeVtable(rootMap, exeBase, exeEnd)) {
            const char* mapB = static_cast<const char*>(rootMap);
            out->isLapRace = (*reinterpret_cast<const uint32_t*>(mapB + OFF_MAP_IS_LAP)) != 0;
            int32_t nbLaps = *reinterpret_cast<const int32_t*>(mapB + OFF_MAP_NB_LAPS);
            out->totalLaps = out->isLapRace ? ((nbLaps >= 1 && nbLaps <= 999) ? nbLaps : 1) : 1;

            void* cparams = *reinterpret_cast<void* const*>(mapB + OFF_MAP_CHALLENGE_PARAMS);
            if (HasExeVtable(cparams, exeBase, exeEnd)) {
                const char* cpB = static_cast<const char*>(cparams);
                out->bronzeTimeMs = *reinterpret_cast<const int32_t*>(cpB + OFF_CPARAMS_BRONZE);
                out->silverTimeMs = *reinterpret_cast<const int32_t*>(cpB + OFF_CPARAMS_SILVER);
                out->goldTimeMs   = *reinterpret_cast<const int32_t*>(cpB + OFF_CPARAMS_GOLD);
                out->authorTimeMs = *reinterpret_cast<const int32_t*>(cpB + OFF_CPARAMS_AUTHOR);
            }

            void* const* blocksPtr = *reinterpret_cast<void* const* const*>(mapB + OFF_MAP_BLOCKS_PTR);
            uint32_t blocksCnt = *reinterpret_cast<const uint32_t*>(mapB + OFF_MAP_BLOCKS_CNT);
            if (rootMap != ioCachedCpMap || blocksCnt != ioCachedCpBlocksCnt) {
                int32_t cpCount = 0;
                if (IsCanonAddr(blocksPtr) && blocksCnt > 0u) {
                    const uint32_t safeCnt = (blocksCnt < 20000u) ? blocksCnt : 20000u;
                    for (uint32_t i = 0; i < safeCnt; ++i) {
                        void* blk = blocksPtr[i];
                        if (!IsCanonAddr(blk)) continue;
                        void* bInfo = *reinterpret_cast<void* const*>(static_cast<const char*>(blk) + OFF_BLOCK_INFO);
                        if (!IsCanonAddr(bInfo)) continue;
                        if (*reinterpret_cast<const uint32_t*>(static_cast<const char*>(bInfo) + OFF_BLOCKINFO_WAYPOINT_TYPE) == 2u) {
                            ++cpCount;
                        }
                    }
                }
                ioCachedCpMap = rootMap;
                ioCachedCpBlocksCnt = blocksCnt;
                ioCachedCpCount = cpCount;
            }
            out->totalCheckpoints = ioCachedCpCount;
        }

        // 4) Live CTrackManiaPlayer race state, timers, checkpoints & splits
        if (IsCanonAddr(tmPlayer)) {
            const char* plB = static_cast<const char*>(tmPlayer);
            out->raceState = *reinterpret_cast<const int32_t*>(plB + OFF_PL_RACE_STATE);
            out->raceStartTimeMs = *reinterpret_cast<const int32_t*>(plB + OFF_PL_RACE_START);
            out->lapStartTimeMs = *reinterpret_cast<const int32_t*>(plB + OFF_PL_LAP_START);
            int32_t rk = *reinterpret_cast<const int32_t*>(plB + OFF_PL_RANK);
            out->rank = (rk >= 1 && rk <= 256) ? rk : 0;
            int32_t resp = *reinterpret_cast<const int32_t*>(plB + OFF_PL_RESPAWNS);
            out->nbRespawns = (resp >= 0 && resp < 10000) ? resp : 0;
            uint16_t nbLapsDone = *reinterpret_cast<const uint16_t*>(plB + OFF_PL_CUR_NB_LAPS);
            out->curLap = out->isLapRace ? (static_cast<int32_t>(nbLapsDone) + 1) : 1;

            if (out->raceStartTimeMs >= 0 && out->arenaNowMs > 0) {
                int32_t dtRace = out->arenaNowMs - out->raceStartTimeMs;
                if (dtRace >= -60000 && dtRace < 86400000) {
                    out->curRaceTimeMs = dtRace;
                }
            }
            if (out->lapStartTimeMs >= 0 && out->arenaNowMs > 0) {
                int32_t dtLap = out->arenaNowMs - out->lapStartTimeMs;
                if (dtLap >= -60000 && dtLap < 86400000) {
                    out->curLapTimeMs = dtLap;
                }
            } else {
                out->curLapTimeMs = out->curRaceTimeMs;
            }

            const int32_t* cpRacePtr = *reinterpret_cast<const int32_t* const*>(plB + OFF_PL_CP_RACE_PTR);
            uint32_t cpRaceCnt = *reinterpret_cast<const uint32_t*>(plB + OFF_PL_CP_RACE_CNT);
            if (cpRaceCnt > 1024u) cpRaceCnt = 0;

            uint32_t cpLapCnt = *reinterpret_cast<const uint32_t*>(plB + OFF_PL_CP_LAP_CNT);
            if (cpLapCnt > 1024u) cpLapCnt = 0;

            out->curCpIndex = (out->isLapRace && cpLapCnt <= cpRaceCnt)
                ? static_cast<int32_t>(cpLapCnt)
                : static_cast<int32_t>(cpRaceCnt);

            if (cpRaceCnt > 0u && IsCanonAddr(cpRacePtr)) {
                int32_t lastCp = cpRacePtr[cpRaceCnt - 1u];
                if (lastCp >= 0 && lastCp < 86400000) {
                    out->lastCpTimeMs = lastCp;
                }
            }

            // Score / PB / Split Reference
            void* innerA = *reinterpret_cast<void* const*>(plB + OFF_PL_INNER_A);
            if (IsCanonAddr(innerA)) {
                void* score = *reinterpret_cast<void* const*>(static_cast<const char*>(innerA) + OFF_PL_INNER_SCORE);
                if (IsCanonAddr(score) && *reinterpret_cast<const uint32_t*>(static_cast<const char*>(score) + OFF_SCORE_VALID) != 0) {
                    const char* scB = static_cast<const char*>(score);
                    int32_t bestT = *reinterpret_cast<const int32_t*>(scB + OFF_SCORE_BEST_TIME);
                    int32_t lastT = *reinterpret_cast<const int32_t*>(scB + OFF_SCORE_LAST_RACE_TIME);
                    int32_t lapsNbCp = *reinterpret_cast<const int32_t*>(scB + OFF_SCORE_LAPS_NB_CP);
                    if (out->totalCheckpoints <= 0 && lapsNbCp > 0 && lapsNbCp < 512) {
                        out->totalCheckpoints = lapsNbCp;
                    }

                    void* bestRaceObj = *reinterpret_cast<void* const*>(scB + OFF_SCORE_BEST_RACE);
                    void* prevRaceObj = *reinterpret_cast<void* const*>(scB + OFF_SCORE_PREV_RACE);

                    int32_t bestRefTime = -1;
                    int32_t bestCpRef = -1;
                    if (cpRaceCnt > 0u) {
                        SafeReadRaceResultCp(bestRaceObj, exeBase, exeEnd, cpRaceCnt - 1u, &bestRefTime, &bestCpRef);
                    } else {
                        SafeReadRaceResultCp(bestRaceObj, exeBase, exeEnd, 0u, &bestRefTime, nullptr);
                    }
                    out->bestRaceTimeMs = (bestRefTime > 0) ? bestRefTime : ((bestT > 0 && bestT < 86400000) ? bestT : -1);

                    int32_t prevRefTime = -1;
                    int32_t prevCpRef = -1;
                    if (cpRaceCnt > 0u) {
                        SafeReadRaceResultCp(prevRaceObj, exeBase, exeEnd, cpRaceCnt - 1u, &prevRefTime, &prevCpRef);
                    } else {
                        SafeReadRaceResultCp(prevRaceObj, exeBase, exeEnd, 0u, &prevRefTime, nullptr);
                    }
                    out->prevRaceTimeMs = (prevRefTime > 0) ? prevRefTime : ((lastT > 0 && lastT < 86400000) ? lastT : -1);

                    if (out->lastCpTimeMs >= 0) {
                        int32_t refCp = (bestCpRef > 0) ? bestCpRef : prevCpRef;
                        if (refCp > 0) {
                            out->hasSplitDelta = true;
                            out->lastCpDeltaMs = out->lastCpTimeMs - refCp;
                        }
                    }
                }
            }
        }

        const bool hasPlayer = IsCanonAddr(tmPlayer);
        out->valid = hasUiConfig || hasPlayer;
        const bool uiSeqPlaying = !hasUiConfig || (out->uiSequence == 0 || out->uiSequence == 1);
        const bool scoreNotForced = !hasUiConfig || (out->scoreTableVis != 4);
        const bool raceActive = !hasPlayer || (out->raceState == 0 || out->raceState == 1);
        out->isCleanRacing = out->valid &&
            (activeMenus == 0u) &&
            (inGameMenuFlags == 0u) &&
            uiSeqPlaying &&
            scoreNotForced &&
            raceActive;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        std::memset(out, 0, sizeof(*out));
        out->curLap = 1;
        out->totalLaps = 1;
        out->lastCpTimeMs = -1;
        out->bestRaceTimeMs = -1;
        out->prevRaceTimeMs = -1;
        out->authorTimeMs = -1;
        out->goldTimeMs = -1;
        out->silverTimeMs = -1;
        out->bronzeTimeMs = -1;
        return false;
    }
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

std::mutex g_editorCamMutex;
bool       g_hasEditorCamFrame = false;
Vec3       g_lastEdCamLeft{ 1.0f, 0.0f, 0.0f };
Vec3       g_lastEdCamFwd{ 0.0f, 0.0f, 1.0f };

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
    bool isEditorOverride;
    float editorScale;
    Vec3 recenterPos;
    float recenterYaw;
    bool hasSavedOrigPickRay;
    float origPickNdcX;
    float origPickNdcY;
    float origPickTanX;
    float origPickTanY;
    bool hasEditorWorldPick;
    Vec3 edOrigInOrig;
    Vec3 edDirInOrig;
    Vec3 edCtrlPosW;
    Vec3 edCtrlDirW;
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
    if (e.hasSavedOrigPickRay) {
        RestoreCamPickerOrigRay(e.cam, e.origPickNdcX, e.origPickNdcY, e.origPickTanX, e.origPickTanY);
        if (e.isMenuOverride && !g_loggedCamPickerRestore.exchange(true, std::memory_order_relaxed)) {
            LOG("Restoring menu camPicker to origLoc ray on EndCamRender/Overlay boundaries");
        }
    } else if (e.isEditorOverride && e.hasEditorWorldPick) {
        void* camPicker = nullptr;
        if (SafeReadPtr(static_cast<const char*>(e.cam) + OFF_CAM_PICKER, &camPicker) && camPicker) {
            char* camPickerBase = static_cast<char*>(camPicker);
            SafeWriteFloat2(camPickerBase + OFF_PICKER_NDC,    0.0f, 0.0f);
            SafeWriteFloat3(camPickerBase + OFF_PICKER_ORIGIN, e.edOrigInOrig.x, e.edOrigInOrig.y, e.edOrigInOrig.z);
            SafeWriteFloat3(camPickerBase + OFF_PICKER_DIR,    e.edDirInOrig.x,  e.edDirInOrig.y,  e.edDirInOrig.z);
        }
    }
}

bool ComputeEditorCtrlWorldFrame(const CamOverrideEntry& entry,
                                 Vec3& outCtrlPosW, Vec3& outCtrlDirW, GmIso4& outCtrlLoc) {
    XrPosef aimPoseXR{};
    if (!OpenXRManager::Get().GetEditorWorldPickRay(aimPoseXR)) {
        return false;
    }

    Quat unyaw{ 0.0f, std::sin(-0.5f * entry.recenterYaw), 0.0f, std::cos(-0.5f * entry.recenterYaw) };
    Quat aimQ = NormalizeQuat({
        aimPoseXR.orientation.x, aimPoseXR.orientation.y,
        aimPoseXR.orientation.z, aimPoseXR.orientation.w
    });

    Vec3 relOrigXR = RotateVec(unyaw, {
        aimPoseXR.position.x - entry.recenterPos.x,
        aimPoseXR.position.y - entry.recenterPos.y,
        aimPoseXR.position.z - entry.recenterPos.z
    });
    Vec3 aimFwdXR  = RotateVec(aimQ, { 0.0f,  0.0f, -1.0f });
    Vec3 aimLeftXR = RotateVec(aimQ, { -1.0f, 0.0f,  0.0f });
    Vec3 aimUpXR   = RotateVec(aimQ, { 0.0f,  1.0f,  0.0f });

    Vec3 relFwdXR  = RotateVec(unyaw, aimFwdXR);
    Vec3 relLeftXR = RotateVec(unyaw, aimLeftXR);
    Vec3 relUpXR   = RotateVec(unyaw, aimUpXR);

    // OpenXR (+X Right, +Y Up, -Z Fwd) -> GameBox (+X Left, +Y Up, +Z Fwd)
    Vec3 pTM    = Vec3{ -relOrigXR.x, relOrigXR.y, -relOrigXR.z } * entry.editorScale;
    Vec3 fwdTM  = { -relFwdXR.x,  relFwdXR.y,  -relFwdXR.z };
    Vec3 leftTM = { -relLeftXR.x, relLeftXR.y, -relLeftXR.z };
    Vec3 upTM   = { -relUpXR.x,   relUpXR.y,   -relUpXR.z };

    auto toWorld = [&](const Vec3& vTM) -> Vec3 {
        return (entry.anchorLeft * vTM.x) + (entry.anchorUp * vTM.y) + (entry.anchorDir * vTM.z);
    };

    outCtrlPosW    = entry.anchorPos + toWorld(pTM);
    outCtrlDirW    = Normalize(toWorld(fwdTM),  entry.vrDir);
    Vec3 ctrlLeftW = Normalize(toWorld(leftTM), entry.vrLeft);
    Vec3 ctrlUpW   = Normalize(Cross(outCtrlDirW, ctrlLeftW), entry.vrUp);
    ctrlLeftW      = Normalize(Cross(ctrlUpW, outCtrlDirW), ctrlLeftW);

    // Store backed-up controller camera pose for Car Painter (0xA201B0) and direct tip/dir for Mesh Modeler (0xB502C0)
    Vec3 camPosW = outCtrlPosW - (outCtrlDirW * (0.05f * std::max(entry.editorScale, 0.05f)));
    outCtrlLoc.xx = ctrlLeftW.x; outCtrlLoc.xy = ctrlUpW.x; outCtrlLoc.xz = outCtrlDirW.x;
    outCtrlLoc.yx = ctrlLeftW.y; outCtrlLoc.yy = ctrlUpW.y; outCtrlLoc.yz = outCtrlDirW.y;
    outCtrlLoc.zx = ctrlLeftW.z; outCtrlLoc.zy = ctrlUpW.z; outCtrlLoc.zz = outCtrlDirW.z;
    outCtrlLoc.tx = camPosW.x;   outCtrlLoc.ty = camPosW.y;   outCtrlLoc.tz = camPosW.z;

    {
        std::lock_guard<std::mutex> lock(g_editorCtrlMutex);
        g_editorCtrlLoc = outCtrlLoc;
        g_editorCtrlPosW[0] = outCtrlPosW.x;
        g_editorCtrlPosW[1] = outCtrlPosW.y;
        g_editorCtrlPosW[2] = outCtrlPosW.z;
        g_hasEditorCtrlLoc = true;
        g_editorCtrlLocMs = GetTickCount64();
    }
    return true;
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

void CaptureVehicleTelemetryFromCamCtrl(void* camCtrl, const GmIso4& loc) {
    RawVehicleVisData raw{};
    void* visModel = nullptr;
    void* solidModel = nullptr;
    if (!SafeReadVehicleVisSnapshot(camCtrl, &raw, &visModel, &solidModel)) {
        return;
    }

    char modelStem[64] = {};
    const uintptr_t exeBase = g_exeBase.load(std::memory_order_relaxed);
    const uintptr_t exeSize = g_exeSize.load(std::memory_order_relaxed);
    if (!TryReadFidStemAscii(visModel, exeBase, exeSize, modelStem, sizeof(modelStem)) && solidModel) {
        TryReadFidStemAscii(solidModel, exeBase, exeSize, modelStem, sizeof(modelStem));
    }

    const ULONGLONG nowMs = GetTickCount64();
    LARGE_INTEGER nowQpc{}, freqQpc{};
    QueryPerformanceCounter(&nowQpc);
    QueryPerformanceFrequency(&freqQpc);

    float spd = std::isfinite(raw.speedMs) ? raw.speedMs : 0.0f;
    if (std::fabs(spd) < 0.01f) spd = 0.0f;
    const int dispKmh = static_cast<int>(std::lround(std::fabs(spd) * 3.6f));
    const int gear = std::clamp(static_cast<int>(raw.engineGear), 0, 8);
    const float rpm = std::isfinite(raw.engineRpm) ? std::clamp(raw.engineRpm, 0.0f, 25000.0f) : 0.0f;
    const float steer = std::isfinite(raw.inputSteer) ? std::clamp(raw.inputSteer, -1.0f, 1.0f) : 0.0f;
    const float gas = std::isfinite(raw.inputGas) ? std::clamp(raw.inputGas, 0.0f, 1.0f) : 0.0f;
    const float turboRatio = std::isfinite(raw.turboRatio) ? std::clamp(raw.turboRatio, 0.0f, 1.0f) : 0.0f;
    const float maxSlip = std::isfinite(raw.maxWheelSlip) ? std::clamp(raw.maxWheelSlip, 0.0f, 5.0f) : 0.0f;

    float cfgGForceStr = 0.0f;
    float cfgLookApexStr = 0.0f;
    {
        std::lock_guard<std::mutex> cfgLock(GetVRConfigMutex());
        const VRConfig& expCfg = GetVRConfig();
        cfgGForceStr = expCfg.gForceHeadStrength;
        cfgLookApexStr = expCfg.lookToApexStrength;
    }

    bool logNewModel = false;
    {
        std::lock_guard<std::mutex> lock(g_telemetryMutex);

        const Vec3 carLeftW = Normalize({ loc.xx, loc.yx, loc.zx }, { 1.0f, 0.0f, 0.0f });
        const Vec3 carUpW   = Normalize({ loc.xy, loc.yy, loc.zy }, { 0.0f, 1.0f, 0.0f });
        const Vec3 carDirW  = Normalize({ loc.xz, loc.yz, loc.zz }, { 0.0f, 0.0f, 1.0f });

        float angVel = g_vehicleTelemetry.carAngVelMag;
        float impactG = 0.0f;
        if (g_hasPrevDerivChassis && freqQpc.QuadPart > 0) {
            double dt = static_cast<double>(nowQpc.QuadPart - g_prevDerivQpc.QuadPart) / static_cast<double>(freqQpc.QuadPart);
            if (dt >= 0.005) {
                double effDt = (std::min)(dt, 0.10);
                // trace(R_prev^T * R_cur)
                float dotX = g_prevDerivChassis.xx * loc.xx + g_prevDerivChassis.yx * loc.yx + g_prevDerivChassis.zx * loc.zx;
                float dotY = g_prevDerivChassis.xy * loc.xy + g_prevDerivChassis.yy * loc.yy + g_prevDerivChassis.zy * loc.zy;
                float dotZ = g_prevDerivChassis.xz * loc.xz + g_prevDerivChassis.yz * loc.yz + g_prevDerivChassis.zz * loc.zz;
                float cosAngle = std::clamp(0.5f * (dotX + dotY + dotZ - 1.0f), -1.0f, 1.0f);
                float dAngle = std::acos(cosAngle);
                angVel = static_cast<float>(dAngle / effDt);
                if (!std::isfinite(angVel)) angVel = 0.0f;

                float decel = static_cast<float>((std::fabs(g_prevDerivSpeedMs) - std::fabs(spd)) / effDt);
                if (decel > 22.0f && std::fabs(g_prevDerivSpeedMs) > 6.0f) {
                    impactG = std::clamp((decel - 22.0f) / 60.0f, 0.0f, 1.0f);
                }

                // [EXP] Stereo-locked G-Force head motion & Look-to-Apex (computed once per telemetry update)
                const float invDt = static_cast<float>(1.0 / effDt);
                const Vec3 posVel{
                    (loc.tx - g_prevDerivChassis.tx) * invDt,
                    (loc.ty - g_prevDerivChassis.ty) * invDt,
                    (loc.tz - g_prevDerivChassis.tz) * invDt
                };
                const float velSq = LenSq(posVel);
                const bool velSane = std::isfinite(velSq) && velSq < (420.0f * 420.0f);

                float gLatTarget = 0.0f, gVertTarget = 0.0f, gLonTarget = 0.0f;
                if (velSane && g_hasPrevVelWorld && cfgGForceStr > 0.001f) {
                    const Vec3 dv{
                        posVel.x - g_prevVelWorld.x,
                        posVel.y - g_prevVelWorld.y,
                        posVel.z - g_prevVelWorld.z
                    };
                    if (LenSq(dv) < (45.0f * 45.0f)) {
                        const Vec3 accW{ dv.x * invDt, dv.y * invDt, dv.z * invDt };
                        const float accLat  = std::clamp(Dot(accW, carLeftW), -60.0f, 60.0f);
                        const float accVert = std::clamp(Dot(accW, carUpW),   -60.0f, 60.0f);
                        const float accLon  = std::clamp(Dot(accW, carDirW),  -60.0f, 60.0f);
                        const float gStr = std::clamp(cfgGForceStr, 0.0f, 1.0f);
                        gLatTarget  = std::clamp(-accLat  * 0.0016f * gStr, -0.055f, 0.055f);
                        gVertTarget = std::clamp(-accVert * 0.0012f * gStr, -0.035f, 0.035f);
                        gLonTarget  = std::clamp(-accLon  * 0.0014f * gStr, -0.045f, 0.045f);
                    }
                }
                if (velSane) {
                    g_prevVelWorld = posVel;
                    g_hasPrevVelWorld = true;
                } else {
                    g_hasPrevVelWorld = false;
                }

                float apexTarget = 0.0f;
                if (cfgLookApexStr > 0.001f) {
                    const float dotLeftDir = g_prevDerivChassis.xx * loc.xz +
                                             g_prevDerivChassis.yx * loc.yz +
                                             g_prevDerivChassis.zx * loc.zz;
                    const float turnLeftRate = std::clamp(dotLeftDir * invDt, -5.0f, 5.0f);
                    const float steerLeft = -steer;
                    const float speedKmhAbs = std::fabs(spd) * 3.6f;
                    const float speedFactor = std::clamp((speedKmhAbs - 15.0f) / 110.0f, 0.0f, 1.0f);
                    const float aStr = std::clamp(cfgLookApexStr, 0.0f, 1.0f);
                    apexTarget = std::clamp(
                        (0.45f * turnLeftRate * 0.18f + 0.55f * steerLeft * 0.24f) * speedFactor * aStr,
                        -0.26f, 0.26f);
                }

                const float gAlpha = 1.0f - std::exp(-static_cast<float>(effDt) * 12.0f);
                const float aAlpha = 1.0f - std::exp(-static_cast<float>(effDt) * 9.0f);
                g_smoothGForceLatM  += (gLatTarget  - g_smoothGForceLatM)  * gAlpha;
                g_smoothGForceVertM += (gVertTarget - g_smoothGForceVertM) * gAlpha;
                g_smoothGForceLonM  += (gLonTarget  - g_smoothGForceLonM)  * gAlpha;
                g_smoothLookToApexYaw += (apexTarget - g_smoothLookToApexYaw) * aAlpha;

                g_prevDerivChassis = loc;
                g_prevDerivSpeedMs = spd;
                g_prevDerivQpc = nowQpc;
            }
        } else {
            g_prevDerivChassis = loc;
            g_prevDerivSpeedMs = spd;
            g_prevDerivQpc = nowQpc;
            g_hasPrevDerivChassis = true;
            g_hasPrevVelWorld = false;
        }

        bool landedEdge = (g_prevWheelsContact == 0 && raw.wheelsContact > 0 && std::fabs(spd) > 3.0f);
        bool shiftedEdge = (g_prevEngineGear >= 0 && gear != g_prevEngineGear && std::fabs(spd) > 5.0f &&
                            (raw.wheelsContact > 0 || g_prevWheelsContact > 0));
        g_prevWheelsContact = raw.wheelsContact;
        g_prevEngineGear = gear;

        g_vehicleTelemetry.valid = true;
        g_vehicleTelemetry.speedMs = spd;
        g_vehicleTelemetry.displaySpeedKmh = dispKmh;
        g_vehicleTelemetry.inputSteer = steer;
        g_vehicleTelemetry.inputGas = gas;
        g_vehicleTelemetry.isBraking = raw.isBraking;
        g_vehicleTelemetry.engineRpm = rpm;
        g_vehicleTelemetry.engineGear = gear;
        g_vehicleTelemetry.isTurbo = raw.isTurbo;
        g_vehicleTelemetry.turboRatio = turboRatio;
        g_vehicleTelemetry.isSliding = raw.isSliding;
        g_vehicleTelemetry.wheelsContact = raw.wheelsContact;
        g_vehicleTelemetry.wheelsSkidding = raw.wheelsSkidding;
        g_vehicleTelemetry.maxWheelSlip = maxSlip;
        g_vehicleTelemetry.offRoadSurface = raw.offRoadSurface;
        g_vehicleTelemetry.primarySurfaceMat = raw.primarySurfaceMat;
        for (int wi = 0; wi < 4; ++wi) {
            g_vehicleTelemetry.wheels[wi] = raw.wheels[wi];
        }
        g_vehicleTelemetry.carAngVelMag = angVel;
        g_vehicleTelemetry.carImpactG = impactG;
        g_vehicleTelemetry.gForceLatM = g_smoothGForceLatM;
        g_vehicleTelemetry.gForceVertM = g_smoothGForceVertM;
        g_vehicleTelemetry.gForceLonM = g_smoothGForceLonM;
        g_vehicleTelemetry.lookToApexYawRad = g_smoothLookToApexYaw;
        g_vehicleTelemetry.justLanded = landedEdge;
        g_vehicleTelemetry.justShiftedGear = shiftedEdge;
        if (landedEdge) {
            g_vehicleTelemetry.lastLandMs = nowMs;
        }
        if (shiftedEdge) {
            g_vehicleTelemetry.lastShiftMs = nowMs;
        }
        if (impactG > 0.05f) {
            g_vehicleTelemetry.lastImpactMs = nowMs;
            g_vehicleTelemetry.lastImpactStrength = impactG;
        }
        snprintf(g_vehicleTelemetry.carModelName, sizeof(g_vehicleTelemetry.carModelName), "%s", modelStem);
        if (modelStem[0] != '\0' && _stricmp(g_lastLoggedCarModel, modelStem) != 0) {
            snprintf(g_lastLoggedCarModel, sizeof(g_lastLoggedCarModel), "%s", modelStem);
            logNewModel = true;
        }
        g_vehicleTelemetryMs = nowMs;
    }

    if (!g_loggedFirstTelemetry.exchange(true, std::memory_order_relaxed)) {
        LOG("Vehicle telemetry active (speed=%d km/h, rpm=%.0f, gear=%d, wheels=%d, model=%s)",
            dispKmh, rpm, gear, raw.wheelsContact, modelStem[0] ? modelStem : "(default)");
    } else if (logNewModel) {
        LOG("Detected live 3D car model: %s", modelStem);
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

    if (GameHooks::IsInRace()) {
        CaptureVehicleTelemetryFromCamCtrl(camCtrl, loc);
    }

    if (!g_loggedFirstChassis.exchange(true, std::memory_order_relaxed)) {
        LOG("Captured car chassis transform (TargetInfo+0x30): pos=(%.2f, %.2f, %.2f)",
            loc.tx, loc.ty, loc.tz);
    }
}

bool IsEditorTestDriveActive(void* pg, void* ed) {
    if (!pg || !ed) return false;
    return g_lastRaceCamSeq.load(std::memory_order_relaxed) >
           g_lastEditorCamSeq.load(std::memory_order_relaxed);
}

void __fastcall Hooked_VehicleInternalUpdate(void* camCtrl, void* timeCtx) {
    g_lastRaceCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    g_origVehicleInternalUpdate(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRaceUpdate(void* camCtrl, void* timeCtx) {
    g_lastRaceCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    g_origTrackManiaRaceUpdate(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRace2Update(void* camCtrl, void* timeCtx) {
    g_lastRaceCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    g_origTrackManiaRace2Update(camCtrl, timeCtx);
    CaptureCarChassisFromCamCtrl(camCtrl);
    SuppressVehicleHideInVR(camCtrl, nullptr);
}

void __fastcall Hooked_TrackManiaRace3Update(void* camCtrl, void* timeCtx) {
    g_lastRaceCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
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

void UpdateEditorStateFromApp(void* app) {
    void* pg = nullptr;
    void* ed = nullptr;
    uint32_t menus = 0;
    void* menuPainter = nullptr;
    if (!SafeReadEditorHeader(app, &pg, &ed, &menus, &menuPainter)) {
        return;
    }

    const uintptr_t exeBase = g_exeBase.load(std::memory_order_relaxed);
    const uintptr_t exeSize = g_exeSize.load(std::memory_order_relaxed);

    int kind = EDITOR_NONE;
    char clsName[96] = {};
    if (ed != nullptr) {
        if (!SafeClassifyEditor(ed, exeBase, exeSize, &kind, clsName, sizeof(clsName))) {
            kind = EDITOR_OTHER;
        }
    } else if (menuPainter != nullptr) {
        int mpKind = EDITOR_NONE;
        char mpClass[96] = {};
        if (SafeClassifyEditor(menuPainter, exeBase, exeSize, &mpKind, mpClass, sizeof(mpClass)) &&
            mpKind == EDITOR_PAINTER) {
            ed = menuPainter;
            kind = mpKind;
            snprintf(clsName, sizeof(clsName), "%s", mpClass);
        }
    }

    if (ed == nullptr) {
        g_lastEditorCamSeq.store(0, std::memory_order_relaxed);
        g_lastRaceCamSeq.store(0, std::memory_order_relaxed);
    }

    const bool testDrive = IsEditorTestDriveActive(pg, ed);
    const bool inEditor = (ed != nullptr && kind != EDITOR_NONE && !testDrive);

    if (!inEditor || kind != EDITOR_PAINTER) {
        std::lock_guard<std::mutex> ctrlLock(g_editorCtrlMutex);
        g_hasLastPainterProjF = false;
    }

    PainterLiveState livePainter{};
    if (inEditor && kind == EDITOR_PAINTER) {
        int pMode = 0;
        uint32_t symOn = 0, eyeOn = 0;
        if (SafeReadPainterLiveState(ed, &pMode, &symOn, &eyeOn)) {
            livePainter.valid = true;
            livePainter.mode = pMode;
            livePainter.symmetryOn = (symOn != 0);
            livePainter.eyedropperOn = (eyeOn != 0);
        }
    }

    std::lock_guard<std::mutex> lock(g_editorStateMutex);
    uint32_t baselineMenus = 0;
    if (ed == nullptr || kind == EDITOR_NONE) {
        g_editorBaselinePtr = nullptr;
        g_editorBaselineMenus = 0;
        baselineMenus = 0;
    } else {
        if (ed != g_editorBaselinePtr) {
            g_editorBaselinePtr = ed;
            if (kind == EDITOR_MAP) {
                g_editorBaselineMenus = 0;
            } else if (kind == EDITOR_PAINTER) {
                g_editorBaselineMenus = 1;
            } else {
                g_editorBaselineMenus = (std::min)(menus, 1u);
            }
        } else if (kind != EDITOR_PAINTER && menus < g_editorBaselineMenus) {
            g_editorBaselineMenus = menus;
        }
        baselineMenus = g_editorBaselineMenus;
    }
    const bool hasMenus = (ed != nullptr && kind != EDITOR_NONE) ? (menus > baselineMenus) : (menus != 0);

    g_cachedEditorKind.store(inEditor ? kind : EDITOR_NONE, std::memory_order_relaxed);
    g_cachedInEditor.store(inEditor, std::memory_order_relaxed);
    g_cachedHasActiveMenus.store(hasMenus, std::memory_order_relaxed);
    g_painterLiveState = livePainter;
    snprintf(g_cachedEditorClassName, sizeof(g_cachedEditorClassName), "%s", clsName);
    if (inEditor != g_prevLoggedInEditor ||
        kind != g_prevLoggedEditorKind ||
        std::strcmp(clsName, g_prevLoggedEditorClass) != 0 ||
        hasMenus != g_prevLoggedEditorHasMenu) {
        g_prevLoggedInEditor = inEditor;
        g_prevLoggedEditorKind = kind;
        snprintf(g_prevLoggedEditorClass, sizeof(g_prevLoggedEditorClass), "%s", clsName);
        g_prevLoggedEditorHasMenu = hasMenus;
        LOG("Editor state changed: inEditor=%d kind=%d class='%s' activeMenus=%u modal=%d testDrive=%d pg=%p",
            inEditor ? 1 : 0, kind, clsName[0] ? clsName : "(none)", menus, hasMenus ? 1 : 0, testDrive ? 1 : 0, pg);
    }
}

void __fastcall Hooked_EditorOrbitalUpdate(void* camCtrl, void* timeCtx) {
    g_lastEditorCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    g_origEditorOrbitalUpdate(camCtrl, timeCtx);
    if (!camCtrl || !OpenXRManager::Get().IsStereoOverrideActive() || !GameHooks::IsInEditor()) {
        return;
    }

    EditorCameraDelta delta{};
    if (!OpenXRManager::Get().ConsumeEditorCameraDelta(delta) || !delta.hasInput) {
        return;
    }

    char* base = static_cast<char*>(camCtrl);
    float vAngle = 0.0f, hAngle = 0.0f, dist = 0.0f;
    float target[3] = {};
    if (!SafeReadFloat(base + OFF_EDORB_VANGLE, &vAngle) ||
        !SafeReadFloat(base + OFF_EDORB_HANGLE, &hAngle) ||
        !SafeReadFloat(base + OFF_EDORB_DIST, &dist) ||
        !SafeReadFloat3(base + OFF_EDORB_TARGET_X, target)) {
        return;
    }
    if (!std::isfinite(vAngle) || !std::isfinite(hAngle) || !std::isfinite(dist) ||
        !std::isfinite(target[0]) || !std::isfinite(target[1]) || !std::isfinite(target[2])) {
        return;
    }

    const int edKind = GameHooks::GetEditorKind();
    const bool isFineEditor = (edKind == EDITOR_MESH || edKind == EDITOR_ITEM_VEHICLE);

    hAngle += delta.orbitYaw;
    vAngle = std::clamp(vAngle + delta.orbitPitch, -1.52f, 1.52f);
    if (std::isfinite(delta.zoomScale) && delta.zoomScale > 0.05f) {
        dist = std::clamp(dist * delta.zoomScale, isFineEditor ? 0.35f : 2.0f, isFineEditor ? 150.0f : 900.0f);
    }

    if (isFineEditor && delta.resetPan) {
        target[0] = 0.0f;
        target[1] = 0.0f;
        target[2] = 0.0f;
    } else if (std::fabs(delta.panRight) > 1e-5f || std::fabs(delta.panFwd) > 1e-5f || std::fabs(delta.panUp) > 1e-5f) {
        Vec3 camLeft{ 1.0f, 0.0f, 0.0f };
        Vec3 camFwd{ 0.0f, 0.0f, 1.0f };
        bool hasBasis = false;
        {
            std::lock_guard<std::mutex> lock(g_editorCamMutex);
            if (g_hasEditorCamFrame) {
                camLeft = g_lastEdCamLeft;
                camFwd  = g_lastEdCamFwd;
                hasBasis = true;
            }
        }
        Vec3 fwdXZ = Normalize({ camFwd.x, 0.0f, camFwd.z }, { 0.0f, 0.0f, 1.0f });
        Vec3 rightXZ = Normalize({ -camLeft.x, 0.0f, -camLeft.z }, { -1.0f, 0.0f, 0.0f });
        if (!hasBasis) {
            fwdXZ = { -std::sin(hAngle), 0.0f, std::cos(hAngle) };
            Vec3 worldUp{ 0.0f, 1.0f, 0.0f };
            rightXZ = Normalize(Cross(fwdXZ, worldUp), { 1.0f, 0.0f, 0.0f });
        }
        const float span = isFineEditor
            ? std::clamp(dist * 0.55f, 0.25f, 80.0f)
            : std::clamp(dist * 0.65f, 4.0f, 350.0f);
        target[0] += rightXZ.x * (delta.panRight * span) + fwdXZ.x * (delta.panFwd * span);
        target[1] += delta.panUp * span;
        target[2] += rightXZ.z * (delta.panRight * span) + fwdXZ.z * (delta.panFwd * span);
        target[1] = std::clamp(target[1], -50.0f, 600.0f);
    }

    SafeWriteFloat(base + OFF_EDORB_VANGLE, vAngle);
    SafeWriteFloat(base + OFF_EDORB_HANGLE, hAngle);
    SafeWriteFloat(base + OFF_EDORB_DIST, dist);
    SafeWriteFloat3(base + OFF_EDORB_TARGET_X, target[0], target[1], target[2]);
    if (!g_loggedFirstEditorOrbital.exchange(true, std::memory_order_relaxed)) {
        LOG("EditorOrbital VR camera control active (kind=%d, dist=%.2f, h=%.2f, v=%.2f)",
            edKind, dist, hAngle, vAngle);
    }

    if (g_fnEditorOrbitalComputeLoc) {
        g_fnEditorOrbitalComputeLoc(camCtrl, 0);
    }
}

void __fastcall Hooked_Orbital3dUpdate(void* camCtrl, void* timeCtx) {
    g_lastEditorCamSeq.store(g_camTickSeq.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (camCtrl && OpenXRManager::Get().IsStereoOverrideActive() && GameHooks::IsInEditor()) {
        EditorCameraDelta delta{};
        if (OpenXRManager::Get().ConsumeEditorCameraDelta(delta) && delta.hasInput) {
            constexpr float kPi = 3.1415926536f;
            constexpr float kHalfPi = 1.5707963268f;
            char* base = static_cast<char*>(camCtrl);
            float radius = 0.0f, lat = 0.0f, lon = 0.0f;
            if (SafeReadFloat(base + OFF_ORB3D_RADIUS, &radius) &&
                SafeReadFloat(base + OFF_ORB3D_LATITUDE, &lat) &&
                SafeReadFloat(base + OFF_ORB3D_LONGITUDE, &lon) &&
                std::isfinite(radius) && std::isfinite(lat) && std::isfinite(lon) &&
                radius > 0.05f) {
                float radMin = 0.7f, radMax = 40.0f;
                SafeReadFloat(base + OFF_ORB3D_RAD_MIN, &radMin);
                SafeReadFloat(base + OFF_ORB3D_RAD_MAX, &radMax);
                const float effRadMin = (std::isfinite(radMin) && radMin > 0.1f)
                    ? std::clamp(std::min(radMin, 0.70f), 0.45f, 2.0f) : 0.65f;
                const float effRadMax = (std::isfinite(radMax) && radMax > effRadMin && radMax < 500.0f)
                    ? radMax : 40.0f;

                float latMin = -0.15f, latMax = 0.95f;
                SafeReadFloat(base + OFF_ORB3D_LAT_MIN, &latMin);
                SafeReadFloat(base + OFF_ORB3D_LAT_MAX, &latMax);
                if (!std::isfinite(latMin) || !std::isfinite(latMax) || latMax <= latMin) {
                    latMin = -0.15f;
                    latMax = 0.95f;
                }

                // Orbital3d stores Longitude in PI half-turns [-1, 1] and Latitude in PI/2 units
                lon += delta.orbitYaw / kPi;
                lat  = std::clamp(lat + delta.orbitPitch / kHalfPi, latMin, latMax);
                if (std::isfinite(delta.zoomScale) && delta.zoomScale > 0.05f) {
                    radius = std::clamp(radius * delta.zoomScale, effRadMin, effRadMax);
                }
                SafeWriteFloat(base + OFF_ORB3D_RADIUS, radius);
                SafeWriteFloat(base + OFF_ORB3D_LATITUDE, lat);
                SafeWriteFloat(base + OFF_ORB3D_LONGITUDE, lon);
                if (!g_loggedFirstOrbital3d.exchange(true, std::memory_order_relaxed)) {
                    LOG("Orbital3d VR camera control active (r=%.2f, lat=%.2f, lon=%.2f)", radius, lat, lon);
                }

                float pan[3] = {};
                if (SafeReadFloat3(base + OFF_ORB3D_PAN_X, pan) &&
                    std::isfinite(pan[0]) && std::isfinite(pan[1]) && std::isfinite(pan[2])) {
                    if (delta.resetPan) {
                        SafeWriteFloat3(base + OFF_ORB3D_PAN_X, 0.0f, 0.0f, 0.0f);
                    } else if (std::fabs(delta.panRight) > 1e-5f ||
                               std::fabs(delta.panFwd) > 1e-5f ||
                               std::fabs(delta.panUp) > 1e-5f) {
                        Vec3 camLeft{ 1.0f, 0.0f, 0.0f };
                        Vec3 camFwd{ 0.0f, 0.0f, 1.0f };
                        bool hasBasis = false;
                        {
                            std::lock_guard<std::mutex> lock(g_editorCamMutex);
                            if (g_hasEditorCamFrame) {
                                camLeft = g_lastEdCamLeft;
                                camFwd  = g_lastEdCamFwd;
                                hasBasis = true;
                            }
                        }
                        Vec3 fwdXZ = Normalize({ camFwd.x, 0.0f, camFwd.z }, { 0.0f, 0.0f, 1.0f });
                        Vec3 rightXZ = Normalize({ -camLeft.x, 0.0f, -camLeft.z }, { -1.0f, 0.0f, 0.0f });
                        if (!hasBasis) {
                            const float lonRad = lon * kPi;
                            fwdXZ = { -std::sin(lonRad), 0.0f, std::cos(lonRad) };
                            rightXZ = Normalize(Cross(fwdXZ, { 0.0f, 1.0f, 0.0f }), { 1.0f, 0.0f, 0.0f });
                        }
                        const float span = std::clamp(radius * 0.50f, 0.8f, 6.0f);
                        pan[0] = std::clamp(pan[0] + rightXZ.x * (delta.panRight * span) + fwdXZ.x * (delta.panFwd * span), -4.5f, 4.5f);
                        pan[1] = std::clamp(pan[1] + delta.panUp * span, -1.2f, 2.5f);
                        pan[2] = std::clamp(pan[2] + rightXZ.z * (delta.panRight * span) + fwdXZ.z * (delta.panFwd * span), -4.5f, 4.5f);
                        SafeWriteFloat3(base + OFF_ORB3D_PAN_X, pan[0], pan[1], pan[2]);
                    }
                }
            }
        }
    }
    g_origOrbital3dUpdate(camCtrl, timeCtx);
}

void __fastcall Hooked_PainterProject(void* painter, float mouseX, float mouseY, int isApply,
                                      uint64_t unusedArg5, int isSymmetryPass) {
    if (!painter || !OpenXRManager::Get().IsStereoOverrideActive() ||
        !GameHooks::IsInEditor() || !OpenXRManager::Get().IsEditorWorldPickActive()) {
        g_origPainterProject(painter, mouseX, mouseY, isApply, unusedArg5, isSymmetryPass);
        return;
    }

    GmIso4 ctrlLoc{};
    Vec3 ctrlPosW{};
    bool hasCtrlLoc = false;
    GmFrustum lastProjF{};
    bool hasLastProjF = false;
    {
        std::lock_guard<std::mutex> lock(g_editorCtrlMutex);
        if (g_hasEditorCtrlLoc && (GetTickCount64() - g_editorCtrlLocMs) < 250) {
            ctrlLoc = g_editorCtrlLoc;
            ctrlPosW = { g_editorCtrlPosW[0], g_editorCtrlPosW[1], g_editorCtrlPosW[2] };
            hasCtrlLoc = true;
        }
        hasLastProjF = g_hasLastPainterProjF;
        lastProjF = g_lastPainterProjF;
    }
    if (!hasCtrlLoc || (isSymmetryPass != 0 && !hasLastProjF)) {
        g_origPainterProject(painter, mouseX, mouseY, isApply, unusedArg5, isSymmetryPass);
        return;
    }

    void* painterCam = nullptr;
    if (!SafeReadPainterCam(painter, &painterCam) || !painterCam) {
        g_origPainterProject(painter, mouseX, mouseY, isApply, unusedArg5, isSymmetryPass);
        return;
    }

    GmIso4* pOrigLoc = g_fnCamGetLoc(painterCam);
    if (!pOrigLoc) {
        g_origPainterProject(painter, mouseX, mouseY, isApply, unusedArg5, isSymmetryPass);
        return;
    }
    const GmIso4 savedLoc = *pOrigLoc;

    uint32_t origFovRectEn = 0;
    SafeReadU32(static_cast<const char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, &origFovRectEn);

    GmFrustum rawFrustum{};
    g_fnCamGetFrustum(painterCam, &rawFrustum);
    if (origFovRectEn != 0) {
        SafeWriteU32(static_cast<char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, 0);
        g_fnCamGetFrustum(painterCam, &rawFrustum);
    }

    if (isSymmetryPass != 0) {
        // Reuse the distance-compensated projection frustum without touching painterCam Loc
        // (Painter_Project mirrors [painter + 0x394] itself on pass 1).
        g_fnCamSetFrustum(painterCam, &lastProjF);
        SafeWriteU32(static_cast<char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, 0);

        g_origPainterProject(painter, 0.0f, 0.0f, isApply, unusedArg5, isSymmetryPass);

        g_fnCamSetFrustum(painterCam, &rawFrustum);
        SafeWriteU32(static_cast<char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, origFovRectEn);
        return;
    }

    uint32_t hasHit = 0;
    float hitW[3] = {};
    void* camPicker = nullptr;
    if (SafeReadPtr(static_cast<const char*>(painterCam) + OFF_CAM_PICKER, &camPicker) && camPicker) {
        SafeReadPickerHit(camPicker, &hasHit, hitW);
    }

    const Vec3 ctrlDirW = Normalize({ ctrlLoc.xz, ctrlLoc.yz, ctrlLoc.zz }, { 0.0f, 0.0f, 1.0f });
    const float origHalfSpanY = std::clamp(0.5f * std::fabs(rawFrustum.tanTop - rawFrustum.tanBottom), 0.15f, 1.0f);
    GmIso4 projLoc = ctrlLoc;
    float halfTan = origHalfSpanY;
    if (hasHit != 0 && std::isfinite(hitW[0]) && std::isfinite(hitW[1]) && std::isfinite(hitW[2])) {
        const Vec3 hitP{ hitW[0], hitW[1], hitW[2] };
        const Vec3 origPos{ savedLoc.tx, savedLoc.ty, savedLoc.tz };
        const float origDist = std::clamp(std::sqrt(LenSq(origPos - hitP)), 0.35f, 50.0f);
        const float ctrlDist = std::sqrt(LenSq(ctrlPosW - hitP));
        const float projDist = std::clamp(ctrlDist, 0.65f, 15.0f);
        const Vec3 projPos = hitP - (ctrlDirW * projDist);
        projLoc.tx = projPos.x;
        projLoc.ty = projPos.y;
        projLoc.tz = projPos.z;
        halfTan = std::clamp(origHalfSpanY * (origDist / projDist), 0.12f, 1.80f);
    }

    GmFrustum projF = rawFrustum;
    projF.isOrtho   = 0;
    projF.tanLeft   = -halfTan;
    projF.tanRight  =  halfTan;
    projF.tanBottom = -halfTan;
    projF.tanTop    =  halfTan;
    projF.nearZ     = 0.02f;
    if (projF.farZ < 20.0f) projF.farZ = 200.0f;

    {
        std::lock_guard<std::mutex> lock(g_editorCtrlMutex);
        g_lastPainterProjF = projF;
        g_hasLastPainterProjF = true;
    }

    g_fnCamSetLoc(painterCam, &projLoc, 0);
    g_fnCamSetFrustum(painterCam, &projF);
    SafeWriteU32(static_cast<char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, 0);

    if (!g_loggedFirstPainterSpray.exchange(true, std::memory_order_relaxed)) {
        LOG("Car Painter 3D controller hand projection active (PainterProject override)");
    }

    g_origPainterProject(painter, 0.0f, 0.0f, isApply, unusedArg5, 0);

    g_fnCamSetLoc(painterCam, &savedLoc, 0);
    g_fnCamSetFrustum(painterCam, &rawFrustum);
    SafeWriteU32(static_cast<char*>(painterCam) + OFF_CAM_FOV_RECT_ENABLE, origFovRectEn);
}

void __fastcall Hooked_HeavyUpdate(void* app) {
    g_app.store(app, std::memory_order_relaxed);
    UpdateEditorStateFromApp(app);

    if (g_cachedInEditor.load(std::memory_order_relaxed) &&
        g_cachedEditorKind.load(std::memory_order_relaxed) == EDITOR_PAINTER) {
        PainterCommand cmd{};
        if (OpenXRManager::Get().ConsumePainterCommand(cmd) && cmd.hasCommand) {
            void* pg = nullptr;
            void* ed = nullptr;
            uint32_t menus = 0;
            void* menuPainter = nullptr;
            int edKind = EDITOR_NONE;
            if (SafeReadEditorHeader(app, &pg, &ed, &menus, &menuPainter)) {
                void* painter = ed ? ed : menuPainter;
                if (painter &&
                    SafeClassifyEditor(painter,
                                       g_exeBase.load(std::memory_order_relaxed),
                                       g_exeSize.load(std::memory_order_relaxed),
                                       &edKind, nullptr, 0) &&
                    edKind == EDITOR_PAINTER) {
                    if (cmd.undo && g_fnPainterUndo)                         SafeCallPainterVoid(g_fnPainterUndo, painter);
                    if (cmd.redo && g_fnPainterRedo)                         SafeCallPainterVoid(g_fnPainterRedo, painter);
                    if (cmd.toggleSymmetry && g_fnPainterToggleSymmetry)     SafeCallPainterVoid(g_fnPainterToggleSymmetry, painter);
                    if (cmd.toggleEyedropper && g_fnPainterToggleColorPicker) SafeCallPainterVoid(g_fnPainterToggleColorPicker, painter);
                    if (cmd.resetRoll)                                       SafeWriteFloat(static_cast<char*>(painter) + OFF_PAINTER_ROLL, 0.0f);
                    if (std::fabs(cmd.scaleDelta) > 1e-5f && g_fnPainterAdjustScale)         SafeCallPainterFloat(g_fnPainterAdjustScale, painter, cmd.scaleDelta);
                    if (std::fabs(cmd.rollDelta) > 1e-5f && g_fnPainterAdjustRoll)           SafeCallPainterFloat(g_fnPainterAdjustRoll, painter, cmd.rollDelta);
                    if (std::fabs(cmd.opacityDelta) > 1e-5f && g_fnPainterAdjustOpacity)     SafeCallPainterFloat(g_fnPainterAdjustOpacity, painter, cmd.opacityDelta);
                    if (std::fabs(cmd.shininessDelta) > 1e-5f && g_fnPainterAdjustShininess) SafeCallPainterFloat(g_fnPainterAdjustShininess, painter, cmd.shininessDelta);
                }
            }
        }
    }

    g_origHeavyUpdate(app);
    UpdateEditorStateFromApp(app);
}

void __fastcall Hooked_RenderOverlaysInner(void* vp, void* rect, uint32_t layerAfter3D, void* a4) {
    const int prevDepth = t_overlayDepth;
    ScopedIntGuard overlayGuard(t_overlayDepth);

    if (layerAfter3D == 1 && prevDepth == 0 && !GameHooks::IsInRace() &&
        !OpenXRManager::Get().IsEditorWorldPickActive()) {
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

    // Read 3D HUD/overlay flag; Menu/HUD overlay cameras are skipped, while the Map Editor
    // full-screen perspective block-preview overlay camera (farZ >= 100) must use stereo VR pose.
    uint32_t isOverlay3d = 0;
    SafeReadU32(static_cast<const char*>(cam) + OFF_CAM_IS_OVERLAY_3D, &isOverlay3d);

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

    VRConfig cfg;
    {
        std::lock_guard<std::mutex> lock(GetVRConfigMutex());
        cfg = GetVRConfig();
    }

    const bool fullScreenVp = (vpRect[2] - vpRect[0]) >= 1.8f && (vpRect[3] - vpRect[1]) >= 1.8f;
    if (void* app = g_app.load(std::memory_order_relaxed)) {
        UpdateEditorStateFromApp(app);
    }
    const bool inRace = GameHooks::IsInRace();
    const int editorKind = inRace ? EDITOR_NONE : GameHooks::GetEditorKind();
    const bool inEditor = !inRace && (editorKind != EDITOR_NONE) && cfg.enableEditorVR;
    const bool inMenu = !inRace && !inEditor;

    if (isOverlay3d != 0) {
        const bool allowEditor3dOverlay =
            inEditor && effFrustum.isOrtho == 0 && effFrustum.farZ >= 100.0f && fullScreenVp;
        if (!allowEditor3dOverlay) {
            if (!inRace && !g_loggedOverlay3dMenuCam.exchange(true, std::memory_order_relaxed)) {
                LOG("Secondary MenuCam (isOverlay3d=%u): ortho=%u near=%.3f far=%.1f eff=(%.3f,%.3f,%.3f,%.3f)",
                    isOverlay3d, effFrustum.isOrtho, effFrustum.nearZ, effFrustum.farZ,
                    effFrustum.tanLeft, effFrustum.tanRight, effFrustum.tanBottom, effFrustum.tanTop);
            }
            g_origBeginCamRender(vp, cam, backup);
            return;
        }
        if (!g_loggedEditorOverlay3dCam.exchange(true, std::memory_order_relaxed)) {
            LOG("Overriding Editor 3D block/cursor overlay cam (isOverlay3d=%u, near=%.3f, far=%.1f)",
                isOverlay3d, effFrustum.nearZ, effFrustum.farZ);
        }
    }

    if (inMenu) {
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
    } else if (inEditor) {
        if (!fullScreenVp) {
            g_origBeginCamRender(vp, cam, backup);
            return;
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

    const float effScale = inEditor
        ? (cfg.worldScale * (editorKind == EDITOR_MAP ? cfg.editorMapWorldScale : 1.0f))
        : cfg.worldScale;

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

    float gLat = 0.0f, gVert = 0.0f, gLon = 0.0f, apexYaw = 0.0f;
    if (inRace && !inEditor && cfg.presetIndex >= 0 && cfg.presetIndex <= 3 &&
        (cfg.gForceHeadStrength > 0.001f || cfg.lookToApexStrength > 0.001f)) {
        std::lock_guard<std::mutex> lock(g_telemetryMutex);
        if (g_vehicleTelemetry.valid && g_vehicleTelemetryMs != 0 &&
            (GetTickCount64() - g_vehicleTelemetryMs) < 250) {
            if (cfg.gForceHeadStrength > 0.001f) {
                gLat  = g_vehicleTelemetry.gForceLatM;
                gVert = g_vehicleTelemetry.gForceVertM;
                gLon  = g_vehicleTelemetry.gForceLonM;
            }
            if (cfg.lookToApexStrength > 0.001f) {
                apexYaw = g_vehicleTelemetry.lookToApexYawRad;
            }
        }
    }

    if (std::fabs(apexYaw) > 1e-4f) {
        const float cA = std::cos(apexYaw);
        const float sA = std::sin(apexYaw);
        const Vec3 oldDir  = anchorDir;
        const Vec3 oldLeft = anchorLeft;
        anchorDir  = Normalize((oldDir * cA) + (oldLeft * sA), oldDir);
        anchorLeft = Normalize(Cross(anchorUp, anchorDir), oldLeft);
    }

    Vec3 seatPos = inRace
        ? (carPos + (carLeft * (baseLat - cfg.offsetX + gLat)) +
                    (carUp   * (baseHeight + cfg.offsetY + gVert)) +
                    (carDir  * (baseFwd + cfg.offsetZ + gLon)))
        : carPos;

    // Seated recenter rotation around +Y in OpenXR space
    Quat unyaw{ 0.0f, std::sin(-0.5f * recenterYaw), 0.0f, std::cos(-0.5f * recenterYaw) };
    Vec3 relPosXR{};
    if (inRace || inEditor) {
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
    Vec3 pTM = Vec3{ -relPosXR.x, relPosXR.y, -relPosXR.z } * effScale;
    Quat qTM = NormalizeQuat({ -relQuatXR.x, relQuatXR.y, -relQuatXR.z, relQuatXR.w });

    Vec3 worldPos = seatPos + (anchorLeft * pTM.x) + (anchorUp * pTM.y) + (anchorDir * pTM.z);

    Vec3 localLeft = RotateVec(qTM, { 1.0f, 0.0f, 0.0f });
    Vec3 localUp   = RotateVec(qTM, { 0.0f, 1.0f, 0.0f });
    Vec3 localDir  = RotateVec(qTM, { 0.0f, 0.0f, 1.0f });

    Vec3 worldLeft = Normalize((anchorLeft * localLeft.x) + (anchorUp * localLeft.y) + (anchorDir * localLeft.z), anchorLeft);
    Vec3 worldUp   = Normalize((anchorLeft * localUp.x)   + (anchorUp * localUp.y)   + (anchorDir * localUp.z),   anchorUp);
    Vec3 worldDir  = Normalize((anchorLeft * localDir.x)  + (anchorUp * localDir.y)  + (anchorDir * localDir.z),  anchorDir);

    if (inEditor) {
        std::lock_guard<std::mutex> lock(g_editorCamMutex);
        g_lastEdCamLeft = anchorLeft;
        g_lastEdCamFwd  = anchorDir;
        g_hasEditorCamFrame = true;
    }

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
        inMenu, inEditor, effScale,
        { recenterPos.x, recenterPos.y, recenterPos.z }, recenterYaw,
        false, 0.0f, 0.0f, 0.0f, 0.0f,
        false, {}, {}, {}, {}
    };

    if (inEditor && isOverlay3d == 0 &&
        (editorKind == EDITOR_PAINTER || editorKind == EDITOR_MESH || editorKind == EDITOR_ITEM_VEHICLE) &&
        OpenXRManager::Get().IsEditorWorldPickActive()) {
        Vec3 unusedPosW{}, unusedDirW{};
        GmIso4 unusedLoc{};
        ComputeEditorCtrlWorldFrame(t_stack[t_depth - 1], unusedPosW, unusedDirW, unusedLoc);
    }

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
    } else if (inEditor) {
        if (!g_loggedFirstOverrideEditor.exchange(true, std::memory_order_relaxed)) {
            LOG("First 6DoF VR stereo camera override applied (mode=Editor, kind=%d, scale=%.2f, eye=%u, near=%.3f, far=%.1f)",
                editorKind, effScale, eyeIdx, rawFrustum.nearZ, rawFrustum.farZ);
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

    CamOverrideEntry popped{};
    bool found = false;
    if (t_depth > 0 && t_stack[t_depth - 1].cam == cam && t_stack[t_depth - 1].vp == vp) {
        popped = t_stack[--t_depth];
        found = true;
    } else if (t_depth > 0) {
        // Fallback linear scan if nested out of order
        for (int i = t_depth - 1; i >= 0; --i) {
            if (t_stack[i].cam == cam && t_stack[i].vp == vp) {
                popped = t_stack[i];
                for (int j = i; j < t_depth - 1; ++j) t_stack[j] = t_stack[j + 1];
                --t_depth;
                found = true;
                break;
            }
        }
    }

    if (found) {
        if (popped.isEditorOverride && popped.hasEditorWorldPick && vp) {
            void* vpPicker = nullptr;
            if (SafeReadPtr(static_cast<const char*>(vp) + OFF_VP_PICKER, &vpPicker) && vpPicker) {
                uint32_t hasHit = 0;
                float hitW[3] = {};
                if (SafeReadPickerHit(vpPicker, &hasHit, hitW) && hasHit != 0 &&
                    std::isfinite(hitW[0]) && std::isfinite(hitW[1]) && std::isfinite(hitW[2])) {
                    Vec3 d{
                        hitW[0] - popped.edCtrlPosW.x,
                        hitW[1] - popped.edCtrlPosW.y,
                        hitW[2] - popped.edCtrlPosW.z
                    };
                    float distW = std::sqrt(LenSq(d));
                    if (std::isfinite(distW)) {
                        float distXR = distW / std::max(popped.editorScale, 0.001f);
                        OpenXRManager::Get().ReportEditorWorldPickHit(true, distXR);
                    } else {
                        OpenXRManager::Get().ReportEditorWorldPickHit(false, 0.0f);
                    }
                } else {
                    OpenXRManager::Get().ReportEditorWorldPickHit(false, 0.0f);
                }
            }
        }
        RestoreCameraEntryState(popped);
    }
}

void ApplyMenuDecouplePickRay(CamOverrideEntry* entry, void* cam, void* renderState, void* vpPicker,
                              bool updateMenuFrustum) {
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
    if (updateMenuFrustum) {
        OpenXRManager::Get().UpdateMenuCameraFrustum(
            entry->effFrustum.tanLeft, entry->effFrustum.tanRight,
            entry->effFrustum.tanBottom, entry->effFrustum.tanTop);
    }

    entry->hasSavedOrigPickRay = true;
    entry->hasEditorWorldPick = false;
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

void ApplyEditorWorldPickRay(CamOverrideEntry* entry, void* cam, void* renderState, void* vpPicker) {
    Vec3 ctrlPosW{};
    Vec3 ctrlDirW{};
    GmIso4 ctrlLoc{};
    if (!entry || !ComputeEditorCtrlWorldFrame(*entry, ctrlPosW, ctrlDirW, ctrlLoc)) {
        return;
    }

    const Vec3 deltaVr = ctrlPosW - entry->vrPos;
    const Vec3 originVr{
        Dot(entry->vrLeft, deltaVr),
        Dot(entry->vrUp,   deltaVr),
        Dot(entry->vrDir,  deltaVr)
    };
    const Vec3 dirVr = Normalize({
        Dot(entry->vrLeft, ctrlDirW),
        Dot(entry->vrUp,   ctrlDirW),
        Dot(entry->vrDir,  ctrlDirW)
    });

    if (!std::isfinite(originVr.x) || !std::isfinite(originVr.y) || !std::isfinite(originVr.z) ||
        !std::isfinite(dirVr.x)    || !std::isfinite(dirVr.y)    || !std::isfinite(dirVr.z)) {
        return;
    }

    const float vrSpanX = entry->vrFrustum.tanRight - entry->vrFrustum.tanLeft;
    const float vrSpanY = entry->vrFrustum.tanTop   - entry->vrFrustum.tanBottom;
    if (vrSpanX <= 1e-4f || vrSpanY <= 1e-4f) {
        return;
    }

    char* rsBase       = static_cast<char*>(renderState);
    char* vpPickerBase = static_cast<char*>(vpPicker);

    if (dirVr.z <= 0.05f) {
        SafeWriteU32(rsBase + OFF_RS_PICK_VALID, 0);
        return;
    }

    const float farZ = std::max(entry->vrFrustum.farZ, 200.0f);
    const float tanX = dirVr.x / dirVr.z;
    const float tanY = dirVr.y / dirVr.z;
    const Vec3 writeDirVr{ tanX, tanY, 1.0f };

    const float vrPickNdcX = std::clamp(2.0f * (tanX - entry->vrFrustum.tanLeft)   / vrSpanX - 1.0f, -1.0f, 1.0f);
    const float vrPickNdcY = std::clamp(2.0f * (tanY - entry->vrFrustum.tanBottom) / vrSpanY - 1.0f, -1.0f, 1.0f);

    float tA = 0.02f;
    if (originVr.z < 0.15f) {
        tA = (0.15f - originVr.z) / dirVr.z;
    }
    tA = std::clamp(tA, 0.02f, farZ);
    const Vec3 pA = originVr + dirVr * tA;
    const Vec3 pB = originVr + dirVr * farZ;
    const float tXA = (pA.z > 0.05f) ? (pA.x / pA.z) : tanX;
    const float tYA = (pA.z > 0.05f) ? (pA.y / pA.z) : tanY;
    const float tXB = (pB.z > 0.05f) ? (pB.x / pB.z) : tanX;
    const float tYB = (pB.z > 0.05f) ? (pB.y / pB.z) : tanY;

    GmFrustum pickF{};
    if (SafeReadFrustum(rsBase + OFF_RS_PICK_FRUSTUM, &pickF) && pickF.isOrtho == 0) {
        pickF.tanLeft   = std::clamp(std::min(tXA, tXB) - 0.08f, -12.0f, 12.0f);
        pickF.tanRight  = std::clamp(std::max(tXA, tXB) + 0.08f, -12.0f, 12.0f);
        pickF.tanBottom = std::clamp(std::min(tYA, tYB) - 0.08f, -12.0f, 12.0f);
        pickF.tanTop    = std::clamp(std::max(tYA, tYB) + 0.08f, -12.0f, 12.0f);
        SafeWriteFrustum(rsBase + OFF_RS_PICK_FRUSTUM, pickF);
    }

    SafeWriteFloat2(rsBase + OFF_RS_PICK_NDC,    vrPickNdcX, vrPickNdcY);
    SafeWriteFloat3(rsBase + OFF_RS_PICK_ORIGIN, originVr.x, originVr.y, originVr.z);
    SafeWriteFloat3(rsBase + OFF_RS_PICK_DIR,    writeDirVr.x, writeDirVr.y, writeDirVr.z);

    SafeWriteFloat2(vpPickerBase + OFF_PICKER_NDC,       vrPickNdcX, vrPickNdcY);
    SafeWriteFloat3(vpPickerBase + OFF_PICKER_ORIGIN,    originVr.x, originVr.y, originVr.z);
    SafeWriteFloat3(vpPickerBase + OFF_PICKER_DIR,       writeDirVr.x, writeDirVr.y, writeDirVr.z);

    const Vec3 origLeft{ entry->origLoc.xx, entry->origLoc.yx, entry->origLoc.zx };
    const Vec3 origUp  { entry->origLoc.xy, entry->origLoc.yy, entry->origLoc.zy };
    const Vec3 origDir { entry->origLoc.xz, entry->origLoc.yz, entry->origLoc.zz };
    const Vec3 origPos { entry->origLoc.tx, entry->origLoc.ty, entry->origLoc.tz };
    const Vec3 deltaOrigW = ctrlPosW - origPos;
    const Vec3 edOrigInOrig{
        Dot(origLeft, deltaOrigW),
        Dot(origUp,   deltaOrigW),
        Dot(origDir,  deltaOrigW)
    };
    const Vec3 edDirRaw{
        Dot(origLeft, ctrlDirW),
        Dot(origUp,   ctrlDirW),
        Dot(origDir,  ctrlDirW)
    };
    const Vec3 edDirInOrig = (edDirRaw.z > 0.05f)
        ? Vec3{ edDirRaw.x / edDirRaw.z, edDirRaw.y / edDirRaw.z, 1.0f }
        : edDirRaw;

    void* camPicker = nullptr;
    if (SafeReadPtr(static_cast<const char*>(cam) + OFF_CAM_PICKER, &camPicker) && camPicker) {
        char* camPickerBase = static_cast<char*>(camPicker);
        if (GameHooks::GetEditorKind() == EDITOR_PAINTER) {
            SafeWriteFloat2(camPickerBase + OFF_PICKER_MOUSE_NDC, 0.0f, 0.0f);
        }
        SafeWriteFloat2(camPickerBase + OFF_PICKER_NDC,       vrPickNdcX, vrPickNdcY);
        SafeWriteFloat3(camPickerBase + OFF_PICKER_ORIGIN,    originVr.x, originVr.y, originVr.z);
        SafeWriteFloat3(camPickerBase + OFF_PICKER_DIR,       writeDirVr.x, writeDirVr.y, writeDirVr.z);
    }

    entry->hasEditorWorldPick = true;
    entry->hasSavedOrigPickRay = false;
    entry->edOrigInOrig = edOrigInOrig;
    entry->edDirInOrig  = edDirInOrig;
    entry->edCtrlPosW   = ctrlPosW;
    entry->edCtrlDirW   = ctrlDirW;
    g_hasLastMenuOrigPick = false;

    if (!g_loggedFirstEditorWorldPick.exchange(true, std::memory_order_relaxed)) {
        LOG("Editor 3D direct hand world picking active (SetupPickRay -> VR controller pose)");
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
    if (!entry || (!entry->isMenuOverride && !entry->isEditorOverride) ||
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

    if (entry->isEditorOverride) {
        if (OpenXRManager::Get().IsEditorWorldPickActive()) {
            ApplyEditorWorldPickRay(entry, cam, renderState, vpPicker);
        } else if (OpenXRManager::Get().IsEditorUiHoverActive()) {
            SafeWriteU32(static_cast<char*>(renderState) + OFF_RS_PICK_VALID, 0);
            if (GameHooks::GetEditorKind() == EDITOR_PAINTER) {
                void* camPicker = nullptr;
                if (SafeReadPtr(static_cast<const char*>(cam) + OFF_CAM_PICKER, &camPicker) && camPicker) {
                    SafeWriteU32(static_cast<char*>(camPicker) + OFF_PICKER_HAS_HIT, 0);
                    SafeWritePtr(static_cast<char*>(camPicker) + OFF_PICKER_HIT_MOBIL, nullptr);
                }
            }
        } else {
            ApplyMenuDecouplePickRay(entry, cam, renderState, vpPicker, false);
        }
    } else {
        ApplyMenuDecouplePickRay(entry, cam, renderState, vpPicker, true);
    }
}

void __fastcall Hooked_MeshComputeWorldRay(void* helper, const float* mouseNDC,
                                           float* outOriginW, float* outDirW, int isOrtho) {
    const int edKind = GameHooks::GetEditorKind();
    if (isOrtho == 0 && outOriginW && outDirW &&
        OpenXRManager::Get().IsStereoOverrideActive() &&
        GameHooks::IsInEditor() &&
        (edKind == EDITOR_MESH || edKind == EDITOR_ITEM_VEHICLE) &&
        OpenXRManager::Get().IsEditorWorldPickActive()) {
        GmIso4 ctrlLoc{};
        Vec3 posW{};
        bool valid = false;
        {
            std::lock_guard<std::mutex> lock(g_editorCtrlMutex);
            if (g_hasEditorCtrlLoc && (GetTickCount64() - g_editorCtrlLocMs) < 250) {
                ctrlLoc = g_editorCtrlLoc;
                posW = { g_editorCtrlPosW[0], g_editorCtrlPosW[1], g_editorCtrlPosW[2] };
                valid = true;
            }
        }
        if (valid) {
            Vec3 dirW = Normalize({ ctrlLoc.xz, ctrlLoc.yz, ctrlLoc.zz }, { 0.0f, 0.0f, 1.0f });
            if (std::isfinite(posW.x) && std::isfinite(posW.y) && std::isfinite(posW.z) &&
                std::isfinite(dirW.x) && std::isfinite(dirW.y) && std::isfinite(dirW.z)) {
                SafeWriteFloat3(outOriginW, posW.x, posW.y, posW.z);
                SafeWriteFloat3(outDirW, dirW.x, dirW.y, dirW.z);
                if (!g_loggedFirstMeshRay.exchange(true, std::memory_order_relaxed)) {
                    LOG("3D Mesh Modeler direct VR controller ray picking active (ComputeWorldRay override)");
                }
                return;
            }
        }
    }
    g_origMeshComputeWorldRay(helper, mouseNDC, outOriginW, outDirW, isOrtho);
}

int __fastcall Hooked_MeshGetMousePosNDC(void* helper, float* outNdc) {
    const int edKind = GameHooks::GetEditorKind();
    if (OpenXRManager::Get().IsStereoOverrideActive() &&
        GameHooks::IsInEditor() &&
        (edKind == EDITOR_MESH || edKind == EDITOR_ITEM_VEHICLE) &&
        OpenXRManager::Get().IsEditorUiHoverActive()) {
        return 0;
    }
    return g_origMeshGetMousePosNDC(helper, outNdc);
}

} // namespace

namespace GameHooks {

bool Install() {
    if (g_installed.load()) return true;

    HMODULE exeMod = GetModuleHandleW(nullptr);
    if (!exeMod) return false;
    uintptr_t base = reinterpret_cast<uintptr_t>(exeMod);
    uintptr_t imageSize = 0x04000000u;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos && dos->e_magic == IMAGE_DOS_SIGNATURE) {
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        if (nt && nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.SizeOfImage > 0) {
            imageSize = nt->OptionalHeader.SizeOfImage;
        }
    }
    g_exeBase.store(base, std::memory_order_relaxed);
    g_exeSize.store(imageSize, std::memory_order_relaxed);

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
    const uint8_t pEdOrbUpd[8]    = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83 };
    const uint8_t pOrb3dUpd[8]    = { 0x48, 0x8B, 0xC4, 0x55, 0x41, 0x54, 0x41, 0x55 };
    const uint8_t pPainterProj[8] = { 0x4C, 0x8B, 0xDC, 0x55, 0x53, 0x41, 0x57, 0x49 };
    const uint8_t pMeshRay[8]     = { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74 };
    const uint8_t pMeshMouse[8]   = { 0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x41, 0x08 };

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
    tryOptionalHook("EditorOrbitalUpdate",    RVA_EditorOrbital_Update,   pEdOrbUpd,
                    reinterpret_cast<void*>(Hooked_EditorOrbitalUpdate),    reinterpret_cast<void**>(&g_origEditorOrbitalUpdate));
    tryOptionalHook("Orbital3dUpdate",        RVA_Orbital3d_Update,       pOrb3dUpd,
                    reinterpret_cast<void*>(Hooked_Orbital3dUpdate),        reinterpret_cast<void**>(&g_origOrbital3dUpdate));
    tryOptionalHook("PainterProject",         RVA_Painter_Project,        pPainterProj,
                    reinterpret_cast<void*>(Hooked_PainterProject),         reinterpret_cast<void**>(&g_origPainterProject));
    tryOptionalHook("MeshComputeWorldRay",    RVA_Mesh_ComputeWorldRay,   pMeshRay,
                    reinterpret_cast<void*>(Hooked_MeshComputeWorldRay),    reinterpret_cast<void**>(&g_origMeshComputeWorldRay));
    tryOptionalHook("MeshGetMousePosNDC",     RVA_Mesh_GetMousePosNDC,    pMeshMouse,
                    reinterpret_cast<void*>(Hooked_MeshGetMousePosNDC),     reinterpret_cast<void**>(&g_origMeshGetMousePosNDC));

    const uint8_t pEdComputeLoc[8] = { 0x48, 0x8B, 0xC4, 0x53, 0x48, 0x81, 0xEC, 0xC0 };
    if (CheckPrologue("EditorOrbitalComputeLoc", base + RVA_EditorOrbital_ComputeLoc, pEdComputeLoc, 8)) {
        g_fnEditorOrbitalComputeLoc = reinterpret_cast<PFN_EditorOrbitalComputeLoc>(base + RVA_EditorOrbital_ComputeLoc);
    } else {
        LOG("WARNING: EditorOrbitalComputeLoc prologue mismatch; map editor camera updates delayed by 1 frame.");
    }

    const uint8_t pPainterUndo[8]      = { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x83, 0xB9 };
    const uint8_t pPainterRedo[8]      = { 0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x83, 0xB9 };
    const uint8_t pPainterSym[8]       = { 0x33, 0xD2, 0x39, 0x91, 0xD0, 0x04, 0x00, 0x00 };
    const uint8_t pPainterColorPick[8] = { 0x33, 0xD2, 0x39, 0x91, 0xC8, 0x04, 0x00, 0x00 };
    const uint8_t pPainterScale[8]     = { 0x48, 0x83, 0xEC, 0x28, 0x8B, 0x51, 0x18, 0x0F };
    const uint8_t pPainterRoll[8]      = { 0xF3, 0x0F, 0x58, 0x89, 0x04, 0x04, 0x00, 0x00 };
    const uint8_t pPainterOpacity[8]   = { 0xF3, 0x0F, 0x58, 0x89, 0xF8, 0x03, 0x00, 0x00 };
    const uint8_t pPainterShininess[8] = { 0xF3, 0x0F, 0x58, 0x89, 0xE4, 0x03, 0x00, 0x00 };
    int painterResolved = 0;
    auto resolvePainterFn = [&](const char* label, uintptr_t rva, const uint8_t* prologue, auto& outFn) {
        if (CheckPrologue(label, base + rva, prologue, 8)) {
            outFn = reinterpret_cast<std::remove_reference_t<decltype(outFn)>>(base + rva);
            ++painterResolved;
        } else {
            LOG("WARNING: %s prologue mismatch; native Car Painter helper disabled.", label);
        }
    };
    resolvePainterFn("PainterUndo",           RVA_Painter_Undo,              pPainterUndo,      g_fnPainterUndo);
    resolvePainterFn("PainterRedo",           RVA_Painter_Redo,              pPainterRedo,      g_fnPainterRedo);
    resolvePainterFn("PainterToggleSymmetry", RVA_Painter_ToggleSymmetry,    pPainterSym,       g_fnPainterToggleSymmetry);
    resolvePainterFn("PainterColorPicker",    RVA_Painter_ToggleColorPicker, pPainterColorPick, g_fnPainterToggleColorPicker);
    resolvePainterFn("PainterAdjustScale",    RVA_Painter_AdjustScale,       pPainterScale,     g_fnPainterAdjustScale);
    resolvePainterFn("PainterAdjustRoll",     RVA_Painter_AdjustRoll,        pPainterRoll,      g_fnPainterAdjustRoll);
    resolvePainterFn("PainterAdjustOpacity",  RVA_Painter_AdjustOpacity,     pPainterOpacity,   g_fnPainterAdjustOpacity);
    resolvePainterFn("PainterAdjustShininess",RVA_Painter_AdjustShininess,   pPainterShininess, g_fnPainterAdjustShininess);
    if (painterResolved == 8) {
        LOG("Resolved all 8 native Car Painter helpers (Undo/Redo/Symmetry/Eyedropper/Scale/Roll/Opacity/Shininess)");
    }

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
    const uint8_t pFindVis[8] = { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x45, 0x8B };
    if (CheckPrologue("SceneFindVehicleVis", base + RVA_SceneFindVehicleVis, pFindVis, 8)) {
        g_fnSceneFindVehicleVis = reinterpret_cast<PFN_SceneFindVehicleVis>(base + RVA_SceneFindVehicleVis);
    } else {
        LOG("WARNING: SceneFindVehicleVis prologue mismatch; cockpit telemetry disabled.");
    }

    g_installed.store(true);
    LOG("Native ManiaPlanet 4 camera, cockpit, editor & resolution hooks installed successfully!");
    return true;
}

void Uninstall() {
    g_installed.store(false);
    g_loggedFirstOverrideMenu.store(false);
    g_loggedFirstOverrideRace.store(false);
    g_loggedFirstOverrideEditor.store(false);
    g_loggedFirstEditorWorldPick.store(false);
    g_loggedFirstPainterSpray.store(false);
    g_loggedFirstOrbital3d.store(false);
    g_loggedFirstEditorOrbital.store(false);
    g_loggedFirstMeshRay.store(false);
    g_loggedFirstChassis.store(false);
    g_loggedFirstTelemetry.store(false);
    g_loggedCarModel.store(false);
    g_loggedResOverride.store(false);
    g_loggedSecondaryMenuCam.store(false);
    g_loggedOverlay3dMenuCam.store(false);
    g_loggedEditorOverlay3dCam.store(false);
    g_loggedMenuPickDecouple.store(false);
    g_loggedPreventCarHide.store(false);
    g_loggedCamPickerRestore.store(false);
    g_leakedStackLogCount.store(0);
    g_app.store(nullptr);
    g_exeBase.store(0);
    g_exeSize.store(0);
    g_camTickSeq.store(0);
    g_lastEditorCamSeq.store(0);
    g_lastRaceCamSeq.store(0);
    g_cachedInEditor.store(false);
    g_cachedEditorKind.store(EDITOR_NONE);
    g_cachedHasActiveMenus.store(false);
    g_lastMenuPickCam = nullptr;
    g_lastMenuPickCamMs = 0;
    g_hasLastMenuOrigPick = false;
    g_lastMenuOrigPickNdcX = 0.0f;
    g_lastMenuOrigPickNdcY = 0.0f;
    g_lastMenuOrigPickTanX = 0.0f;
    g_lastMenuOrigPickTanY = 0.0f;
    g_lastMenuOrigPickMs = 0;
    g_fnEditorOrbitalComputeLoc = nullptr;
    g_fnPainterUndo = nullptr;
    g_fnPainterRedo = nullptr;
    g_fnPainterToggleSymmetry = nullptr;
    g_fnPainterToggleColorPicker = nullptr;
    g_fnPainterAdjustScale = nullptr;
    g_fnPainterAdjustRoll = nullptr;
    g_fnPainterAdjustOpacity = nullptr;
    g_fnPainterAdjustShininess = nullptr;
    g_fnMwIdToCStr = nullptr;
    g_fnCollectionIdToCStr = nullptr;
    g_fnSceneFindVehicleVis = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_editorStateMutex);
        g_cachedEditorClassName[0] = '\0';
        g_prevLoggedInEditor = false;
        g_prevLoggedEditorKind = -1;
        g_prevLoggedEditorClass[0] = '\0';
        g_prevLoggedEditorHasMenu = false;
        g_editorBaselinePtr = nullptr;
        g_editorBaselineMenus = 0;
        g_painterLiveState = {};
    }
    {
        std::lock_guard<std::mutex> lock(g_editorCtrlMutex);
        g_hasEditorCtrlLoc = false;
        g_hasLastPainterProjF = false;
        g_editorCtrlPosW[0] = g_editorCtrlPosW[1] = g_editorCtrlPosW[2] = 0.0f;
        g_editorCtrlLocMs = 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_editorCamMutex);
        g_hasEditorCamFrame = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_diagMutex);
        g_hasMenuDiag = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_chassisMutex);
        g_carChassisMs = 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_telemetryMutex);
        g_vehicleTelemetry = {};
        g_vehicleTelemetryMs = 0;
        g_hasPrevDerivChassis = false;
        g_hasPrevVelWorld = false;
        g_smoothGForceLatM = 0.0f;
        g_smoothGForceVertM = 0.0f;
        g_smoothGForceLonM = 0.0f;
        g_smoothLookToApexYaw = 0.0f;
        g_prevWheelsContact = -1;
        g_prevEngineGear = -99;
        g_lastLoggedCarModel[0] = '\0';
    }
    {
        std::lock_guard<std::mutex> lock(g_raceHudMutex);
        g_cachedCpMap = nullptr;
        g_cachedCpBlockCnt = 0;
        g_cachedCpCount = 0;
        g_cachedWpMap = nullptr;
        g_cachedWpBlockCnt = 0;
        g_cachedWaypointCount = 0;
        g_prevCpProgress = 0;
        g_lastCpCrossMs = 0;
    }
}

bool IsInstalled() {
    return g_installed.load(std::memory_order_relaxed);
}

bool IsInRace() {
    void* app = g_app.load(std::memory_order_relaxed);
    void* pg = nullptr;
    void* ed = nullptr;
    uint32_t menus = 0;
    if (!SafeReadEditorHeader(app, &pg, &ed, &menus)) {
        return false;
    }
    if (pg == nullptr || menus != 0) {
        return false;
    }
    if (ed != nullptr && !IsEditorTestDriveActive(pg, ed)) {
        return false;
    }
    return true;
}

bool IsInEditor() {
    return g_cachedInEditor.load(std::memory_order_relaxed);
}

EditorKind GetEditorKind() {
    return static_cast<EditorKind>(g_cachedEditorKind.load(std::memory_order_relaxed));
}

bool HasActiveMenus() {
    return g_cachedHasActiveMenus.load(std::memory_order_relaxed);
}

bool GetActiveEditorClassName(char* outBuf, size_t bufSize) {
    if (!outBuf || bufSize < 2) return false;
    std::lock_guard<std::mutex> lock(g_editorStateMutex);
    if (g_cachedEditorClassName[0] == '\0') {
        outBuf[0] = '\0';
        return false;
    }
    snprintf(outBuf, bufSize, "%s", g_cachedEditorClassName);
    return outBuf[0] != '\0';
}

bool GetPainterLiveState(PainterLiveState& outState) {
    std::lock_guard<std::mutex> lock(g_editorStateMutex);
    outState = g_painterLiveState;
    return outState.valid;
}

bool GetVehicleTelemetry(VehicleTelemetry& outTel) {
    std::lock_guard<std::mutex> lock(g_telemetryMutex);
    const uint64_t now = GetTickCount64();
    if (!g_vehicleTelemetry.valid || g_vehicleTelemetryMs == 0 || (now - g_vehicleTelemetryMs) > 400) {
        outTel = {};
        return false;
    }
    outTel = g_vehicleTelemetry;
    return true;
}

int SafeExtractMapWaypoints(void* app, void* pg, void* rootMap, uintptr_t exeBase, uintptr_t exeSize,
                            MapWaypoint* outPts, int maxPts, uint32_t* outBlocksCnt) {
    if (outBlocksCnt) *outBlocksCnt = 0;
    if (!outPts || maxPts <= 0 || !IsCanonAddr(rootMap) || exeBase == 0 || exeSize == 0) {
        return 0;
    }
    const uintptr_t exeEnd = exeBase + exeSize;
    int count = 0;

    __try {
        const char* mapB = static_cast<const char*>(rootMap);
        uint32_t blocksCnt = *reinterpret_cast<const uint32_t*>(mapB + OFF_MAP_BLOCKS_CNT);
        if (outBlocksCnt) *outBlocksCnt = blocksCnt;

        // Primary source: CGamePlaygroundResources compiled Landmarks array (blocks + items)
        void* pgRes = nullptr;
        if (IsCanonAddr(pg)) {
            void* cand = *reinterpret_cast<void* const*>(static_cast<const char*>(pg) + OFF_PG_RESOURCES);
            if (IsCanonAddr(cand) &&
                *reinterpret_cast<void* const*>(static_cast<const char*>(cand) + OFF_PGRES_MAP) == rootMap) {
                pgRes = cand;
            }
        }
        if (!pgRes && IsCanonAddr(app)) {
            void* arenaMgr = *reinterpret_cast<void* const*>(static_cast<const char*>(app) + OFF_APP_ARENA_MGR);
            if (IsCanonAddr(arenaMgr)) {
                void* cand = *reinterpret_cast<void* const*>(static_cast<const char*>(arenaMgr) + OFF_PG_RESOURCES);
                if (IsCanonAddr(cand) &&
                    *reinterpret_cast<void* const*>(static_cast<const char*>(cand) + OFF_PGRES_MAP) == rootMap) {
                    pgRes = cand;
                }
            }
        }

        if (pgRes) {
            const char* resB = static_cast<const char*>(pgRes);
            const char* lmArr = *reinterpret_cast<const char* const*>(resB + OFF_PGRES_LANDMARKS_PTR);
            uint32_t lmCnt = *reinterpret_cast<const uint32_t*>(resB + OFF_PGRES_LANDMARKS_CNT);
            if (IsCanonAddr(lmArr) && lmCnt > 0u && lmCnt < 2048u) {
                for (uint32_t i = 0; i < lmCnt && count < maxPts; ++i) {
                    const char* lm = lmArr + static_cast<size_t>(i) * STRIDE_LANDMARK;
                    uint32_t flags = *reinterpret_cast<const uint32_t*>(lm + OFF_LM_FLAGS);
                    const bool isFin = (flags & 0x100u) != 0u;
                    const bool isCp  = (flags & 0x80u) != 0u;
                    if (!isFin && !isCp) continue;

                    const float* p = reinterpret_cast<const float*>(lm + OFF_LM_POS);
                    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
                    if (std::fabs(p[0]) > 100000.0f || std::fabs(p[1]) > 100000.0f || std::fabs(p[2]) > 100000.0f) continue;

                    outPts[count].x = p[0];
                    outPts[count].y = p[1];
                    outPts[count].z = p[2];
                    outPts[count].order = *reinterpret_cast<const int32_t*>(lm + OFF_LM_ORDER);
                    outPts[count].isFinish = isFin ? 1 : 0;
                    outPts[count].isCp     = isCp ? 1 : 0;
                    ++count;
                }
            }
        }

        // Fallback: CGameCtnChallenge Blocks (grid center) when Landmarks array wasn't populated
        if (count == 0) {
            float sqSize = 32.0f;
            float sqHeight = 8.0f;
            if (*reinterpret_cast<const uint32_t*>(mapB + OFF_MAP_GRID_MODE) == 0u) {
                float s = *reinterpret_cast<const float*>(mapB + OFF_MAP_GRID_SQ_SIZE);
                float h = *reinterpret_cast<const float*>(mapB + OFF_MAP_GRID_SQ_HEIGHT);
                if (std::isfinite(s) && s > 1.0f && s < 256.0f) sqSize = s;
                if (std::isfinite(h) && h > 1.0f && h < 256.0f) sqHeight = h;
            }
            void* const* blocksPtr = *reinterpret_cast<void* const* const*>(mapB + OFF_MAP_BLOCKS_PTR);
            if (IsCanonAddr(blocksPtr) && blocksCnt > 0u) {
                const uint32_t safeCnt = (blocksCnt < 20000u) ? blocksCnt : 20000u;
                for (uint32_t i = 0; i < safeCnt && count < maxPts; ++i) {
                    void* blk = blocksPtr[i];
                    if (!IsCanonAddr(blk)) continue;
                    const char* blkB = static_cast<const char*>(blk);
                    void* bInfo = *reinterpret_cast<void* const*>(blkB + OFF_BLOCK_INFO);
                    if (!IsCanonAddr(bInfo)) continue;
                    uint32_t wpType = *reinterpret_cast<const uint32_t*>(
                        static_cast<const char*>(bInfo) + OFF_BLOCKINFO_WAYPOINT_TYPE);
                    if (wpType != 1u && wpType != 2u && wpType != 3u) continue;
                    uint32_t cx = *reinterpret_cast<const uint32_t*>(blkB + OFF_BLOCK_COORD_X);
                    uint32_t cy = *reinterpret_cast<const uint32_t*>(blkB + OFF_BLOCK_COORD_X + 4);
                    uint32_t cz = *reinterpret_cast<const uint32_t*>(blkB + OFF_BLOCK_COORD_X + 8);
                    if (cx > 1000u || cy > 1000u || cz > 1000u) continue;

                    outPts[count].x = (static_cast<float>(cx) + 0.5f) * sqSize;
                    outPts[count].y = static_cast<float>(cy) * sqHeight;
                    outPts[count].z = (static_cast<float>(cz) + 0.5f) * sqSize;
                    outPts[count].order = 0;
                    outPts[count].isFinish = (wpType == 1u || wpType == 3u) ? 1 : 0;
                    outPts[count].isCp     = (wpType == 2u) ? 1 : 0;
                    ++count;
                }
            }
        }
        (void)exeEnd;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        count = 0;
    }
    return count;
}

bool GetRaceHudData(RaceHudData& outData) {
    outData = {};
    void* app = g_app.load(std::memory_order_relaxed);
    const uintptr_t exeBase = g_exeBase.load(std::memory_order_relaxed);
    const uintptr_t exeSize = g_exeSize.load(std::memory_order_relaxed);
    if (!app || exeBase == 0 || exeSize == 0) {
        return false;
    }

    void* pg = nullptr;
    void* rootMap = nullptr;
    void* player = nullptr;
    uint32_t activeMenus = 0;
    uint32_t inGameMenuFlags = 0;
    if (!SafeReadRaceHudPtrs(app, exeBase, exeSize, &pg, &rootMap, &player, &activeMenus, &inGameMenuFlags) || !pg) {
        std::lock_guard<std::mutex> lock(g_raceHudMutex);
        g_prevCpProgress = 0;
        return false;
    }

    void* tmPlayer = (player && SafeObjectHasClassId(player, CLSID_CTrackManiaPlayer, exeBase, exeSize))
        ? player : nullptr;

    std::lock_guard<std::mutex> lock(g_raceHudMutex);
    if (!SafeReadRaceHudSnapshot(pg, rootMap, tmPlayer, activeMenus, inGameMenuFlags,
                                 exeBase, exeSize,
                                 g_cachedCpMap, g_cachedCpBlockCnt, g_cachedCpCount,
                                 &outData)) {
        outData = {};
        return false;
    }

    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId() && (GetAsyncKeyState(VK_TAB) & 0x8000) != 0) {
        outData.tabScoreboardHeld = true;
        outData.isCleanRacing = false;
    }

    const uint64_t nowMs = GetTickCount64();
    const int32_t progressKey = (outData.curCpIndex > 0)
        ? (outData.curLap * 1024 + outData.curCpIndex)
        : 0;
    if (progressKey > 0 && progressKey != g_prevCpProgress) {
        g_lastCpCrossMs = nowMs;
    } else if (outData.raceState == 0 && outData.curCpIndex == 0 && outData.curRaceTimeMs <= 0) {
        g_lastCpCrossMs = 0;
    }
    g_prevCpProgress = progressKey;
    outData.lastCpCrossMs = g_lastCpCrossMs;

    if (outData.valid && IsCanonAddr(rootMap)) {
        if (rootMap != g_cachedWpMap || g_cachedCpBlockCnt != g_cachedWpBlockCnt) {
            uint32_t blkCnt = 0;
            g_cachedWaypointCount = SafeExtractMapWaypoints(
                app, pg, rootMap, exeBase, exeSize,
                g_cachedWaypoints, kMaxCachedWaypoints, &blkCnt);
            g_cachedWpMap = rootMap;
            g_cachedWpBlockCnt = blkCnt;
        }

        if (g_cachedWaypointCount > 0) {
            GmIso4 ch{};
            bool hasCh = false;
            {
                std::lock_guard<std::mutex> cLock(g_chassisMutex);
                if (g_carChassisMs != 0 && (nowMs - g_carChassisMs) < 350) {
                    ch = g_carChassis;
                    hasCh = true;
                }
            }
            if (hasCh) {
                const Vec3 carLeft = Normalize({ ch.xx, ch.yx, ch.zx }, { 1.0f, 0.0f, 0.0f });
                const Vec3 carDir  = Normalize({ ch.xz, ch.yz, ch.zz }, { 0.0f, 0.0f, 1.0f });
                const Vec3 carPos{ ch.tx, ch.ty, ch.tz };

                int cpNodes = 0;
                int finNodes = 0;
                int32_t cpOrders[kMaxCachedWaypoints] = {};
                for (int i = 0; i < g_cachedWaypointCount; ++i) {
                    if (g_cachedWaypoints[i].isCp) {
                        cpOrders[cpNodes++] = g_cachedWaypoints[i].order;
                    }
                    if (g_cachedWaypoints[i].isFinish) {
                        ++finNodes;
                    }
                }

                // Collect sorted unique checkpoint order numbers if defined by map
                int uniqueOrdCount = 0;
                int32_t uniqueOrds[kMaxCachedWaypoints] = {};
                if (cpNodes > 0) {
                    std::sort(cpOrders, cpOrders + cpNodes);
                    for (int i = 0; i < cpNodes; ++i) {
                        if (uniqueOrdCount == 0 || cpOrders[i] != uniqueOrds[uniqueOrdCount - 1]) {
                            uniqueOrds[uniqueOrdCount++] = cpOrders[i];
                        }
                    }
                }
                const bool useOrderedCps = (uniqueOrdCount >= 2);
                const bool wantFinish = (finNodes > 0) &&
                    ((outData.totalCheckpoints <= 0 && cpNodes == 0) ||
                     (outData.totalCheckpoints > 0 && outData.curCpIndex >= outData.totalCheckpoints));

                int bestIdx = -1;
                float bestScore = 1e30f;

                if (wantFinish) {
                    for (int i = 0; i < g_cachedWaypointCount; ++i) {
                        if (!g_cachedWaypoints[i].isFinish) continue;
                        const float dx = g_cachedWaypoints[i].x - carPos.x;
                        const float dy = g_cachedWaypoints[i].y - carPos.y;
                        const float dz = g_cachedWaypoints[i].z - carPos.z;
                        const float d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 < bestScore) {
                            bestScore = d2;
                            bestIdx = i;
                        }
                    }
                } else if (cpNodes > 0) {
                    if (useOrderedCps) {
                        const int ordIdx = std::clamp(outData.curCpIndex, 0, uniqueOrdCount - 1);
                        const int32_t targetOrder = uniqueOrds[ordIdx];
                        for (int i = 0; i < g_cachedWaypointCount; ++i) {
                            if (!g_cachedWaypoints[i].isCp || g_cachedWaypoints[i].order != targetOrder) continue;
                            const float dx = g_cachedWaypoints[i].x - carPos.x;
                            const float dy = g_cachedWaypoints[i].y - carPos.y;
                            const float dz = g_cachedWaypoints[i].z - carPos.z;
                            const float d2 = dx * dx + dy * dy + dz * dz;
                            if (d2 < bestScore) {
                                bestScore = d2;
                                bestIdx = i;
                            }
                        }
                    }
                    if (bestIdx < 0) {
                        // Unordered fallback: prefer closest CP >= 14m away (or ahead of car)
                        for (int pass = 0; pass < 2 && bestIdx < 0; ++pass) {
                            bestScore = 1e30f;
                            for (int i = 0; i < g_cachedWaypointCount; ++i) {
                                if (!g_cachedWaypoints[i].isCp) continue;
                                const float dx = g_cachedWaypoints[i].x - carPos.x;
                                const float dy = g_cachedWaypoints[i].y - carPos.y;
                                const float dz = g_cachedWaypoints[i].z - carPos.z;
                                const float d2 = dx * dx + dy * dy + dz * dz;
                                if (pass == 0 && d2 < (14.0f * 14.0f)) continue;
                                const float fwdDot = dx * carDir.x + dy * carDir.y + dz * carDir.z;
                                const float penalty = (pass == 0 && fwdDot < -4.0f) ? 4.0f : 1.0f;
                                if (d2 * penalty < bestScore) {
                                    bestScore = d2 * penalty;
                                    bestIdx = i;
                                }
                            }
                        }
                    }
                }

                if (bestIdx >= 0) {
                    const MapWaypoint& wp = g_cachedWaypoints[bestIdx];
                    const float dx = wp.x - carPos.x;
                    const float dy = wp.y - carPos.y;
                    const float dz = wp.z - carPos.z;
                    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    const float fwdDot = dx * carDir.x + dy * carDir.y + dz * carDir.z;
                    const float rightDot = -(dx * carLeft.x + dy * carLeft.y + dz * carLeft.z);
                    outData.hasCompassTarget = true;
                    outData.compassTargetIsFinish = (wp.isFinish != 0);
                    outData.compassBearingRad = std::atan2(rightDot, fwdDot);
                    outData.compassDistMeters = std::isfinite(dist) ? dist : 0.0f;
                    outData.compassDeltaY = std::isfinite(dy) ? dy : 0.0f;
                }
            }
        }
    }

    return outData.valid;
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
    if (IsInRace() || OpenXRManager::Get().IsEditorWorldPickActive()) {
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

bool GetActiveCarProfileKey(char* outBuf, size_t bufSize, char* outLegacyFallback, size_t fallbackSize) {
    if (outLegacyFallback && fallbackSize > 0) outLegacyFallback[0] = '\0';
    if (!outBuf || bufSize < 2) return false;
    outBuf[0] = '\0';

    char legacy[128] = {};
    bool hasLegacy = GetActiveModeKey(legacy, sizeof(legacy));
    if (hasLegacy && outLegacyFallback && fallbackSize > 1) {
        snprintf(outLegacyFallback, fallbackSize, "%s", legacy);
    }

    auto isGenericCar = [](const char* s) -> bool {
        return !s || s[0] == '\0' ||
               _stricmp(s, "Unassigned") == 0 ||
               _stricmp(s, "Default") == 0 ||
               _stricmp(s, "None") == 0 ||
               _stricmp(s, "ManiaPlanet") == 0 ||
               _stricmp(s, "CarCommon") == 0 ||
               _stricmp(s, "Vehicle") == 0 ||
               _stricmp(s, "MainBody") == 0;
    };

    if (IsInRace()) {
        char liveModel[64] = {};
        {
            std::lock_guard<std::mutex> lock(g_telemetryMutex);
            const uint64_t now = GetTickCount64();
            if (g_vehicleTelemetry.valid && g_vehicleTelemetryMs != 0 && (now - g_vehicleTelemetryMs) < 1500) {
                snprintf(liveModel, sizeof(liveModel), "%s", g_vehicleTelemetry.carModelName);
            }
        }
        if (!isGenericCar(liveModel)) {
            snprintf(outBuf, bufSize, "Car_%s", liveModel);
            return true;
        }
    }

    void* app = g_app.load(std::memory_order_relaxed);
    if (app) {
        char loadedTitle[96] = {};
        char mapTitle[96] = {};
        char vehicle[64] = {};
        char coll[64] = {};
        bool hasMap = false;
        if (SafeReadModeComponents(app,
                                   loadedTitle, sizeof(loadedTitle),
                                   mapTitle, sizeof(mapTitle),
                                   vehicle, sizeof(vehicle),
                                   coll, sizeof(coll),
                                   &hasMap) &&
            !isGenericCar(vehicle)) {
            snprintf(outBuf, bufSize, "Car_%s", vehicle);
            return true;
        }
    }

    if (hasLegacy) {
        snprintf(outBuf, bufSize, "%s", legacy);
        return true;
    }
    return false;
}

} // namespace GameHooks
