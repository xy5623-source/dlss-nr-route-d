@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\nr_band.c ^
   /link /LIBPATH:build-vk /LIBPATH:"%VULKAN_SDK%\Lib" libdlssnr.lib vulkan-1.lib user32.lib ^
   /OUT:tools\nr_band.exe