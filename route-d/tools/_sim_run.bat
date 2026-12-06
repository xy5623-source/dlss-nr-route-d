@echo off
setlocal
set "LOG=%~1"
set "SIMLOG=%~2"
set "DRAW=%~3"
set "TRACE=%~4"
set "OWN=%~5"
set "NR_WEIGHTS=F:\DS_WorkS\dlss-nr\dlss-nr-windows-0.0.1.2\work\mlxw\dlssnr-logical.safetensors"
set "NR_WEIGHTS_SMALL=F:\DS_WorkS\dlss-nr\route-d\small\small-logical.safetensors"
set "NR_MODEL=small"
set "NR_SCALE=0.4"
set "NR_EVERY=1"
set "NR_ADAPT=0"
set "NR_UI_MASK=0"
set "NR_HOOK_LOG=%LOG%"
set "NR_TRACE=%TRACE%"
set "D3DTEST_FRAMES=200"
set "D3DTEST_LATE_DLL=F:\DS_WorkS\dlss-nr\route-d\tools\overlay_sim.dll"
set "D3DTEST_LATE_OWNQUEUE=%OWN%"
set "SIM_LOG=%SIMLOG%"
set "SIM_DRAW=%DRAW%"
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
nrhook.exe hook.dll d3dtest.exe "F:\DS_WorkS\dlss-nr\route-d\tools\shot720.bmp"
exit /b %ERRORLEVEL%
