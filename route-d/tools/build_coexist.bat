@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\coexist.c /link /LIBPATH:build-vk\lib nr_frame.lib d3d12.lib dxgi.lib dxguid.lib /OUT:tools\coexist.exe
