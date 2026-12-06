@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\tools
cl /nologo /O2 /MD interop_probe.c /I "C:\VulkanSDK\1.4.363.0\Include" /link /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" vulkan-1.lib d3d12.lib dxgi.lib dxguid.lib user32.lib /OUT:interop_probe.exe
