@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if %ERRORLEVEL% NEQ 0 (
    echo Failed to initialize VS 2022 x64 environment!
    exit /b 1
)

if not exist bin mkdir bin
if not exist obj mkdir obj

set CFLAGS=/LD /O2 /EHsc /std:c++17 /utf-8 /Iinclude /Isrc/minhook /D_CRT_SECURE_NO_WARNINGS
set COMMON_SRC=src\d3d11_hook.cpp src\game_hooks.cpp src\xinput_hook.cpp src\openxr_manager.cpp src\vr_controller_renderer.cpp src\vr_cockpit_overlay.cpp src\vr_settings_ui.cpp src\minhook\buffer.c src\minhook\hook.c src\minhook\trampoline.c src\minhook\hde\hde64.c
set LIBS=d3d11.lib dxgi.lib d3dcompiler.lib advapi32.lib user32.lib gdi32.lib winmm.lib

echo ==================================================
echo  Assembling src\d3d11_thunks.asm
echo ==================================================
ml64 /nologo /c /Fo obj\d3d11_thunks.obj src\d3d11_thunks.asm
if %ERRORLEVEL% NEQ 0 (
    echo Assembly Failed for src\d3d11_thunks.asm!
    exit /b 1
)

echo ==================================================
echo  Compiling bin\d3d11.dll (OpenXR D3D11 VR Proxy)
echo ==================================================
cl %CFLAGS% src\d3d11_proxy.cpp %COMMON_SRC% /Fo:obj\ /Fe:bin\d3d11.dll /link obj\d3d11_thunks.obj %LIBS% /DEF:src\d3d11.def
if %ERRORLEVEL% NEQ 0 (
    echo Build Failed for d3d11.dll!
    exit /b 1
)

echo ==================================================
echo  Compiling bin\test_openxr.exe
echo ==================================================
cl /O2 /EHsc /std:c++17 /Iinclude /D_CRT_SECURE_NO_WARNINGS test_openxr.cpp /Fo:obj\ /Fe:bin\test_openxr.exe /link d3d11.lib advapi32.lib user32.lib
if %ERRORLEVEL% NEQ 0 (
    echo Build Failed for test_openxr.exe!
    exit /b 1
)

echo ==================================================
echo  SUCCESS: bin\d3d11.dll and bin\test_openxr.exe built!
echo ==================================================
