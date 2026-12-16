@echo off
rem Quick local build without CMake: compiles src\*.cpp with a precompiled header and links the DLL into out\.
rem CommonLibSSE-NG: https://github.com/alandtse/CommonLibSSE-NG (branch ng); 1.0.2 was built against commit fd60ebdfeabcc5b5c2832a1a7bf3c318c03df0d3.
rem Set these for your machine (or define them in the environment before running).
rem   CLIB      CommonLibSSE-NG source folder
rem   CLIB_LIB  CommonLibSSE.lib built from it
rem   VI        vcpkg installed folder for the x64-windows-static-md triplet (spdlog, fmt, rapidjson, xbyak, directxtk)
rem   VSDIR     Visual Studio installation
rem   MSVC_VER  MSVC toolset version
setlocal EnableDelayedExpansion
rem machine-specific paths can live in build-paths.bat next to this script (git-ignored)
if exist "%~dp0build-paths.bat" call "%~dp0build-paths.bat"
set "WS=%~dp0"
if not defined CLIB set "CLIB=C:\path\to\CommonLibSSE-NG"
if not defined CLIB_LIB set "CLIB_LIB=C:\path\to\CommonLibSSE-NG\build\CommonLibSSE.lib"
if not defined VI set "VI=C:\path\to\vcpkg_installed\x64-windows-static-md"
if not defined VSDIR set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not defined MSVC_VER set "MSVC_VER=14.44"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=%MSVC_VER% >nul || exit /b 1
cd /d "%WS%"
if not exist out\obj mkdir out\obj
set CFLAGS=/nologo /c /EHsc /W4 /O2 /DNDEBUG -std:c++latest -MD /utf-8 /permissive- /Zc:preprocessor /bigobj /Zc:inline /Zi /Fdout\DynamicClippingFix.pdb ^
 /wd4005 /wd4061 /wd4068 /wd4100 /wd4200 /wd4201 /wd4265 /wd4266 /wd4371 /wd4514 /wd4582 /wd4583 /wd4623 /wd4625 /wd4626 /wd4710 /wd4711 /wd4820 /wd4996 /wd5026 /wd5027 /wd5045 /wd5053 /wd5204 /wd5220 ^
 -DENABLE_SKYRIM_AE=1 -DENABLE_SKYRIM_SE=1 -DENABLE_SKYRIM_VR=1 -DHAS_SKYRIM_MULTI_TARGETING=1 -DSKSE_SUPPORT_PATCH_SAFETY=1 -DSKSE_SUPPORT_XBYAK=1 -DSPDLOG_COMPILED_LIB -DSPDLOG_FMT_EXTERNAL -DWINVER=0x0601 -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR -D_WIN32_WINNT=0x0601 ^
 -I"%WS%src" -I"%CLIB%\include" -I"%CLIB%\extern\openvr\headers" -external:I"%VI%\include" -external:I"%VI%\include\xbyak" -external:I"%VI%\include\directxtk" -external:W0
rem main.cpp builds the precompiled header, every other source uses it
cl %CFLAGS% src\main.cpp /YcPCH.h /Fpout\obj\PCH.pch /Foout\obj\ || exit /b 2
set FILES=
for %%f in (src\*.cpp) do if /I not "%%~nxf"=="main.cpp" set FILES=!FILES! "%%f"
cl %CFLAGS% /MP %FILES% /YuPCH.h /Fpout\obj\PCH.pch /Foout\obj\ || exit /b 2
link /nologo /DLL /OUT:out\DynamicClippingFix.dll /PDB:out\DynamicClippingFix.pdb /DEBUG /OPT:REF /OPT:ICF out\obj\*.obj "%CLIB_LIB%" "%VI%\lib\spdlog.lib" "%VI%\lib\fmt.lib" ^
 advapi32.lib bcrypt.lib d3dcompiler.lib d3d11.lib dbghelp.lib dxgi.lib ole32.lib version.lib ws2_32.lib user32.lib shell32.lib || exit /b 3
echo BUILD_OK
