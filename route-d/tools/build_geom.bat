@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref tools\geom_probe.c /Fe:tools\geom_probe.exe ^
   /link /LIBPATH:build-vk /LIBPATH:"%VULKAN_SDK%\Lib" libdlssnr.lib vulkan-1.lib || exit /b 1
echo built tools\geom_probe.exe
