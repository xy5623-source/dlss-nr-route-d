@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d F:\DS_WorkS\dlss-nr\route-d\tools
glslangValidator -V --target-env vulkan1.1 features_gpu.comp -o features_gpu.spv || exit /b 1
cl /nologo /O2 /MD features_gpu_test.c /I ..\upstream\src\ref /I "C:\VulkanSDK\1.4.363.0\Include" ^
   /link /LIBPATH:"C:\VulkanSDK\1.4.363.0\Lib" /LIBPATH:..\build-vk vulkan-1.lib libdlssnr.lib ^
   user32.lib /OUT:features_gpu_test.exe || exit /b 1
echo built
