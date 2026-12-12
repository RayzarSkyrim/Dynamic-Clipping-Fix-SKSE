@echo off
rem CMake build (Ninja, Release) from a Visual Studio developer environment.
rem CommonLibSSE-NG: https://github.com/alandtse/CommonLibSSE-NG (branch ng); 1.0.0 was built against commit fd60ebdfeabcc5b5c2832a1a7bf3c318c03df0d3.
rem Needs VCPKG_ROOT (vcpkg clone) and CommonLibSSE-NG: a checkout in extern\CommonLibSSE, or CommonLibSSEPath_NG.
rem Set these for your machine (or define them in the environment before running).
rem   VCPKG_ROOT           vcpkg clone (not Visual Studio's bundled copy)
rem   CommonLibSSEPath_NG  CommonLibSSE-NG source, if there is no checkout in extern\CommonLibSSE
rem   VSDIR                Visual Studio installation
rem   MSVC_VER             MSVC toolset version
setlocal
rem machine-specific paths can live in build-paths.bat next to this script (git-ignored)
if exist "%~dp0build-paths.bat" call "%~dp0build-paths.bat"
set "WS=%~dp0"
set "MY_VCPKG=%VCPKG_ROOT%"
if "%MY_VCPKG%"=="" set "MY_VCPKG=C:\path\to\vcpkg"
if not defined CommonLibSSEPath_NG set "CommonLibSSEPath_NG=C:\path\to\CommonLibSSE-NG"
if not defined VSDIR set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not defined MSVC_VER set "MSVC_VER=14.44"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=%MSVC_VER% >nul || exit /b 1
rem the developer environment points VCPKG_ROOT at Visual Studio's own copy: use ours
set "VCPKG_ROOT=%MY_VCPKG%"
set "PATH=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
cd /d "%WS%"
cmake --preset ninja-release || exit /b 2
cmake --build build-release --config Release || exit /b 3
echo CMAKE_BUILD_OK
