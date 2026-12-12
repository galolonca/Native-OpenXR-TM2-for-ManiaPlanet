#include "d3d11_hook.h"
#include "openxr_manager.h"
#include "game_hooks.h"
#include "xinput_hook.h"
#include "vr_config.h"
#include "vr_settings_ui.h"
#include "log.h"
#include "MinHook.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <unordered_map>

typedef HRESULT(WINAPI* PFN_Present)(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags);
typedef HRESULT(WINAPI* PFN_SetFullscreenState)(IDXGISwapChain* pSwapChain, BOOL Fullscreen, IDXGIOutput* pTarget);
typedef HRESULT(WINAPI* PFN_ResizeBuffers)(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags);
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreatePixelShader)(ID3D11Device* pDevice, const void* pShaderBytecode, SIZE_T BytecodeLength, ID3D11ClassLinkage* pClassLinkage, ID3D11PixelShader** ppPixelShader);
typedef void(STDMETHODCALLTYPE* PFN_PSSetShader)(ID3D11DeviceContext* pContext, ID3D11PixelShader* pPixelShader, ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances);
typedef void(STDMETHODCALLTYPE* PFN_DrawIndexed)(ID3D11DeviceContext* pContext, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation);
typedef void(STDMETHODCALLTYPE* PFN_Draw)(ID3D11DeviceContext* pContext, UINT VertexCount, UINT StartVertexLocation);
typedef void(STDMETHODCALLTYPE* PFN_DrawIndexedInstanced)(ID3D11DeviceContext* pContext, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation);
typedef void(STDMETHODCALLTYPE* PFN_DrawInstanced)(ID3D11DeviceContext* pContext, UINT VertexCountPerInstance, UINT InstanceCount, UINT StartVertexLocation, UINT StartInstanceLocation);
typedef void(STDMETHODCALLTYPE* PFN_OMSetBlendState)(ID3D11DeviceContext* pContext, ID3D11BlendState* pBlendState, const FLOAT BlendFactor[4], UINT SampleMask);
typedef void(STDMETHODCALLTYPE* PFN_ClearState)(ID3D11DeviceContext* pContext);

static PFN_Present g_originalPresent = nullptr;
static PFN_SetFullscreenState g_originalSetFullscreenState = nullptr;
static PFN_ResizeBuffers g_originalResizeBuffers = nullptr;
static PFN_CreatePixelShader g_originalCreatePixelShader = nullptr;
static PFN_PSSetShader g_originalPSSetShader = nullptr;
static PFN_DrawIndexed g_originalDrawIndexed = nullptr;
static PFN_Draw g_originalDraw = nullptr;
static PFN_DrawIndexedInstanced g_originalDrawIndexedInstanced = nullptr;
static PFN_DrawInstanced g_originalDrawInstanced = nullptr;
static PFN_OMSetBlendState g_originalOMSetBlendState = nullptr;
static PFN_ClearState g_originalClearState = nullptr;

static std::atomic<bool> g_hooksInstalled{ false };
static std::atomic<bool> g_modInitialized{ false };
static std::atomic<bool> g_loggedPreventFullscreen{ false };
static std::atomic<IDXGISwapChain*> g_gameSwapChain{ nullptr };
static INIT_ONCE g_mhInitOnce = INIT_ONCE_STATIC_INIT;
static INIT_ONCE g_hookDevOnce = INIT_ONCE_STATIC_INIT;
static INIT_ONCE g_hookCtxOnce = INIT_ONCE_STATIC_INIT;

static ID3D11Device* g_cachedDevice = nullptr;
static ID3D11DeviceContext* g_cachedContext = nullptr;

static thread_local bool t_inOpenXRCall = false;
static thread_local bool t_inPresent = false;

