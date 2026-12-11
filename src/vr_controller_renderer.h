#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include "openxr/openxr.h"

#include <cstdint>

struct VRControllerHandVisual {
    bool valid = false;
    XrPosef gripPose{ {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f} };
    bool aimValid = false;
    XrPosef aimPose{ {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f} };
    float trigger = 0.0f;
    float grip = 0.0f;
    float stickX = 0.0f;
    float stickY = 0.0f;
    bool btnPrimary = false;   // X (left) / A (right)
    bool btnSecondary = false; // Y (left) / B (right)
    bool btnMenu = false;      // Menu / Home (left)
    bool isActivePointer = false;
    bool laserHit = false;
    float laserDist = 0.0f;
};

class VRControllerRenderer {
public:
    VRControllerRenderer() = default;
    ~VRControllerRenderer() { Shutdown(); }

    VRControllerRenderer(const VRControllerRenderer&) = delete;
    VRControllerRenderer& operator=(const VRControllerRenderer&) = delete;

    bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context);
    void Shutdown();

    bool RenderEye(ID3D11RenderTargetView* targetRTV,
                   uint32_t width, uint32_t height,
                   const XrView& eyeView,
                   const VRControllerHandVisual hands[2]);

private:
    struct MeshRange {
        uint32_t indexStart = 0;
        uint32_t indexCount = 0;
    };

    bool BuildGeometry();
    bool EnsureDepthTarget(uint32_t width, uint32_t height);
    void ReleaseDepthTarget();

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;

    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11InputLayout* m_inputLayout = nullptr;
    ID3D11Buffer* m_cb = nullptr;
    ID3D11Buffer* m_vb = nullptr;
    ID3D11Buffer* m_ib = nullptr;
    ID3D11RasterizerState* m_rs = nullptr;
    ID3D11DepthStencilState* m_dssOpaque = nullptr;
    ID3D11DepthStencilState* m_dssTranslucent = nullptr;
    ID3D11BlendState* m_blendOpaque = nullptr;
    ID3D11BlendState* m_blendPremul = nullptr;

    ID3D11Texture2D* m_depthTex = nullptr;
    ID3D11DepthStencilView* m_depthDSV = nullptr;
    uint32_t m_depthW = 0;
    uint32_t m_depthH = 0;

    MeshRange m_parts[2][8]{};
    MeshRange m_unitCylinder{};
    MeshRange m_unitSphere{};

    bool m_initialized = false;
};
