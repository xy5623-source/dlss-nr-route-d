@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
cl /nologo /O2 /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\nrprepare.c /link /LIBPATH:build-vk\lib nr_frame.lib xmx.lib /OUT:tools\nrprepare.exe
