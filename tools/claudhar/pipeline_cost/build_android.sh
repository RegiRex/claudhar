#!/bin/sh
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
#
# Builds claudhar-pipeline-cost for ARM64 Android (API 29 and later) with an Android NDK.
# Usage: build_android.sh [NDK folder] [output file]. The NDK folder defaults to
# $ANDROID_NDK_LATEST_HOME, then $ANDROID_NDK_HOME; the output to claudhar-pipeline-cost
# beside this script. The Vulkan headers are the repository's (externals/vulkan-headers),
# so that the tool is compiled against the same ones as the emulator.
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
NDK="${1:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}}"
OUT="${2:-$HERE/claudhar-pipeline-cost}"
if [ -z "$NDK" ] || [ ! -d "$NDK/toolchains/llvm/prebuilt" ]; then
    echo "error: give the NDK folder as the first argument or set ANDROID_NDK_HOME" >&2
    exit 1
fi
if [ ! -f "$ROOT/externals/vulkan-headers/include/vulkan/vulkan.h" ]; then
    echo "error: run git submodule update --init externals/vulkan-headers first" >&2
    exit 1
fi
"$NDK"/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android29-clang++ \
    -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -static-libstdc++ \
    -I "$ROOT/externals/vulkan-headers/include" \
    "$HERE/pipeline_cost.cpp" -o "$OUT" -lvulkan
echo "built $OUT"
