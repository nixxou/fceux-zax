#!/bin/sh
# Part of the Zaxnes fork of FCEUX (branch `zax`). Configures and builds the core-only library
# with g++ + Ninja (or Make). Run from the repository root: sh zax/build-linux.sh [build dir]
set -e
BUILDDIR="${1:-build-linux}"
if command -v ninja >/dev/null 2>&1; then GEN="Ninja"; else GEN="Unix Makefiles"; fi
cmake -S zax -B "$BUILDDIR" -G "$GEN" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILDDIR" -j"$(nproc)"
