@echo off
call "%~dp0..\tools\env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 d3dtest.c /link d3d12.lib dxgi.lib dxguid.lib user32.lib /OUT:d3dtest.exe
