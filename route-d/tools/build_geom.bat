@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref tools\geom_probe.c /Fe:tools\geom_probe.exe ^
   /link /LIBPATH:build-vk /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" libdlssnr.lib vulkan-1.lib || exit /b 1
echo built tools\geom_probe.exe
