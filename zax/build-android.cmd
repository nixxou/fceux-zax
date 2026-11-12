@echo off
rem Part of the Zaxnes fork of FCEUX (branch `zax`). Builds the core-only library for Android
rem arm64-v8a with the NDK, its C++ runtime the NDK's shared one (libc++_shared.so, already in the APK), as Zaxnes's APK links it.
rem Run from the repository root: zax\build-android.cmd [build dir]
rem Needs ANDROID_NDK_HOME and ANDROID_HOME (the SDK's cmake\3.22.1 holds cmake and ninja).
setlocal
set BUILDDIR=%1
if "%BUILDDIR%"=="" set BUILDDIR=build-android
set CMAKEBIN=%ANDROID_HOME%\cmake\3.22.1\bin
"%CMAKEBIN%\cmake.exe" -S zax -B %BUILDDIR% -G Ninja -DCMAKE_MAKE_PROGRAM="%CMAKEBIN%\ninja.exe" ^
    -DCMAKE_TOOLCHAIN_FILE="%ANDROID_NDK_HOME%\build\cmake\android.toolchain.cmake" ^
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_shared ^
    -DCMAKE_BUILD_TYPE=Release || exit /b 1
"%CMAKEBIN%\cmake.exe" --build %BUILDDIR% || exit /b 1
