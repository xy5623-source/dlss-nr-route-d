@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\hook
cl /nologo /O2 /MD /utf-8 /LD /I ..\upstream\src\ref /I ..\upstream\src\gpu hook.c ^
   /link /LIBPATH:..\build-vk /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" libdlssnr.lib d3d12.lib dxgi.lib dxguid.lib user32.lib ^
   vulkan-1.lib /OUT:hook.dll
