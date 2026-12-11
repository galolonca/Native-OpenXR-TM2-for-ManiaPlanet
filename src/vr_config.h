#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

struct ModeCameraProfile {
    int presetIndex = 0; // 0=Cockpit LHD, 1=Cockpit RHD, 2=Cockpit Center, 3=Hood, 4=Game Cam Default
    float horizonLock = 0.00f;
    float offsetX[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float offsetY[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    float offsetZ[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
};

struct VRConfig {
    int configVersion = 2;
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
    bool enableControllers = true;
    float stickDeadzone = 0.06f;
    bool disableCarGlassReflections = true;
    bool showControllersInMenu = true;

    std::string activeProfileKey = "Default";
    std::map<std::string, ModeCameraProfile> modeProfiles;
    bool hadSavedProfilesOnLoad = false;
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
    fprintf(f, "enableControllers=%d\n", cfg.enableControllers ? 1 : 0);
    fprintf(f, "stickDeadzone=%.3f\n", cfg.stickDeadzone);
    fprintf(f, "disableCarGlassReflections=%d\n", cfg.disableCarGlassReflections ? 1 : 0);
    fprintf(f, "showControllersInMenu=%d\n", cfg.showControllersInMenu ? 1 : 0);
    GetDisableCarGlassReflectionsAtomic().store(cfg.disableCarGlassReflections, std::memory_order_relaxed);
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);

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
    }
    fclose(f);
}

inline void SaveVRConfig() {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    SaveVRConfigUnlocked(GetVRConfig());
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
    cfg.enableControllers = (GetPrivateProfileIntA("VR", "enableControllers", cfg.enableControllers ? 1 : 0, path) != 0);
    cfg.stickDeadzone = std::clamp(ReadIniFloat("VR", "stickDeadzone", cfg.stickDeadzone, path), 0.0f, 0.35f);
    cfg.disableCarGlassReflections = (GetPrivateProfileIntA("VR", "disableCarGlassReflections", cfg.disableCarGlassReflections ? 1 : 0, path) != 0);
    cfg.showControllersInMenu = (GetPrivateProfileIntA("VR", "showControllersInMenu", cfg.showControllersInMenu ? 1 : 0, path) != 0);

    if (loadedVersion < 2) {
        cfg.configVersion = 2;
        cfg.presetIndex = 0; // Cockpit LHD
        cfg.horizonLock = 0.00f;
        cfg.nearZ = 0.03f;
        cfg.offsetX = 0.0f;
        cfg.offsetY = 0.0f;
        cfg.offsetZ = 0.0f;
        cfg.nativeVrResolution = true;
        cfg.vrResolutionScale = 1.00f;
        cfg.enableControllers = true;
    } else {
        cfg.configVersion = 2;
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
        cfg.modeProfiles["Default"] = defProf;
    } else {
        const ModeCameraProfile& defProf = cfg.modeProfiles["Default"];
        cfg.presetIndex = std::clamp(defProf.presetIndex, 0, 4);
        cfg.horizonLock = std::clamp(defProf.horizonLock, 0.0f, 1.0f);
        cfg.offsetX = defProf.offsetX[cfg.presetIndex];
        cfg.offsetY = defProf.offsetY[cfg.presetIndex];
        cfg.offsetZ = defProf.offsetZ[cfg.presetIndex];
    }
    cfg.activeProfileKey = "Default";

    if (loadedVersion < 2) {
        SaveVRConfigUnlocked(cfg);
        LOG("Migrated VR config from v%d to v2 (Cockpit LHD + Native VR Resolution + Controllers)", loadedVersion);
    }
    GetDisableCarGlassReflectionsAtomic().store(cfg.disableCarGlassReflections, std::memory_order_relaxed);
    GetActivePresetAtomic().store(cfg.presetIndex, std::memory_order_relaxed);

    LOG("Loaded VR config from %s (mode=%d, preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f, nativeRes=%d@%.2fx, ctrl=%d, glassNoRefl=%d, profiles=%zu)",
        path, cfg.forceMode, cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock,
        cfg.nativeVrResolution ? 1 : 0, cfg.vrResolutionScale, cfg.enableControllers ? 1 : 0,
        cfg.disableCarGlassReflections ? 1 : 0, cfg.modeProfiles.size());
}

inline bool SwitchActiveModeProfile(const char* rawKey) {
    std::lock_guard<std::mutex> lock(GetVRConfigMutex());
    VRConfig& cfg = GetVRConfig();
    std::string key = SanitizeProfileKey(rawKey);
    if (key.empty() || key == cfg.activeProfileKey) {
        return false;
    }

    SyncActiveProfileFromConfigUnlocked(cfg);

    auto it = cfg.modeProfiles.find(key);
    if (it != cfg.modeProfiles.end()) {
        const ModeCameraProfile& prof = it->second;
        int p = std::clamp(prof.presetIndex, 0, 4);
        cfg.presetIndex = p;
        cfg.horizonLock = std::clamp(prof.horizonLock, 0.0f, 1.0f);
        cfg.offsetX = prof.offsetX[p];
        cfg.offsetY = prof.offsetY[p];
        cfg.offsetZ = prof.offsetZ[p];
        cfg.activeProfileKey = key;
        LOG("Loaded saved camera profile [%s]: preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f",
            key.c_str(), cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock);
    } else {
        ModeCameraProfile prof{};
        auto defIt = cfg.modeProfiles.find("Default");
        if (defIt != cfg.modeProfiles.end()) {
            prof.presetIndex = std::clamp(defIt->second.presetIndex, 0, 4);
            prof.horizonLock = std::clamp(defIt->second.horizonLock, 0.0f, 1.0f);
        } else {
            prof.presetIndex = std::clamp(cfg.presetIndex, 0, 4);
            prof.horizonLock = std::clamp(cfg.horizonLock, 0.0f, 1.0f);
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

        int p = prof.presetIndex;
        cfg.modeProfiles[key] = prof;
        cfg.presetIndex = p;
        cfg.horizonLock = prof.horizonLock;
        cfg.offsetX = prof.offsetX[p];
        cfg.offsetY = prof.offsetY[p];
        cfg.offsetZ = prof.offsetZ[p];
        cfg.activeProfileKey = key;
        SaveVRConfigUnlocked(cfg);
        LOG("Created new camera profile [%s]: preset=%d, off=(%.2f,%.2f,%.2f), horizon=%.2f",
            key.c_str(), cfg.presetIndex, cfg.offsetX, cfg.offsetY, cfg.offsetZ, cfg.horizonLock);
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
