@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
cl /nologo /O2 /MD /utf-8 inject.c /link kernel32.lib user32.lib /OUT:nrhook.exe
