# Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
# Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
#
# Builds FCEUX's emulation core alone -- no Qt, no SDL, no Lua, no GUI, no debugger windows,
# no netplay transport, no AVI -- as the static library `zaxfceux`, plus the C API of
# `zaxfceux.h`/`zaxfceux.cpp` that Zaxnes calls and a self-test executable that exists only so
# that the linker proves the library has no unresolved driver symbol left.
#
# Build (Windows x64, from a "x64 Native Tools" prompt or after vcvars64.bat):
#     cmake -S zax -B build-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release
#     cmake --build build-msvc
# Build (Linux x64):
#     cmake -S zax -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
#     cmake --build build-linux
#
# STATIC, not shared, and deliberately:
#   * FCEUX keeps the whole machine in file-scope globals, so there is one instance per process
#     either way -- a shared object buys no isolation here, only a second thing to ship;
#   * a static archive is what Rust's build script links most simply (`cargo:rustc-link-lib=
#     static=zaxfceux`), with no DLL beside the executable, no `__declspec(dllexport)` on every
#     entry point, and no loader-path problem on Android or PortMaster later;
#   * licence-wise it changes nothing that matters: FCEUX is GPL-2.0-or-later and Zaxnes is
#     GPL-3.0-only, so the combined work is GPL-3.0 whichever way the two are joined, and the
#     fork's sources must travel with the binary in both cases (zax/README.md).

cmake_minimum_required(VERSION 3.20)