namespace {

enum class CarGlassKind : uint8_t {
    None = 0,
    Pass1 = 1,
    Pass2 = 2
};

struct CarGlassShaderInfo {
    CarGlassKind kind = CarGlassKind::None;
    UINT fresnelSlot = 0;
};

constexpr size_t kMaxThreadContexts = 4;
struct ThreadContextShaderSlot {
    ID3D11DeviceContext* ctx = nullptr;
    CarGlassShaderInfo info{};
};
struct ThreadContextTracker {
    ThreadContextShaderSlot slots[kMaxThreadContexts] = {};
    size_t nextEvict = 0;
};

static SRWLOCK g_glassMapLock = SRWLOCK_INIT;
static std::unordered_map<ID3D11PixelShader*, CarGlassShaderInfo> g_carGlassPSMap;
static std::atomic<bool> g_hasCarGlassShaders{ false };
static std::atomic<uint32_t> g_glassPass1Detected{ 0 };
static std::atomic<uint32_t> g_glassPass2Detected{ 0 };
static std::atomic<bool> g_loggedGlassHidden{ false };

static thread_local ThreadContextTracker t_ctxTracker;

inline uint32_t ReadU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline uint16_t ReadU16(const uint8_t* p) {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline bool RdefStringEquals(const uint8_t* rdef, uint32_t rdefSize, uint32_t strOff, const char* target) {
    if (!target || strOff >= rdefSize) return false;
    const size_t tLen = std::strlen(target);
    if (strOff + tLen >= rdefSize) return false;
    return std::memcmp(rdef + strOff, target, tLen + 1) == 0;
}

bool ClassifyCarGlassPixelShader(const void* bytecode, SIZE_T len, CarGlassKind& outKind, UINT& outFresnelSlot) {
    outKind = CarGlassKind::None;
    outFresnelSlot = 0;
    if (!bytecode || len < 36) return false;

    const auto* bytes = static_cast<const uint8_t*>(bytecode);
    if (std::memcmp(bytes, "DXBC", 4) != 0) return false;

    const uint32_t ver1 = ReadU32(bytes + 20);
    const uint32_t totalSize = ReadU32(bytes + 24);
    const uint32_t chunkCount = ReadU32(bytes + 28);
    if (ver1 != 1 || totalSize < 36 || totalSize > len || chunkCount == 0 || chunkCount > 64) {
        return false;
    }
    if (32u + chunkCount * 4u > totalSize) return false;

    for (uint32_t ci = 0; ci < chunkCount; ++ci) {
        const uint32_t off = ReadU32(bytes + 32u + ci * 4u);
        if (off > totalSize - 8u) continue;
        if (std::memcmp(bytes + off, "RDEF", 4) != 0) continue;

        const uint32_t rdefSize = ReadU32(bytes + off + 4u);
        if (rdefSize < 28u || rdefSize > totalSize - (off + 8u)) return false;

        const uint8_t* rdef = bytes + off + 8u;
        const uint32_t cbCount  = ReadU32(rdef + 0);
        const uint32_t cbOffset = ReadU32(rdef + 4);
        const uint32_t rbCount  = ReadU32(rdef + 8);
        const uint32_t rbOffset = ReadU32(rdef + 12);
        const uint16_t version  = ReadU16(rdef + 16);
        const uint16_t progType = ReadU16(rdef + 18);

        if (progType != 0xFFFFu) return false; // Pixel shaders only

        bool hasTranslucent = false;
        bool hasFresnel = false;
        UINT fresnelSlot = 0;

        const uint32_t rbStride = (version >= 0x0501u) ? 40u : 32u;
        const uint32_t clampedRb = (std::min)(rbCount, 256u);
        if (rbOffset <= rdefSize) {
            for (uint32_t j = 0; j < clampedRb; ++j) {
                const uint32_t ro = rbOffset + j * rbStride;
                if (ro > rdefSize || rdefSize - ro < 32u) break;
                const uint32_t rnOff = ReadU32(rdef + ro + 0);
                const uint32_t rtype = ReadU32(rdef + ro + 4);
                const uint32_t bindPt = ReadU32(rdef + ro + 20);
                if (rtype == 2u) { // D3D_SIT_TEXTURE
                    if (RdefStringEquals(rdef, rdefSize, rnOff, "TMapTranslucent")) {
                        hasTranslucent = true;
                    } else if (RdefStringEquals(rdef, rdefSize, rnOff, "TMapFresnel")) {
                        hasFresnel = true;
                        fresnelSlot = bindPt;
                    }
                }
            }
        }

        if (hasTranslucent && hasFresnel && fresnelSlot < 16u) {
            outKind = CarGlassKind::Pass1;
            outFresnelSlot = fresnelSlot;
            return true;
        }

        if (!hasTranslucent && cbOffset <= rdefSize) {
            const uint32_t varStride = (version >= 0x0500u) ? 40u : 24u;
            const uint32_t clampedCb = (std::min)(cbCount, 64u);
            for (uint32_t j = 0; j < clampedCb; ++j) {
                const uint32_t co = cbOffset + j * 24u;
                if (co > rdefSize || rdefSize - co < 24u) break;
                const uint32_t varCnt = (std::min)(ReadU32(rdef + co + 4u), 256u);
                const uint32_t varOffset = ReadU32(rdef + co + 8u);
                if (varOffset > rdefSize) continue;
                for (uint32_t k = 0; k < varCnt; ++k) {
                    const uint32_t vo = varOffset + k * varStride;
                    if (vo > rdefSize || rdefSize - vo < 24u) break;
                    const uint32_t vnOff = ReadU32(rdef + vo + 0);
                    if (RdefStringEquals(rdef, rdefSize, vnOff, "g_GbxDraw_TmCarGlass") ||
                        RdefStringEquals(rdef, rdefSize, vnOff, "GbxTmCarGlassP2S1")) {
                        outKind = CarGlassKind::Pass2;
                        outFresnelSlot = 0;
                        return true;
                    }
                }
            }
        }
        return false;
    }
    return false;
}

inline CarGlassShaderInfo GetContextPixelShaderInfo(ID3D11DeviceContext* ctx) {
    if (!ctx) return {};
    for (size_t i = 0; i < kMaxThreadContexts; ++i) {
        if (t_ctxTracker.slots[i].ctx == ctx) {
            return t_ctxTracker.slots[i].info;
        }
    }
    return {};
}

inline void SetContextPixelShaderInfo(ID3D11DeviceContext* ctx, CarGlassShaderInfo info) {
    if (!ctx) return;
    for (size_t i = 0; i < kMaxThreadContexts; ++i) {
        if (t_ctxTracker.slots[i].ctx == ctx) {
            t_ctxTracker.slots[i].info = info;
            return;
        }
    }
    for (size_t i = 0; i < kMaxThreadContexts; ++i) {
        if (!t_ctxTracker.slots[i].ctx) {
            t_ctxTracker.slots[i].ctx = ctx;
            t_ctxTracker.slots[i].info = info;
            return;
        }
    }
    const size_t slot = t_ctxTracker.nextEvict++ % kMaxThreadContexts;
    t_ctxTracker.slots[slot].ctx = ctx;
    t_ctxTracker.slots[slot].info = info;
}

template <typename DrawFn>
void ExecuteWithCarGlassFilter(ID3D11DeviceContext* ctx, DrawFn&& drawFn) {
    if (!ctx || D3D11Hook::IsInOpenXRCall() ||
        !GetDisableCarGlassReflectionsAtomic().load(std::memory_order_relaxed) ||
        !OpenXRManager::Get().IsInitialized() ||
        !GameHooks::IsInRace()) {
        drawFn();
        return;
    }

    const int preset = GetActivePresetAtomic().load(std::memory_order_relaxed);
    if (preset < 0 || preset > 3) {
        // Keep full car windows & reflections in Game Cam Default (3rd-person, preset 4)
        drawFn();
        return;
    }

    const CarGlassShaderInfo info = GetContextPixelShaderInfo(ctx);
    if (info.kind == CarGlassKind::None) {
        drawFn();
        return;
    }

    // Skip both CarGlass Pass1 (tint/Fresnel) and Pass2 (reflections/glare) in Cockpit/Hood modes
    if (!g_loggedGlassHidden.exchange(true, std::memory_order_relaxed)) {
        LOG("Disabled car window glass rendering in Cockpit/Hood VR mode (preset=%d, skipped CarGlass Pass1 & Pass2)", preset);
    }
}

HRESULT STDMETHODCALLTYPE Hooked_CreatePixelShader(ID3D11Device* dev, const void* pShaderBytecode, SIZE_T BytecodeLength,
                                                  ID3D11ClassLinkage* pClassLinkage, ID3D11PixelShader** ppPixelShader) {
    HRESULT hr = g_originalCreatePixelShader(dev, pShaderBytecode, BytecodeLength, pClassLinkage, ppPixelShader);
    if (SUCCEEDED(hr) && ppPixelShader && *ppPixelShader && !D3D11Hook::IsInOpenXRCall()) {
        CarGlassKind kind = CarGlassKind::None;
        UINT fresnelSlot = 0;
        const bool isGlass = ClassifyCarGlassPixelShader(pShaderBytecode, BytecodeLength, kind, fresnelSlot);

        AcquireSRWLockExclusive(&g_glassMapLock);
        if (isGlass && kind != CarGlassKind::None) {
            g_carGlassPSMap[*ppPixelShader] = { kind, fresnelSlot };
            ReleaseSRWLockExclusive(&g_glassMapLock);
            g_hasCarGlassShaders.store(true, std::memory_order_release);

            if (kind == CarGlassKind::Pass1) {
                uint32_t n = g_glassPass1Detected.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 2) {
                    LOG("Detected CarGlass Pass1 pixel shader #%u (%p, TMapFresnel=t%u)", n, *ppPixelShader, fresnelSlot);
                }
            } else {
                uint32_t n = g_glassPass2Detected.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 2) {
                    LOG("Detected CarGlass Pass2 reflection pixel shader #%u (%p)", n, *ppPixelShader);
                }
            }
        } else {
            // Erase any reused heap address so non-glass shaders are never misclassified
            g_carGlassPSMap.erase(*ppPixelShader);
            ReleaseSRWLockExclusive(&g_glassMapLock);
        }
    }
    return hr;
}

