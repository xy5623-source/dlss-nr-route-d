@echo off
rem env.bat -- the MSVC x64 environment for the build scripts in this tree.
rem   hook\build_hook.bat      call "%~dp0..\tools\env.bat"
rem   tools\build_nrlive.bat   call "%~dp0env.bat"
rem Sets ROOT to this tree. Uses vcvars64.bat from VCVARS64 when set, else looks the
rem toolchain up with the Visual Studio Installer (vswhere). VULKAN_SDK is only
rem defaulted when that SDK directory exists; a link step that needs it says so.

for %%i in ("%~dp0..") do set "ROOT=%%~fi"
if defined VCVARS64 goto :call
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :missing
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :missing
set "VCVARS64=%VSDIR%\VC\Auxiliary\Build\vcvars64.bat"
:call
if not exist "%VCVARS64%" goto :missing
call "%VCVARS64%" >nul 2>&1
if not defined VULKAN_SDK if exist "C:\VulkanSDK\1.4.363.0\Include" set "VULKAN_SDK=C:\VulkanSDK\1.4.363.0"
rem Any other SDK: set VULKAN_SDK before running a build script.
exit /b 0
:missing
echo [!] MSVC x64 toolchain not found.
echo     Set VCVARS64 to the full path of vcvars64.bat, or install the Visual Studio
echo     Build Tools with the "Desktop development with C++" workload.
exit /b 1
