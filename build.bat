@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 (
    echo ERROR: Failed to initialize MSVC x64 environment!
    exit /b 1
)

set SRCDIR=%~dp0src
set OUTDIR=%~dp0build
set GAMEDIR=%~dp0..
if not exist "%OUTDIR%" mkdir "%OUTDIR%"

echo Compiling RE8 Intel UHD 630 TurboMod (dinput8.dll)...
cl.exe /nologo /O2 /GL /MD /EHsc /std:c++20 /W3 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ^
    /Fo"%OUTDIR%\\" /Fd"%OUTDIR%\dinput8.pdb" ^
    "%SRCDIR%\config.cpp" ^
    "%SRCDIR%\hooks_util.cpp" ^
    "%SRCDIR%\re8_engine.cpp" ^
    "%SRCDIR%\dx12_hook.cpp" ^
    "%SRCDIR%\dinput8_proxy.cpp" ^
    /LD /Fe:"%OUTDIR%\dinput8.dll" ^
    /link /LTCG /DEF:"%SRCDIR%\dinput8.def" user32.lib gdi32.lib winmm.lib dxguid.lib

if errorlevel 1 (
    echo BUILD FAILED!
    exit /b 1
)

copy /Y "%OUTDIR%\dinput8.dll" "%GAMEDIR%\dinput8.dll"
echo.
echo BUILD SUCCESS! Deployed to "%GAMEDIR%\dinput8.dll"
endlocal
