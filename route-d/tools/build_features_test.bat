@echo off
call "%~dp0env.bat" || exit /b 1
cd /d "%~dp0"
glslangValidator -V --target-env vulkan1.1 features_gpu.comp -o features_gpu.spv || exit /b 1
cl /nologo /O2 /MD features_gpu_test.c /I ..\upstream\src\ref /I "%VULKAN_SDK%\Include" ^
   /link /LIBPATH:"%VULKAN_SDK%\Lib" /LIBPATH:..\build-vk vulkan-1.lib libdlssnr.lib ^
   user32.lib /OUT:features_gpu_test.exe || exit /b 1
echo built
