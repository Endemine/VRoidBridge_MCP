@echo off
rem Build VRoidBridge.dll and inject.exe with MSVC (x64).
rem Requires Visual Studio 2022 (Build Tools or Community) with the C++ workload.
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community"
)
if not defined VSDIR (
  echo Visual Studio x64 C++ toolchain not found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0src"
cl /nologo /O2 /EHsc /LD /DUNICODE /D_UNICODE VRoidBridge.cpp /Fe:VRoidBridge.dll /link /EXPORT:DllMain
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHsc /DUNICODE /D_UNICODE inject.cpp /Fe:inject.exe
if errorlevel 1 exit /b 1
echo Built src\VRoidBridge.dll and src\inject.exe
