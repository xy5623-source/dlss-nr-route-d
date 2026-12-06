@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
cl /nologo /O2 /MD /utf-8 d3dtest.c /link d3d12.lib dxgi.lib dxguid.lib user32.lib /OUT:d3dtest.exe
