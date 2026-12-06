@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0.."
rem build-vk/libdlssnr.lib, not the stale build/ archive (LOG 51)
cl /nologo /O2 /MD /utf-8 tools\xprobe.c ^
   /link /LIBPATH:build-vk /LIBPATH:"%VULKAN_SDK%\Lib" libdlssnr.lib vulkan-1.lib ^
   /OUT:tools\xprobe.exe
