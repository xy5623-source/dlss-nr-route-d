@echo off
rem StartGame-NoNR.cmd -- the hook is loaded but the network is switched off (NR_NOCOPY=1).
rem If the game still crashes with this, the crash is about the hook being present, not about
rem the network running; if only the normal launcher crashes, it is the NR frame path.
set "NR_NOCOPY=1"
call "%~dp0StartGame.cmd" %*
