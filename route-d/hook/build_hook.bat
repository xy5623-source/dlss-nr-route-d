@echo off
call "%~dp0..\tools\env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 /LD /I ..\upstream\src\ref /I ..\upstream\src\gpu hook.c ^
   /link /LIBPATH:..\build-vk /LIBPATH:"%VULKAN_SDK%\Lib" libdlssnr.lib d3d12.lib dxgi.lib dxguid.lib user32.lib ^
   vulkan-1.lib /OUT:hook.dll
