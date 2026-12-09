OPTION CASEMAP:NONE

EXTERN g_realD3D11Procs:QWORD
EXTERN ResolveRealD3D11Proc:PROC

.CODE

D3D11_ThunkSlowDispatch PROC
    sub rsp, 88h
    mov QWORD PTR [rsp + 20h], rcx
    mov QWORD PTR [rsp + 28h], rdx
    mov QWORD PTR [rsp + 30h], r8
    mov QWORD PTR [rsp + 38h], r9
    movdqu XMMWORD PTR [rsp + 40h], xmm0
    movdqu XMMWORD PTR [rsp + 50h], xmm1
    movdqu XMMWORD PTR [rsp + 60h], xmm2
    movdqu XMMWORD PTR [rsp + 70h], xmm3

    mov ecx, eax
    call ResolveRealD3D11Proc

    movdqu xmm3, XMMWORD PTR [rsp + 70h]
    movdqu xmm2, XMMWORD PTR [rsp + 60h]
    movdqu xmm1, XMMWORD PTR [rsp + 50h]
    movdqu xmm0, XMMWORD PTR [rsp + 40h]
    mov r9,  QWORD PTR [rsp + 38h]
    mov r8,  QWORD PTR [rsp + 30h]
    mov rdx, QWORD PTR [rsp + 28h]
    mov rcx, QWORD PTR [rsp + 20h]
    add rsp, 88h

    test rax, rax
    jz short thunk_fail
    jmp rax
thunk_fail:
    mov eax, 80004005h
    ret
D3D11_ThunkSlowDispatch ENDP

DEFINE_THUNK MACRO name, idx
Fwd_&name PROC
    lea r10, g_realD3D11Procs
    mov rax, QWORD PTR [r10 + (idx * 8)]
    test rax, rax
    jz short @F
    jmp rax
@@:
    mov eax, idx
    jmp D3D11_ThunkSlowDispatch
Fwd_&name ENDP
ENDM

DEFINE_THUNK D3D11CreateDeviceForD3D12, 0
DEFINE_THUNK D3DKMTCloseAdapter, 1
DEFINE_THUNK D3DKMTDestroyAllocation, 2
DEFINE_THUNK D3DKMTDestroyContext, 3
DEFINE_THUNK D3DKMTDestroyDevice, 4
DEFINE_THUNK D3DKMTDestroySynchronizationObject, 5
DEFINE_THUNK D3DKMTPresent, 6
DEFINE_THUNK D3DKMTQueryAdapterInfo, 7
DEFINE_THUNK D3DKMTSetDisplayPrivateDriverFormat, 8
DEFINE_THUNK D3DKMTSignalSynchronizationObject, 9
DEFINE_THUNK D3DKMTUnlock, 10
DEFINE_THUNK D3DKMTWaitForSynchronizationObject, 11
DEFINE_THUNK EnableFeatureLevelUpgrade, 12
DEFINE_THUNK OpenAdapter10, 13
DEFINE_THUNK OpenAdapter10_2, 14
DEFINE_THUNK CreateDirect3D11DeviceFromDXGIDevice, 15
DEFINE_THUNK CreateDirect3D11SurfaceFromDXGISurface, 16
DEFINE_THUNK D3D11CoreCreateDevice, 17
DEFINE_THUNK D3D11CoreCreateLayeredDevice, 18
DEFINE_THUNK D3D11CoreGetLayeredDeviceSize, 19
DEFINE_THUNK D3D11CoreRegisterLayers, 20
DEFINE_THUNK D3D11On12CreateDevice, 21
DEFINE_THUNK D3DKMTCreateAllocation, 22
DEFINE_THUNK D3DKMTCreateContext, 23
DEFINE_THUNK D3DKMTCreateDevice, 24
DEFINE_THUNK D3DKMTCreateSynchronizationObject, 25
DEFINE_THUNK D3DKMTEscape, 26
DEFINE_THUNK D3DKMTGetContextSchedulingPriority, 27
DEFINE_THUNK D3DKMTGetDeviceState, 28
DEFINE_THUNK D3DKMTGetDisplayModeList, 29
DEFINE_THUNK D3DKMTGetMultisampleMethodList, 30
DEFINE_THUNK D3DKMTGetRuntimeData, 31
DEFINE_THUNK D3DKMTGetSharedPrimaryHandle, 32
DEFINE_THUNK D3DKMTLock, 33
DEFINE_THUNK D3DKMTOpenAdapterFromHdc, 34
DEFINE_THUNK D3DKMTOpenResource, 35
DEFINE_THUNK D3DKMTQueryAllocationResidency, 36
DEFINE_THUNK D3DKMTQueryResourceInfo, 37
DEFINE_THUNK D3DKMTRender, 38
DEFINE_THUNK D3DKMTSetAllocationPriority, 39
DEFINE_THUNK D3DKMTSetContextSchedulingPriority, 40
DEFINE_THUNK D3DKMTSetDisplayMode, 41
DEFINE_THUNK D3DKMTSetGammaRamp, 42
DEFINE_THUNK D3DKMTSetVidPnSourceOwner, 43
DEFINE_THUNK D3DKMTWaitForVerticalBlankEvent, 44
DEFINE_THUNK D3DPerformance_BeginEvent, 45
DEFINE_THUNK D3DPerformance_EndEvent, 46
DEFINE_THUNK D3DPerformance_GetStatus, 47
DEFINE_THUNK D3DPerformance_SetMarker, 48

END
