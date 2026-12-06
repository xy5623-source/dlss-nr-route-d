@echo off
rem StartGame-Small.cmd -- the 31-block network. The scale is the first argument:
rem   StartGame-Small.cmd          (0.8)
rem   StartGame-Small.cmd 0.6
rem   StartGame-Small.cmd 0.4
set "SCALE=%~1"
if "%SCALE%"=="" set "SCALE=0.6"
call "%~dp0StartGame.cmd" small %SCALE%
