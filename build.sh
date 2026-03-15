#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 borj404

# Development build script. For installation use ./install.sh

set -euo pipefail

if [[ -t 1 ]]; then
    C_G=$'\033[0;32m' C_Y=$'\033[1;33m' C_N=$'\033[0m'
else
    C_G="" C_Y="" C_N=""
fi

info() { printf '%s[+]%s %s\n' "$C_G" "$C_N" "$1"; }
warn() { printf '%s[!]%s %s\n' "$C_Y" "$C_N" "$1" >&2; }

BUILD_TYPE="Release" CLEAN=0

for arg in "$@"; do
    case "$arg" in
        --debug) BUILD_TYPE="Debug" ;;
        --clean) CLEAN=1 ;;
        --help) echo "Usage: $0 [--debug] [--clean]"; exit 0 ;;
    esac
done

((CLEAN)) && { info "Cleaning..."; rm -rf build cmake-build-* .cache 2>/dev/null || true; }

if [[ -f build/CMakeCache.txt ]]; then
    cached=$(grep -m1 'CMAKE_BUILD_TYPE:' build/CMakeCache.txt 2>/dev/null | cut -d= -f2)
    [[ -n "$cached" && "$cached" != "$BUILD_TYPE" ]] && { info "Build type changed, cleaning..."; rm -rf build; }
fi

info "Configuring ($BUILD_TYPE)..."
mkdir -p build && cd build
cmake_opts=(-DCMAKE_BUILD_TYPE="$BUILD_TYPE")
ldconfig -p 2>/dev/null | grep -q libonnxruntime && cmake_opts+=(-DENABLE_SEGMENTATION=ON)
cmake "${cmake_opts[@]}" .. >/dev/null

info "Building..."
make -j"$(nproc)"

if [[ -x dimveil ]]; then
    printf '\n%sDone!%s  ./build/dimveil --help\n\n' "$C_G" "$C_N"
else
    warn "Build failed"
    exit 1
fi
