@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\port
cl /nologo /O2 /MD /utf-8 topo_dump.c nr_topology.c /OUT:topo_dump.exe
