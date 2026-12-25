@echo off
rem   build              shaders, every example, and the checks (which it runs)
rem Needs Visual Studio 2022 (C++) and the Vulkan SDK. Results go in build\.
setlocal enabledelayedexpansion
cd /d "%~dp0"
if not defined INCLUDE for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build mkdir build

rem piplup\shaders\mesh.vert becomes the array pip__mesh_vert in piplup\shaders\shaders.hpp
set out=build\shaders.hpp
echo // Generated from the GLSL files here by build.bat. Do not edit.> %out%
echo #pragma once>> %out%
for %%f in (piplup\shaders\*.comp piplup\shaders\*.vert piplup\shaders\*.frag) do (
    "%VULKAN_SDK%\Bin\glslc" --target-env=vulkan1.3 -O -mfmt=num %%f -o build\spirv.txt || exit /b 1
    set ext=%%~xf
    echo static const uint32_t pip__%%~nf_!ext:~1![] = {>> %out%
    type build\spirv.txt >> %out%
    echo };>> %out%
)
move /y %out% piplup\shaders\shaders.hpp >nul

cl /nologo /utf-8 /MP /c /std:c++20 /O2 /W4 /EHsc /I"%VULKAN_SDK%\Include" examples\*.cpp tests\*.cpp /Fobuild\ || exit /b 1
for %%f in (examples\*.cpp tests\*.cpp) do (
    cl /nologo build\%%~nf.obj /Fe:build\%%~nf.exe /link /LIBPATH:"%VULKAN_SDK%\Lib" || exit /b 1
)
build\check.exe