void STDMETHODCALLTYPE Hooked_PSSetShader(ID3D11DeviceContext* ctx, ID3D11PixelShader* pPixelShader,
                                         ID3D11ClassInstance* const* ppClassInstances, UINT NumClassInstances) {
    g_originalPSSetShader(ctx, pPixelShader, ppClassInstances, NumClassInstances);
    if (!ctx) return;
    if (!pPixelShader || !g_hasCarGlassShaders.load(std::memory_order_acquire)) {
        SetContextPixelShaderInfo(ctx, {});
        return;
    }

    CarGlassShaderInfo found{};
    AcquireSRWLockShared(&g_glassMapLock);
    auto it = g_carGlassPSMap.find(pPixelShader);
    if (it != g_carGlassPSMap.end()) {
        found = it->second;
    }
    ReleaseSRWLockShared(&g_glassMapLock);
    SetContextPixelShaderInfo(ctx, found);
}

void STDMETHODCALLTYPE Hooked_ClearState(ID3D11DeviceContext* ctx) {
    g_originalClearState(ctx);
    SetContextPixelShaderInfo(ctx, {});
}

void STDMETHODCALLTYPE Hooked_DrawIndexed(ID3D11DeviceContext* ctx, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation) {
    ExecuteWithCarGlassFilter(ctx, [&]() {
        g_originalDrawIndexed(ctx, IndexCount, StartIndexLocation, BaseVertexLocation);
    });
}

