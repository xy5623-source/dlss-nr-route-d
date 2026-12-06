@echo off
call "%~dp0env.bat" || exit /b 1
rem inherited CL/_CL_ variables were adding unknown options (/Oe) and D9002 warnings
set "CL="
set "_CL_="
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 enc_test.c /OUT:enc_test.exe
