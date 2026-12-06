@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD interop_probe.c /I "%VULKAN_SDK%\Include" /link /LIBPATH:"%VULKAN_SDK%\Lib" vulkan-1.lib d3d12.lib dxgi.lib dxguid.lib user32.lib /OUT:interop_probe.exe
