#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstring>
#include <string>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include "openxr/openxr.h"
#include "openxr/openxr_platform.h"
#include "openxr/openxr_loader_negotiation.h"

#pragma comment(lib, "advapi32.lib")

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], len);
    return w;
}

static bool ExtractLibraryPath(const std::wstring& jsonPath, std::wstring& outDll) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, jsonPath.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) { fclose(f); return false; }
    std::string content(static_cast<size_t>(sz), '\0');
    fread(&content[0], 1, static_cast<size_t>(sz), f);
    fclose(f);

    size_t pos = content.find("\"library_path\"");
    if (pos == std::string::npos) return false;
    pos = content.find(':', pos);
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
    bool isAbs = (libWide.size() >= 2 && libWide[1] == L':') ||
                 (libWide.size() >= 2 && libWide[0] == L'\\' && libWide[1] == L'\\');
    if (isAbs) {
        outDll = libWide;
        return true;
    }
    size_t slash = jsonPath.find_last_of(L"\\/");
    std::wstring dir = (slash != std::wstring::npos) ? jsonPath.substr(0, slash + 1) : L"";
    if (libWide.size() >= 2 && libWide[0] == L'.' && (libWide[1] == L'\\' || libWide[1] == L'/')) {
        libWide = libWide.substr(2);
    }
    outDll = dir + libWide;
    return true;
}

