@echo off
rem build_purge.bat -- the standby-list purge used by the cold-start measurement.
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /MD /utf-8 /W3 tools\purge_standby.c /Fe:tools\purge_standby.exe /link advapi32.lib || exit /b 1
echo built tools\purge_standby.exe