void STDMETHODCALLTYPE Hooked_Draw(ID3D11DeviceContext* ctx, UINT VertexCount, UINT StartVertexLocation) {
    ExecuteWithCarGlassFilter(ctx, [&]() {
        g_originalDraw(ctx, VertexCount, StartVertexLocation);
    });
}

void STDMETHODCALLTYPE Hooked_DrawIndexedInstanced(ID3D11DeviceContext* ctx, UINT IndexCountPerInstance, UINT InstanceCount,
                                                     UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation) {
    ExecuteWithCarGlassFilter(ctx, [&]() {
        g_originalDrawIndexedInstanced(ctx, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
    });
}

void STDMETHODCALLTYPE Hooked_DrawInstanced(ID3D11DeviceContext* ctx, UINT VertexCountPerInstance, UINT InstanceCount,
                                            UINT StartVertexLocation, UINT StartInstanceLocation) {
    ExecuteWithCarGlassFilter(ctx, [&]() {
        g_originalDrawInstanced(ctx, VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation);
    });
}

bool HookVtableSlot(void** vtable, size_t index, void* detour, void** origOut, const char* name, bool critical) {
    void* target = vtable[index];
    MH_STATUS st = MH_CreateHook(target, detour, origOut);
    if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
        MH_EnableHook(target);
        LOG("Hooked %s (%p)", name, target);
        return true;
    }
    LOG("%s: Failed to hook %s (status=%d)", critical ? "ERROR" : "WARNING", name, static_cast<int>(st));
    return false;
}

