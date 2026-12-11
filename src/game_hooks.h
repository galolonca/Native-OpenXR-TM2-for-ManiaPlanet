#pragma once

#include <cstddef>
#include <cstdint>

struct GmIso4 {
    float xx, xy, xz;
    float yx, yy, yz;
    float zx, zy, zz;
    float tx, ty, tz;
};
static_assert(sizeof(GmIso4) == 48, "GmIso4 size mismatch");

struct GmFrustum {
    uint32_t isOrtho;
    float tanLeft;
    float tanBottom;
    float nearZ;
    float tanRight;
    float tanTop;
    float farZ;
};
static_assert(sizeof(GmFrustum) == 28, "GmFrustum size mismatch");

namespace GameHooks {
    bool Install();
    void Uninstall();
    bool IsInstalled();
    bool IsInRace();
    void OnFrameEnd();
    bool GetActiveModeKey(char* outBuf, size_t bufSize);
}
