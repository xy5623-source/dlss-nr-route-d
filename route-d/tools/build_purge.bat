@echo off
rem build_purge.bat -- the standby-list purge used by the cold-start measurement.
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
cl /nologo /O2 /MD /utf-8 /W3 tools\purge_standby.c /Fe:tools\purge_standby.exe /link advapi32.lib || exit /b 1
echo built tools\purge_standby.exe
