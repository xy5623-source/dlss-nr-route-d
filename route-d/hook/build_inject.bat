@echo off
call "%~dp0..\tools\env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 inject.c /link kernel32.lib user32.lib /OUT:nrhook.exe
