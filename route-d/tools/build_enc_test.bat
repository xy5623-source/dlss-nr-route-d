@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
rem inherited CL/_CL_ variables were adding unknown options (/Oe) and D9002 warnings
set "CL="
set "_CL_="
cd /d F:\DS_WorkS\dlss-nr\route-d\tools
cl /nologo /O2 /MD /utf-8 enc_test.c /OUT:enc_test.exe