project(zaxfceux LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# MSVC's C runtime, statically by default. Zaxnes links it statically on purpose -- so that no
# VCRUNTIME140.dll or UCRT redistributable has to sit beside zaxnes.exe -- and a static library
# built the other way does not link with it: the objects ask for the `__imp_*` import symbols of
# the dynamic CRT, which the static one does not provide, and the result is a wall of
# forty-odd LNK2019s on `toupper`, `realloc`, `fgets` and friends. Turn this off to build a
# library for a host that links the CRT dynamically.
option(ZAX_MSVC_STATIC_RUNTIME "Link the MSVC C runtime statically (/MT), matching Zaxnes" ON)
if(MSVC AND ZAX_MSVC_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(FCEUX_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")

# ---------------------------------------------------------------------------------------------
# zlib. The core needs it in three places: state.cpp (compress2/uncompress for savestates),
# file.cpp (gzopen for .gz ROMs) and video.cpp (PNG screenshots). Upstream already carries a
# vendored copy and falls back to it when no system zlib is found (src/CMakeLists.txt:352-377);
# we do the same, which is why this build needs nothing downloaded. It lives in its own target
# so that its objects cannot collide with the core's (both have a crc32 translation unit) and so
# that its provenance stays separate from FCEUX's own.
# ---------------------------------------------------------------------------------------------

find_package(ZLIB QUIET)

if(ZLIB_FOUND)
    message(STATUS "zaxfceux: using the system zlib ${ZLIB_VERSION_STRING}")
    set(ZAX_ZLIB_TARGET ZLIB::ZLIB)
else()
    message(STATUS "zaxfceux: using the zlib vendored in src/drivers/win/zlib (1.1.4)")
    set(ZAX_VENDORED_ZLIB_DIR "${FCEUX_SRC}/drivers/win/zlib")
    add_library(zaxfceux_zlib STATIC
        "${ZAX_VENDORED_ZLIB_DIR}/adler32.c"
        "${ZAX_VENDORED_ZLIB_DIR}/compress.c"
        "${ZAX_VENDORED_ZLIB_DIR}/crc32.c"
        "${ZAX_VENDORED_ZLIB_DIR}/deflate.c"
        "${ZAX_VENDORED_ZLIB_DIR}/gzio.c"
        "${ZAX_VENDORED_ZLIB_DIR}/infblock.c"
        "${ZAX_VENDORED_ZLIB_DIR}/infcodes.c"
        "${ZAX_VENDORED_ZLIB_DIR}/inffast.c"
        "${ZAX_VENDORED_ZLIB_DIR}/inflate.c"
        "${ZAX_VENDORED_ZLIB_DIR}/inftrees.c"
        "${ZAX_VENDORED_ZLIB_DIR}/infutil.c"
        "${ZAX_VENDORED_ZLIB_DIR}/trees.c"
        "${ZAX_VENDORED_ZLIB_DIR}/uncompr.c"
        "${ZAX_VENDORED_ZLIB_DIR}/zutil.c"
    )
    target_include_directories(zaxfceux_zlib PUBLIC "${ZAX_VENDORED_ZLIB_DIR}")
    if(MSVC)
        # zlib 1.1.4 predates every one of these diagnostics and triggers all of them.
        target_compile_options(zaxfceux_zlib PRIVATE /wd4996 /wd4244 /wd4267 /wd4018 /wd4133)
        target_compile_definitions(zaxfceux_zlib PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(zaxfceux_zlib PRIVATE -w)
    endif()
    set(ZAX_ZLIB_TARGET zaxfceux_zlib)
endif()

# ---------------------------------------------------------------------------------------------
# The core sources: upstream's SRC_CORE (src/CMakeLists.txt:382-619) minus `lua-engine.cpp`
# (`_S9XLUA_H` stays undefined, so every Lua block in the core compiles out) and minus
# `utils/backward.cpp` (a crash handler for the GUI, which wants libdw/libbfd). `boards/*` and
# `input/*` are globbed because the glob is exactly SRC_CORE's list -- checked file by file
# against it -- and a new board added upstream should join the build rather than be forgotten.
# ---------------------------------------------------------------------------------------------

set(ZAX_CORE_TOP
    asm.cpp cart.cpp cheat.cpp conddebug.cpp config.cpp debug.cpp debugsymboltable.cpp
    drawing.cpp emufile.cpp fceu.cpp fds.cpp file.cpp filter.cpp ines.cpp input.cpp
    ld65dbg.cpp movie.cpp netplay.cpp nsf.cpp oldmovie.cpp palette.cpp ppu.cpp profiler.cpp
    sound.cpp state.cpp unif.cpp video.cpp vsuni.cpp wave.cpp x6502.cpp
    utils/crc32.cpp utils/endian.cpp utils/general.cpp utils/guid.cpp utils/md5.cpp
    utils/memory.cpp utils/mutex.cpp utils/timeStamp.cpp utils/xstring.cpp
    # Not in SRC_CORE, but `utils/xstring.cpp` calls into it (UtfConverter::FromUtf8/ToUtf8) and
    # nothing links without it. Upstream's own vcxproj lists it; its CMake build gets away with
    # the omission because the Qt driver drags it in.
    utils/ConvertUTF.c
    # The in-tree minizip, which `file.cpp:48,192-249` uses to open a ROM inside a `.zip`. It is
    # kept rather than cut: the C API loads from memory and never reaches this path, but these two
    # files cost nothing, need no patch, and leave FCEUX's file loading as FCEUX wrote it.
    utils/unzip.cpp utils/ioapi.cpp
    # Filed under drivers/ upstream but core in every practical sense: `src/fceu.h:5` -- the
    # core's own main header -- includes `drivers/common/os_utils.h`, and `CheckFileExists` at
    # fceu.h:141 calls straight into it.
    drivers/common/os_utils.cpp
)
list(TRANSFORM ZAX_CORE_TOP PREPEND "${FCEUX_SRC}/")

file(GLOB ZAX_CORE_BOARDS CONFIGURE_DEPENDS "${FCEUX_SRC}/boards/*.cpp" "${FCEUX_SRC}/boards/*.c")
file(GLOB ZAX_CORE_INPUT CONFIGURE_DEPENDS "${FCEUX_SRC}/input/*.cpp")

add_library(zaxfceux STATIC
    ${ZAX_CORE_TOP}
    ${ZAX_CORE_BOARDS}
    ${ZAX_CORE_INPUT}
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxstubs.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxfceux.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxtiles.cpp"
)

# `zax/` comes first so that `#include "scmrev.h"` finds zax/scmrev.h (see that file).
target_include_directories(zaxfceux
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${FCEUX_SRC}"
)

# ZAX_FCEUX_CORE marks the core-only build in the few places FCEUX has to be told. Neither
# __WIN_DRIVER__ nor __QT_DRIVER__ nor _S9XLUA_H is defined, which is what removes the GUI, the
# TasEditor and Lua from the core's own files.
target_compile_definitions(zaxfceux PRIVATE ZAX_FCEUX_CORE)

if(MSVC)
    # `MSVC` (the bare name, not the compiler's own _MSC_VER) is what selects the Windows branch
    # of src/types.h:41 -- without it types.h reaches for <unistd.h>. Upstream's own CMake sets it
    # the same way at src/CMakeLists.txt:133. `LSB_FIRST`, which the old vcxproj also defines, is
    # dead in the core: it survives only in src/attic/ and the retired SDL driver.
    target_compile_definitions(zaxfceux PRIVATE
        MSVC _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE WIN32_LEAN_AND_MEAN NOMINMAX)
    # FCEUX's own warning level; the core is not ours to clean up.
    target_compile_options(zaxfceux PRIVATE /W1 /wd4996 /wd4244 /wd4267 /wd4018 /wd4805 /wd4309 /EHsc)
else()
    # HAVE_ASPRINTF as upstream's own UNIX branch sets it (src/CMakeLists.txt:283): without it
    # file.cpp:486 defines a static asprintf that glibc has already declared extern.
    target_compile_definitions(zaxfceux PRIVATE HAVE_ASPRINTF)
    target_compile_options(zaxfceux PRIVATE
        -Wno-write-strings -Wno-sign-compare -Wno-unused-variable -Wno-unused-but-set-variable
        -Wno-deprecated-declarations -Wno-class-memaccess -Wno-format-truncation
        -fno-strict-aliasing)
endif()

target_link_libraries(zaxfceux PUBLIC ${ZAX_ZLIB_TARGET})
if(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(zaxfceux PUBLIC Threads::Threads)
endif()

# The self-test: a C program, which is also a check that zaxfceux.h is usable from C.
add_executable(zaxfceux_selftest "${CMAKE_CURRENT_SOURCE_DIR}/zaxselftest.c")
target_link_libraries(zaxfceux_selftest PRIVATE zaxfceux)

# The link check. Linking an executable against the static archive proves nothing about the
# objects it did not happen to pull in -- that is how a whole set of missing driver stubs stayed
# invisible here at first. A *shared* library has to resolve every symbol of every object it
# contains, so this target is the real completeness proof. It is built from the same sources and
# then thrown away: what Zaxnes links is the static `zaxfceux`.
add_library(zaxfceux_linkcheck SHARED
    ${ZAX_CORE_TOP}
    ${ZAX_CORE_BOARDS}
    ${ZAX_CORE_INPUT}
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxstubs.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxfceux.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/zaxtiles.cpp"
)
target_include_directories(zaxfceux_linkcheck
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${FCEUX_SRC}")
target_compile_definitions(zaxfceux_linkcheck PRIVATE ZAX_FCEUX_CORE)
target_link_libraries(zaxfceux_linkcheck PRIVATE ${ZAX_ZLIB_TARGET})
if(MSVC)
    target_compile_definitions(zaxfceux_linkcheck PRIVATE
        MSVC _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(zaxfceux_linkcheck PRIVATE
        /W1 /wd4996 /wd4244 /wd4267 /wd4018 /wd4805 /wd4309 /EHsc)
    # A DLL with no exported symbol links to nothing unless the linker is told to allow it.
    set_target_properties(zaxfceux_linkcheck PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
else()
    target_compile_definitions(zaxfceux_linkcheck PRIVATE HAVE_ASPRINTF)
    target_compile_options(zaxfceux_linkcheck PRIVATE
        -Wno-write-strings -Wno-sign-compare -Wno-unused-variable -Wno-unused-but-set-variable
        -Wno-deprecated-declarations -Wno-class-memaccess -Wno-format-truncation
        -fno-strict-aliasing)
    # Refuse a shared object with an unresolved symbol instead of deferring to load time.
    target_link_options(zaxfceux_linkcheck PRIVATE -Wl,--no-undefined)
    target_link_libraries(zaxfceux_linkcheck PRIVATE Threads::Threads)
endif()
