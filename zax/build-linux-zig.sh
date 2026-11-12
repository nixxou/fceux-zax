#!/bin/sh
# Part of the Zaxnes fork of FCEUX (branch `zax`). Builds the core-only library with zig for the
# glibc baseline of Zaxnes's Linux package (cargo zigbuild, x86_64-unknown-linux-gnu.2.31), so
# that it links against the same C++ runtime and the same glibc as the rest of the binary.
# Run from the repository root: sh zax/build-linux-zig.sh [build dir] [zig target]
#   pip install ziglang
set -e
BUILDDIR="${1:-build-linux-zig}"
TARGET="${2:-x86_64-linux-gnu.2.31}"
TOOLS="$(pwd)/$BUILDDIR-tools"
mkdir -p "$TOOLS"
# -Wno-date-time: zig turns FCEUX's __DATE__ (config.cpp) into an error by default.
printf '#!/bin/sh\nexec python3 -m ziglang cc -target %s -Wno-date-time "$@"\n' "$TARGET" > "$TOOLS/cc"
printf '#!/bin/sh\nexec python3 -m ziglang c++ -target %s -Wno-date-time "$@"\n' "$TARGET" > "$TOOLS/c++"
printf '#!/bin/sh\nexec python3 -m ziglang ar "$@"\n' > "$TOOLS/ar"
printf '#!/bin/sh\nexec python3 -m ziglang ranlib "$@"\n' > "$TOOLS/ranlib"
chmod +x "$TOOLS/cc" "$TOOLS/c++" "$TOOLS/ar" "$TOOLS/ranlib"
if command -v ninja >/dev/null 2>&1; then GEN="Ninja"; else GEN="Unix Makefiles"; fi
cmake -S zax -B "$BUILDDIR" -G "$GEN" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$TOOLS/cc" -DCMAKE_CXX_COMPILER="$TOOLS/c++" \
    -DCMAKE_AR="$TOOLS/ar" -DCMAKE_RANLIB="$TOOLS/ranlib"
cmake --build "$BUILDDIR" -j"$(nproc)"
