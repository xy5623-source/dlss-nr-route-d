@echo off
cd /d "D:\Cgame\Succubus Nightmare\SN\Binaries\Win64"
set NR_SCALE=0.8
set NR_WEIGHTS=F:\DS_WorkS\dlss-nr\dlss-nr-windows-0.0.1.2\work\mlxw\dlssnr-logical.safetensors
set NR_HOOK_LOG=F:\DS_WorkS\dlss-nr\route-d\hook\game_hook.log
F:\DS_WorkS\dlss-nr\route-d\hook\nrhook.exe F:\DS_WorkS\dlss-nr\route-d\hook\hook.dll "D:\Cgame\Succubus Nightmare\SN\Binaries\Win64\SN-Win64-Shipping.exe" > nrhook.out 2>&1