class ScopedFlag {
public:
    explicit ScopedFlag(bool& flag) : m_flag(flag), m_prev(flag) {
        m_flag = true;
    }
    ~ScopedFlag() {
        m_flag = m_prev;
    }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
private:
    bool& m_flag;
    bool m_prev;
};

void STDMETHODCALLTYPE Hooked_OMSetBlendState(ID3D11DeviceContext* ctx, ID3D11BlendState* pBlendState,
                                              const FLOAT BlendFactor[4], UINT SampleMask) {
    if (OpenXRManager::Get().IsCapturingUIOnThisThread(ctx)) {
        ID3D11BlendState* uiState = OpenXRManager::Get().GetUIBlendState(pBlendState);
        if (uiState) {
            g_originalOMSetBlendState(ctx, uiState, BlendFactor, SampleMask);
            return;
        }
    }
    g_originalOMSetBlendState(ctx, pBlendState, BlendFactor, SampleMask);
}

BOOL CALLBACK HookDeviceOnceCallback(PINIT_ONCE, PVOID param, PVOID*) {
    auto* dev = static_cast<ID3D11Device*>(param);
    if (!dev) return TRUE;

    void** vtable = *reinterpret_cast<void***>(dev);
    HookVtableSlot(vtable, 15, reinterpret_cast<void*>(Hooked_CreatePixelShader),
                   reinterpret_cast<void**>(&g_originalCreatePixelShader),
                   "ID3D11Device::CreatePixelShader", false);
    return TRUE;
}

BOOL CALLBACK HookContextOnceCallback(PINIT_ONCE, PVOID param, PVOID*) {
    auto* ctx = static_cast<ID3D11DeviceContext*>(param);
    if (!ctx) return TRUE;

    void** vtable = *reinterpret_cast<void***>(ctx);
    HookVtableSlot(vtable, 9,   reinterpret_cast<void*>(Hooked_PSSetShader),
                   reinterpret_cast<void**>(&g_originalPSSetShader),
                   "ID3D11DeviceContext::PSSetShader", false);
    HookVtableSlot(vtable, 12,  reinterpret_cast<void*>(Hooked_DrawIndexed),
                   reinterpret_cast<void**>(&g_originalDrawIndexed),
                   "ID3D11DeviceContext::DrawIndexed", false);
    HookVtableSlot(vtable, 13,  reinterpret_cast<void*>(Hooked_Draw),
                   reinterpret_cast<void**>(&g_originalDraw),
                   "ID3D11DeviceContext::Draw", false);
    HookVtableSlot(vtable, 20,  reinterpret_cast<void*>(Hooked_DrawIndexedInstanced),
                   reinterpret_cast<void**>(&g_originalDrawIndexedInstanced),
                   "ID3D11DeviceContext::DrawIndexedInstanced", false);
    HookVtableSlot(vtable, 21,  reinterpret_cast<void*>(Hooked_DrawInstanced),
                   reinterpret_cast<void**>(&g_originalDrawInstanced),
                   "ID3D11DeviceContext::DrawInstanced", false);
    HookVtableSlot(vtable, 35,  reinterpret_cast<void*>(Hooked_OMSetBlendState),
                   reinterpret_cast<void**>(&g_originalOMSetBlendState),
                   "ID3D11DeviceContext::OMSetBlendState", false);
    HookVtableSlot(vtable, 110, reinterpret_cast<void*>(Hooked_ClearState),
                   reinterpret_cast<void**>(&g_originalClearState),
                   "ID3D11DeviceContext::ClearState", false);
    return TRUE;
}

