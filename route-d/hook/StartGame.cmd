@echo off
rem StartGame.cmd -- launch the game with the DLSS-NR hook, without the tray.
rem   StartGame.cmd                    HT (71 blocks), scale 0.8
rem   StartGame.cmd small              31 blocks, scale 0.8
rem   StartGame.cmd small 0.4          31 blocks, scale 0.4
rem   StartGame.cmd small 0.6 2        31 blocks, scale 0.6, the network on every 2nd frame
rem   StartGame.cmd ht 1.0             71 blocks, full resolution
rem Everything nrtray would set in the environment is set here instead, and the injector
rem prints its own result in this window.
setlocal
set "ROOT=%~dp0"
set "MODEL=%~1"
if "%MODEL%"=="" set "MODEL=ht"
set "SCALE=%~2"
if "%SCALE%"=="" set "SCALE=0.8"
set "EVERY=%~3"
if "%EVERY%"=="" set "EVERY=1"
set "GAME=D:\Cgame\Succubus Nightmare\SN\Binaries\Win64\SN-Win64-Shipping.exe"
set "NR_WEIGHTS=F:\DS_WorkS\dlss-nr\dlss-nr-windows-0.0.1.2\work\mlxw\dlssnr-logical.safetensors"
set "NR_WEIGHTS_SMALL=%ROOT%..\small\small-logical.safetensors"
set "NR_MODEL=%MODEL%"
set "NR_SCALE=%SCALE%"
set "NR_EVERY=%EVERY%"
set "NR_UI_MASK=1"
set "NR_HOOK_LOG=%ROOT%nrtray.log"
echo Starting %GAME%
echo   model=%NR_MODEL%  scale=%NR_SCALE%  every=%NR_EVERY%  ui_mask=%NR_UI_MASK%
echo   log=%NR_HOOK_LOG%
rem -log makes the game write Saved\Logs\SN.log, which names the reason for a fatal error
"%ROOT%nrhook.exe" "%ROOT%hook.dll" "%GAME%" -log
echo.
echo nrhook exited with %ERRORLEVEL%. If the game is running, the hook log says what it did:
echo   %NR_HOOK_LOG%
pause
