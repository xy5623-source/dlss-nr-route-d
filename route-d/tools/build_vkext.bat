@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /utf-8 /I "%VULKAN_SDK%\Include" vkext.c /link /LIBPATH:"%VULKAN_SDK%\Lib" vulkan-1.lib /OUT:vkext.exe
