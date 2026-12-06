@echo off
setlocal
rem the game's own vulkan-1.dll proxy turns on the DLSS-NR VULKAN LAYER for this process
rem (nr-env.txt: VK_INSTANCE_LAYERS / VK_LAYER_PATH / ENABLE_NR_LAYER). Two NR systems in one
rem process wedged the first NR frame, so the layer is disabled for this test via its own
rem disable_environment -- env only, nothing on disk is touched.
set "DISABLE_NR_LAYER=1"
set "NR_LAYER_LIVE=0"
set "NR_WEIGHTS=F:\DS_WorkS\dlss-nr\dlss-nr-windows-0.0.1.2\work\mlxw\dlssnr-logical.safetensors"
set "NR_WEIGHTS_SMALL=F:\DS_WorkS\dlss-nr\route-d\small\small-logical.safetensors"
set "NR_MODEL=small"
set "NR_SCALE=0.4"
set "NR_EVERY=1"
set "NR_ADAPT=0"
set "NR_UI_MASK=0"
set "NR_HOLD=0.5"
set "NR_HOOK_LOG=F:\DS_WorkS\dlss-nr\logs\deathly-hook3.log"
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
nrhook.exe hook.dll "D:\SteamLibrary\steamapps\common\DeathlyStillnessGame\DeathlyStillnessGame\Binaries\Win64\DeathlyStillnessGame-Win64-Shipping.exe"
exit /b %ERRORLEVEL%
