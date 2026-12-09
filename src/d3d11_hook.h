#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

namespace D3D11Hook {
    bool IsGameProcess();
    bool IsInOpenXRCall();
    void EnsureModReady();
    void OnDeviceCreated(ID3D11Device* device, ID3D11DeviceContext* immediateContext);
    void OnSwapChainCreated(IDXGISwapChain* pSwapChain);
    void Shutdown(bool processTerminating = false);
    void CallOriginalOMSetBlendState(ID3D11DeviceContext* ctx, ID3D11BlendState* state, const FLOAT factor[4], UINT mask);
}
