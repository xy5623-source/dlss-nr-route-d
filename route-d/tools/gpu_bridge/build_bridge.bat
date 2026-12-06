@echo off
rem build_bridge.bat -- the two bridge tools. They load libxmx.dll / libd3dmx.dll at run
rem time (no import library), so only user32 is linked.
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /MD /utf-8 /W3 -I tools\gpu_bridge tools\gpu_bridge\bridge_probe.c tools\gpu_bridge\gpu_bridge.c ^
   /Fe:tools\gpu_bridge\bridge_probe.exe /link user32.lib || exit /b 1
cl /nologo /O2 /MD /utf-8 /W3 -I tools\gpu_bridge tools\gpu_bridge\bridge_gemm.c tools\gpu_bridge\gpu_bridge.c ^
   /Fe:tools\gpu_bridge\bridge_gemm.exe /link user32.lib || exit /b 1
cl /nologo /O2 /MD /utf-8 /W3 -I tools\gpu_bridge tools\gpu_bridge\bridge_graph.c tools\gpu_bridge\gpu_bridge.c ^
   /Fe:tools\gpu_bridge\bridge_graph.exe /link user32.lib || exit /b 1
cl /nologo /O2 /MD /utf-8 /W3 -I tools\gpu_bridge tools\gpu_bridge\bridge_open.c tools\gpu_bridge\gpu_bridge.c ^
   /Fe:tools\gpu_bridge\bridge_open.exe /link user32.lib d3d12.lib dxguid.lib || exit /b 1
echo built tools\gpu_bridge\bridge_probe.exe, bridge_gemm.exe, bridge_graph.exe, bridge_open.exe
