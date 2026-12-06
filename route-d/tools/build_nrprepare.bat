@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\nrprepare.c /link /LIBPATH:build-vk\lib nr_frame.lib xmx.lib /OUT:tools\nrprepare.exe
