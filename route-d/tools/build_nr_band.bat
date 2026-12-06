@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\nr_band.c ^
   /link /LIBPATH:build-vk /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" libdlssnr.lib vulkan-1.lib user32.lib ^
   /OUT:tools\nr_band.exe