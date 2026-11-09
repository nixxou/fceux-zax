@echo off
rem Part of the Zaxnes fork of FCEUX (branch `zax`). Configures and builds the core-only
rem library with MSVC + Ninja. Run from the repository root: zax\build-msvc.cmd [build dir]
setlocal
set BUILDDIR=%1
if "%BUILDDIR%"=="" set BUILDDIR=build-msvc
call "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set VSCM=%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake
set PATH=%VSCM%\CMake\bin;%VSCM%\Ninja;%PATH%
cmake -S zax -B %BUILDDIR% -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build %BUILDDIR% || exit /b 1
