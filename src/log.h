#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace VRLog {

inline std::mutex& GetLogMutex() {
    static std::mutex mtx;
    return mtx;
}

inline const char* GetLogPath() {
    static char s_path[MAX_PATH] = {};
    static bool s_init = false;
    if (!s_init) {
        char userProfile[MAX_PATH] = {};
        DWORD len = GetEnvironmentVariableA("USERPROFILE", userProfile, MAX_PATH);
        if (len > 0 && len < MAX_PATH - 40) {
            snprintf(s_path, sizeof(s_path), "%s\\Documents\\Maniaplanet\\vr_mod.log", userProfile);
        } else {
            snprintf(s_path, sizeof(s_path), "vr_mod.log");
        }
        s_init = true;
    }
    return s_path;
}

inline void ResetLogFile() {
    std::lock_guard<std::mutex> lock(GetLogMutex());
    FILE* f = nullptr;
    fopen_s(&f, GetLogPath(), "w");
    if (f) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        fprintf(f, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] === Trackmania 2 OpenXR VR Mod Log ===\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        fclose(f);
    }
}

inline void WriteLog(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(GetLogMutex());

    char procPath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, procPath, MAX_PATH);
    const char* procName = strrchr(procPath, '\\');
    procName = procName ? procName + 1 : procPath;
    DWORD pid = GetCurrentProcessId();

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char msg[1024] = {};
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char fullBuf[1400] = {};
    snprintf(fullBuf, sizeof(fullBuf), "[%02u:%02u:%02u.%03u][VR-Mod][%s:%lu] %s\n",
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, procName, pid, msg);

    OutputDebugStringA(fullBuf);

    FILE* f = nullptr;
    fopen_s(&f, GetLogPath(), "a");
    if (f) {
        fputs(fullBuf, f);
        fclose(f);
    }
}

} // namespace VRLog

#define LOG(fmt, ...) ::VRLog::WriteLog(fmt, ##__VA_ARGS__)
