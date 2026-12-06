@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d
rem link the library this tree actually builds (build-vk/libdlssnr.lib). The old line used
rem build\lib\nr_frame.lib, which is only the import library of a stale build\libnr_frame.dll,
rem so the tool ran yesterday's code while the gate called it bit identity (LOG 51).
rem /MD to match the library's CRT: without it the CRT calls come in as __imp_* and do not link
cl /nologo /O2 /MD /utf-8 /I upstream\src\ref /I upstream\src\gpu tools\nrdump.c ^
   /link /LIBPATH:build-vk /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" libdlssnr.lib vulkan-1.lib user32.lib ^
   /OUT:tools\nrdump.exe || exit /b 1
echo built
