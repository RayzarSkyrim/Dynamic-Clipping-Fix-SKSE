@echo off
rem Copy to build-paths.bat (git-ignored) and set your own paths. Used by build.bat and build-cmake.bat.

rem Visual Studio and MSVC toolset
set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community"
set "MSVC_VER=14.44"

rem build-cmake.bat
set "VCPKG_ROOT=C:\path\to\vcpkg"
set "CommonLibSSEPath_NG=C:\path\to\CommonLibSSE-NG"

rem build.bat (no CMake)
set "CLIB=C:\path\to\CommonLibSSE-NG"
set "CLIB_LIB=C:\path\to\CommonLibSSE-NG\build\CommonLibSSE.lib"
set "VI=C:\path\to\vcpkg_installed\x64-windows-static-md"