void EnsureContextHookedFromSwapChain(IDXGISwapChain* pSwapChain) {
    if (!pSwapChain) return;
    ID3D11Device* device = nullptr;
    if (SUCCEEDED(pSwapChain->GetDevice(IID_PPV_ARGS(&device))) && device) {
        ID3D11DeviceContext* context = nullptr;
        device->GetImmediateContext(&context);
        D3D11Hook::OnDeviceCreated(device, context);
        if (context) {
            context->Release();
        }
        device->Release();
    }
}

} // namespace

static BOOL CALLBACK InitMinHookOnce(PINIT_ONCE, PVOID, PVOID*) {
    MH_STATUS st = MH_Initialize();
    LOG("MH_Initialize status=%d", static_cast<int>(st));
    return TRUE;
}

namespace D3D11Hook {

void OnDeviceCreated(ID3D11Device* device, ID3D11DeviceContext* immediateContext) {
    if (!IsGameProcess() || IsInOpenXRCall()) return;
    InitOnceExecuteOnce(&g_mhInitOnce, InitMinHookOnce, nullptr, nullptr);
    if (device) {
        InitOnceExecuteOnce(&g_hookDevOnce, HookDeviceOnceCallback, device, nullptr);
    }
    if (immediateContext) {
        InitOnceExecuteOnce(&g_hookCtxOnce, HookContextOnceCallback, immediateContext, nullptr);
    }
}

bool IsGameProcess() {
    char procPath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, procPath, MAX_PATH);
    const char* procName = strrchr(procPath, '\\');
    procName = procName ? procName + 1 : procPath;

    return (_stricmp(procName, "ManiaPlanet.exe") == 0 ||
            _stricmp(procName, "ManiaPlanet32.exe") == 0);
}

bool IsInOpenXRCall() {
    return t_inOpenXRCall;
}

void CallOriginalOMSetBlendState(ID3D11DeviceContext* ctx, ID3D11BlendState* state, const FLOAT factor[4], UINT mask) {
    if (!ctx) return;
    if (g_originalOMSetBlendState) {
        g_originalOMSetBlendState(ctx, state, factor, mask);
    } else {
        ctx->OMSetBlendState(state, factor, mask);
    }
}

void EnsureModReady() {
    if (!IsGameProcess()) return;
    bool expected = false;
    if (g_modInitialized.compare_exchange_strong(expected, true)) {
        VRLog::ResetLogFile();
        LOG("Trackmania 2 Native OpenXR VR Mod attached (Zero Openplanet).");
        LoadVRConfig();
        GameHooks::Install();
        XInputHook::Install();
    }
}

