@echo off
rem Windows counterpart of ./m, with Visual C++ (Visual Studio 2019 or later, "Desktop
rem development with C++"). Run it from a normal prompt or a Native Tools prompt.
rem   m.bat test     build and run the vtpen tests that run on Windows
rem The vtprobe tool and vtpen_probe_posix_tests are Unix only.
setlocal
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
where cl >nul 2>nul
if errorlevel 1 (
    if not exist "%VSWHERE%" (
        echo Visual C++ not found. Install Visual Studio with "Desktop development with C++",
        echo or run this from an "x64 Native Tools Command Prompt".
        exit /b 1
    )
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
)
if defined VSDIR call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
where cl >nul 2>nul
if errorlevel 1 (
    echo Could not set up the Visual C++ compiler.
    exit /b 1
)

if /i not "%~1"=="test" (
    echo usage: m.bat test
    exit /b 0
)

if not exist obj mkdir obj
set FAIL=0
for %%t in (vtpen_tests vtpen_scene_tests vtpen_drawing_tests vtpen_regis_tests vtpen_probe_tests vtpen_probe_win_tests) do (
    cl /nologo /std:c++17 /O2 /EHsc /utf-8 /W3 /WX /Iinclude /Itests /Foobj\ /Fe:obj\%%t.exe tests\%%t.cpp >obj\%%t.log || (type obj\%%t.log & set FAIL=1)
    if exist obj\%%t.exe obj\%%t.exe || set FAIL=1
)
if "%FAIL%"=="1" (
    echo tests FAILED
    exit /b 1
)
echo all vtpen tests passed
