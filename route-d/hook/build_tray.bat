@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
rem /SUBSYSTEM:WINDOWS with the CRT's console entry: main() keeps working, and a double-click
rem no longer opens a black console window that looks like the tray did nothing.
cl /nologo /O2 /MD /utf-8 nrtray.c /link user32.lib shell32.lib comdlg32.lib gdi32.lib /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /OUT:nrtray.exe
