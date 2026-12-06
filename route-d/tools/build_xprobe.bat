@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
rem build-vk/libdlssnr.lib, not the stale build/ archive (LOG 51)
cl /nologo /O2 /MD /utf-8 tools\xprobe.c ^
   /link /LIBPATH:build-vk /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" libdlssnr.lib vulkan-1.lib ^
   /OUT:tools\xprobe.exe