static HRESULT WINAPI Hooked_Present(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    static ULONGLONG lastInitAttempt = 0;

    if (t_inPresent) {
        return g_originalPresent(pSwapChain, SyncInterval, Flags);
    }

    IDXGISwapChain* primaryChain = g_gameSwapChain.load(std::memory_order_acquire);
    if (primaryChain && pSwapChain != primaryChain) {
        return g_originalPresent(pSwapChain, SyncInterval, Flags);
    }

    ScopedFlag presentGuard(t_inPresent);

    DXGI_SWAP_CHAIN_DESC sd{};
    if (SUCCEEDED(pSwapChain->GetDesc(&sd))) {
        OpenXRManager::Get().SetGameSwapChain(pSwapChain, sd.OutputWindow);
    } else {
        OpenXRManager::Get().SetGameSwapChain(pSwapChain, nullptr);
    }

    if (!OpenXRManager::Get().IsInitialized()) {
        ULONGLONG now = GetTickCount64();
        if (now - lastInitAttempt >= 2000) {
            lastInitAttempt = now;
            LOG("Attempting OpenXR initialization...");
            ID3D11Device* device = nullptr;
            if (SUCCEEDED(pSwapChain->GetDevice(IID_PPV_ARGS(&device))) && device) {
                ID3D11DeviceContext* context = nullptr;
                device->GetImmediateContext(&context);
                if (context) {
                    OnDeviceCreated(device, context);
                    bool ok = false;
                    {
                        ScopedFlag xrGuard(t_inOpenXRCall);
                        ok = OpenXRManager::Get().Initialize(device, context);
                    }
                    if (ok) {
                        g_cachedDevice = device;
                        g_cachedContext = context;
                        g_cachedDevice->AddRef();
                        g_cachedContext->AddRef();
                    }
                    context->Release();
                }
                device->Release();
            } else {
                LOG("Failed to query ID3D11Device from SwapChain");
            }
        }
    }

    bool disableVsync = false;
    if (OpenXRManager::Get().IsInitialized()) {
        ID3D11Texture2D* backBuffer = nullptr;
        if (SUCCEEDED(pSwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer) {
            {
                ScopedFlag xrGuard(t_inOpenXRCall);
                OpenXRManager::Get().OnPresent(backBuffer, disableVsync);
            }
            backBuffer->Release();
        }
    } else {
        ID3D11Texture2D* backBuffer = nullptr;
        if (SUCCEEDED(pSwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer) {
            {
                ScopedFlag xrGuard(t_inOpenXRCall);
                VRSettingsUI::Get().TickFlatMode(pSwapChain, backBuffer);
            }
            backBuffer->Release();
        }
    }

    UINT effectiveSync = disableVsync ? 0u : SyncInterval;
    return g_originalPresent(pSwapChain, effectiveSync, Flags);
}

static HRESULT WINAPI Hooked_SetFullscreenState(IDXGISwapChain* pSwapChain, BOOL Fullscreen, IDXGIOutput* pTarget) {
    IDXGISwapChain* primaryChain = g_gameSwapChain.load(std::memory_order_acquire);
    if (!IsInOpenXRCall() && (!primaryChain || pSwapChain == primaryChain) &&
        Fullscreen && OpenXRManager::Get().ShouldPreventFullscreen()) {
        OpenXRManager::Get().NotifyFullscreenBlocked();
        if (!g_loggedPreventFullscreen.exchange(true, std::memory_order_relaxed)) {
            LOG("Blocked exclusive fullscreen transition so native VR resolution stays active in Borderless Windowed mode");
        }
        return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
    }
    return g_originalSetFullscreenState(pSwapChain, Fullscreen, pTarget);
}

static HRESULT WINAPI Hooked_ResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height,
                                           DXGI_FORMAT NewFormat, UINT SwapChainFlags) {
    IDXGISwapChain* primaryChain = g_gameSwapChain.load(std::memory_order_acquire);
    if (primaryChain && pSwapChain != primaryChain) {
        return g_originalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
    }

    LOG("Hooked_ResizeBuffers(%ux%u, fmt=%d)", Width, Height, static_cast<int>(NewFormat));
    {
        ScopedFlag xrGuard(t_inOpenXRCall);
        OpenXRManager::Get().OnResizeBuffers();
    }
    HRESULT hr = g_originalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
    if (FAILED(hr)) {
        LOG("ERROR: IDXGISwapChain::ResizeBuffers(%ux%u) failed (hr=0x%08X)", Width, Height, static_cast<unsigned int>(hr));
        if (OpenXRManager::Get().IsNativeVrResolutionActive()) {
            OpenXRManager::Get().DisableNativeVrResolutionRuntime();
        }
    } else {
        DXGI_SWAP_CHAIN_DESC sd{};
        if (SUCCEEDED(pSwapChain->GetDesc(&sd))) {
            OpenXRManager::Get().SetGameSwapChain(pSwapChain, sd.OutputWindow);
        }
    }
    return hr;
}

void OnSwapChainCreated(IDXGISwapChain* pSwapChain) {
    if (!IsGameProcess() || !pSwapChain || IsInOpenXRCall()) return;
    EnsureModReady();

    IDXGISwapChain* expectedChain = nullptr;
    if (g_gameSwapChain.compare_exchange_strong(expectedChain, pSwapChain, std::memory_order_release)) {
        DXGI_SWAP_CHAIN_DESC sd{};
        HWND hwnd = SUCCEEDED(pSwapChain->GetDesc(&sd)) ? sd.OutputWindow : nullptr;
        OpenXRManager::Get().SetGameSwapChain(pSwapChain, hwnd);
    }

    bool expected = false;
    if (!g_hooksInstalled.compare_exchange_strong(expected, true)) {
        return;
    }

    InitOnceExecuteOnce(&g_mhInitOnce, InitMinHookOnce, nullptr, nullptr);
    EnsureContextHookedFromSwapChain(pSwapChain);

    void** vtable = *reinterpret_cast<void***>(pSwapChain);
    void* pPresent = vtable[8];
    void* pSetFullscreenState = vtable[10];
    void* pResizeBuffers = vtable[13];

    if (MH_CreateHook(pPresent, reinterpret_cast<void*>(Hooked_Present),
                      reinterpret_cast<void**>(&g_originalPresent)) == MH_OK) {
        MH_EnableHook(pPresent);
        LOG("Hooked IDXGISwapChain::Present (%p)", pPresent);
    } else {
        LOG("ERROR: Failed to hook IDXGISwapChain::Present");
    }

    if (MH_CreateHook(pSetFullscreenState, reinterpret_cast<void*>(Hooked_SetFullscreenState),
                      reinterpret_cast<void**>(&g_originalSetFullscreenState)) == MH_OK) {
        MH_EnableHook(pSetFullscreenState);
        LOG("Hooked IDXGISwapChain::SetFullscreenState (%p)", pSetFullscreenState);
    } else {
        LOG("WARNING: Failed to hook IDXGISwapChain::SetFullscreenState");
    }

    if (MH_CreateHook(pResizeBuffers, reinterpret_cast<void*>(Hooked_ResizeBuffers),
                      reinterpret_cast<void**>(&g_originalResizeBuffers)) == MH_OK) {
        MH_EnableHook(pResizeBuffers);
        LOG("Hooked IDXGISwapChain::ResizeBuffers (%p)", pResizeBuffers);
    } else {
        LOG("ERROR: Failed to hook IDXGISwapChain::ResizeBuffers");
    }
}

void Shutdown(bool processTerminating) {
    g_gameSwapChain.store(nullptr, std::memory_order_release);
    if (!processTerminating) {
        XInputHook::Uninstall();
        GameHooks::Uninstall();
        if (g_hooksInstalled.exchange(false)) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
        }
        VRSettingsUI::Get().Shutdown();
        OpenXRManager::Get().Shutdown();
        g_hasCarGlassShaders.store(false, std::memory_order_release);
        AcquireSRWLockExclusive(&g_glassMapLock);
        g_carGlassPSMap.clear();
        ReleaseSRWLockExclusive(&g_glassMapLock);
        if (g_cachedContext) {
            g_cachedContext->Release();
            g_cachedContext = nullptr;
        }
        if (g_cachedDevice) {
            g_cachedDevice->Release();
            g_cachedDevice = nullptr;
        }
    }
}

} // namespace D3D11Hook
