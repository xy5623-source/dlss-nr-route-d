@echo off
call "%~dp0..\tools\env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 topo_dump.c nr_topology.c /OUT:topo_dump.exe
