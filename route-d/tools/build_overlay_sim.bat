@echo off
rem overlay_sim.dll -- the late-arriving overlay stand-in for the RTSS case (see tools/overlay_sim.c)
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /MD /utf-8 /W3 /LD tools\overlay_sim.c /link d3d12.lib dxgi.lib dxguid.lib uuid.lib user32.lib /OUT:tools\overlay_sim.dll
exit /b %ERRORLEVEL%