int main() {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeStr = exePath;
    size_t dirSlash = exeStr.find_last_of(L"\\/");
    std::wstring proxyD3D11Path = (dirSlash != std::wstring::npos ? exeStr.substr(0, dirSlash + 1) : L"") + L"d3d11.dll";

    HMODULE hProxyD3D11 = LoadLibraryW(proxyD3D11Path.c_str());
    if (!hProxyD3D11) {
        printf("ERROR: Failed to preload proxy d3d11.dll from %ls (err=%lu)\n",
               proxyD3D11Path.c_str(), GetLastError());
        return 1;
    }
    FARPROC pD3D11On12 = GetProcAddress(hProxyD3D11, "D3D11On12CreateDevice");
    printf("Preloaded proxy d3d11.dll: %ls (D3D11On12CreateDevice=%p)\n",
           proxyD3D11Path.c_str(), pD3D11On12);
    if (!pD3D11On12) {
        printf("ERROR: Proxy d3d11.dll does not export D3D11On12CreateDevice!\n");
        FreeLibrary(hProxyD3D11);
        return 1;
    }

    std::wstring jsonPath;
    wchar_t envBuf[MAX_PATH] = {};
    DWORD envLen = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", envBuf, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH) {
        jsonPath = envBuf;
    } else {
        wchar_t regBuf[MAX_PATH] = {};
        DWORD sz = sizeof(regBuf);
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            if (RegQueryValueExW(hKey, L"ActiveRuntime", nullptr, nullptr, reinterpret_cast<LPBYTE>(regBuf), &sz) == ERROR_SUCCESS) {
                jsonPath = regBuf;
            }
            RegCloseKey(hKey);
        }
    }

    printf("ActiveRuntime JSON: %ls\n", jsonPath.empty() ? L"(none)" : jsonPath.c_str());

    std::wstring dllPath;
    if (!jsonPath.empty()) {
        ExtractLibraryPath(jsonPath, dllPath);
    }
    printf("Resolved Runtime DLL: %ls\n", dllPath.empty() ? L"(none)" : dllPath.c_str());

    HMODULE hMod = nullptr;
    if (!dllPath.empty()) {
        hMod = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!hMod) hMod = LoadLibraryW(dllPath.c_str());
    }
    if (!hMod) hMod = LoadLibraryW(L"openxr_loader.dll");
    if (!hMod) {
        printf("ERROR: Failed to load OpenXR runtime DLL (err=%lu)\n", GetLastError());
        FreeLibrary(hProxyD3D11);
        return 2;
    }

    auto getProc = reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(hMod, "xrGetInstanceProcAddr"));
    if (!getProc) {
        auto pfnNeg = reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(
            GetProcAddress(hMod, "xrNegotiateLoaderRuntimeInterface"));
        if (pfnNeg) {
            XrNegotiateLoaderInfo li{ XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION,
                                     sizeof(XrNegotiateLoaderInfo), 1, XR_CURRENT_LOADER_RUNTIME_VERSION,
                                     XR_MAKE_VERSION(1, 0, 0), XR_MAKE_VERSION(1, 0xFFFF, 0xFFFFFFFF) };
            XrNegotiateRuntimeRequest rr{ XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST, XR_RUNTIME_INFO_STRUCT_VERSION,
                                          sizeof(XrNegotiateRuntimeRequest) };
            if (XR_SUCCEEDED(pfnNeg(&li, &rr))) {
                getProc = rr.getInstanceProcAddr;
            }
        }
    }
    if (!getProc) {
        printf("ERROR: Failed to resolve xrGetInstanceProcAddr\n");
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 3;
    }

    PFN_xrCreateInstance pfnCreateInstance = nullptr;
    getProc(XR_NULL_HANDLE, "xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction*>(&pfnCreateInstance));
    if (!pfnCreateInstance) {
        printf("ERROR: xrCreateInstance not found\n");
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 4;
    }

    const char* ext = XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
    XrInstanceCreateInfo ci{ XR_TYPE_INSTANCE_CREATE_INFO };
    strcpy_s(ci.applicationInfo.applicationName, "TM2 VR OpenXR Self-Test");
    ci.applicationInfo.applicationVersion = 3;
    strcpy_s(ci.applicationInfo.engineName, "GameBox");
    ci.applicationInfo.engineVersion = 4;
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = 1;
    ci.enabledExtensionNames = &ext;

    XrInstance instance = XR_NULL_HANDLE;
    XrResult res = pfnCreateInstance(&ci, &instance);
    printf("xrCreateInstance: %d (instance=%p)\n", res, instance);
    if (XR_FAILED(res) || instance == XR_NULL_HANDLE) {
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 5;
    }

    PFN_xrGetSystem pfnGetSystem = nullptr;
    PFN_xrGetD3D11GraphicsRequirementsKHR pfnGetD3D11Req = nullptr;
    PFN_xrDestroyInstance pfnDestroyInstance = nullptr;
    getProc(instance, "xrGetSystem", reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetSystem));
    getProc(instance, "xrGetD3D11GraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetD3D11Req));
    getProc(instance, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&pfnDestroyInstance));

    XrSystemGetInfo sgi{ XR_TYPE_SYSTEM_GET_INFO };
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId sysId = XR_NULL_SYSTEM_ID;
    res = pfnGetSystem(instance, &sgi, &sysId);
    if (XR_FAILED(res)) {
        printf("ERROR: xrGetSystem failed: %d\n", res);
        pfnDestroyInstance(instance);
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 6;
    }
    printf("xrGetSystem: OK! systemId=%llu (Headset/Streamer connected)\n",
           static_cast<unsigned long long>(sysId));

    if (!pfnGetD3D11Req) {
        printf("ERROR: xrGetD3D11GraphicsRequirementsKHR not resolved\n");
        pfnDestroyInstance(instance);
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 7;
    }
    XrGraphicsRequirementsD3D11KHR req{ XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    res = pfnGetD3D11Req(instance, sysId, &req);
    printf("xrGetD3D11GraphicsRequirementsKHR: %d (minFeatureLevel=0x%X)\n",
           res, static_cast<unsigned>(req.minFeatureLevel));
    if (XR_FAILED(res)) {
        pfnDestroyInstance(instance);
        FreeLibrary(hMod);
        FreeLibrary(hProxyD3D11);
        return 8;
    }

    pfnDestroyInstance(instance);
    FreeLibrary(hMod);
    FreeLibrary(hProxyD3D11);
    printf("OpenXR self-test passed!\n");
    return 0;
}
