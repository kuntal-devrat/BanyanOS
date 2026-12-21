#!/bin/sh
# Builds a static vinelinkd for the guest with the Android NDK. Usage: build_vinelinkd.sh [output dir] (ARCH=aarch64|x86_64|armv7a)
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
ndk="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
[ -n "$ndk" ] || { echo "Set ANDROID_NDK_HOME to your Android NDK folder" >&2; exit 1; }
case "$(uname -s)" in
    Darwin) host=darwin-x86_64 ;;
    *) host=linux-x86_64 ;;
esac
case "${ARCH:-aarch64}" in
    aarch64) triple=aarch64-linux-android26 ;;
    x86_64) triple=x86_64-linux-android26 ;;
    armv7a) triple=armv7a-linux-androideabi26 ;;
    *) echo "ARCH must be aarch64, x86_64 or armv7a" >&2; exit 1 ;;
esac
cc="$ndk/toolchains/llvm/prebuilt/$host/bin/$triple-clang"
[ -x "$cc" ] || { echo "No compiler at $cc" >&2; exit 1; }
out="${1:-$here/build}"
mkdir -p "$out"
"$cc" -std=gnu99 -O2 -Wall -Wextra -Werror -static -s -I"$here" -I"$here/../../app/src/main/cpp/link" "$here/vinelinkd.c" -o "$out/vinelinkd" -pthread
echo "Built $out/vinelinkd"
