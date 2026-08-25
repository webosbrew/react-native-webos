#!/bin/bash
# Cross-builds Hermes for arm-webos-linux-gnueabi.
#
# Two stages, as Hermes requires: a host build for the compilers (shermes and hermesc,
# which export ImportHostCompilers.cmake), then the target build that imports them.
#
# The webOS-specific settings:
#   HEAP_HV_PREFER32   Hermes' own mode for 32-bit systems: 32-bit encoding, boxed doubles
#   UNICODE_LITE       no ICU dependency
#   NAPI=OFF           the NAPI module loader wants dlopen; RN does not use it
#   BOOST_CONTEXT=0    the NDK has no libboost_context
#   -ldl               glibc only folded libdl into libc in 2.34; the NDK targets 2.12
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
sdk="${WEBOS_SDK:-/opt/arm-webos-linux-gnueabi_sdk-buildroot}"
toolchain="$sdk/share/buildroot/toolchainfile.cmake"
tag="${HERMES_TAG:-main}"
src="$here/hermes/src"
host="$here/hermes/build-host"
target="$here/hermes/build-webos"

[ -f "$toolchain" ] || { echo "No webOS NDK at $sdk - set WEBOS_SDK"; exit 1; }

if [ ! -d "$src" ]; then
    mkdir -p "$here/hermes"
    git clone --depth 1 --branch "$tag" https://github.com/facebook/hermes.git "$src"
fi

cmake -S "$src" -B "$host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DHERMES_ENABLE_DEBUGGER=OFF
ninja -C "$host" shermes hermesc

cmake -S "$src" -B "$target" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
    -DCMAKE_BUILD_TYPE=Release \
    -DIMPORT_HOST_COMPILERS="$host/ImportHostCompilers.cmake" \
    -DHERMES_ENABLE_DEBUGGER=OFF \
    -DHERMES_UNICODE_LITE=ON -DICU_FOUND=1 \
    -DHERMES_ENABLE_NAPI=OFF \
    -DHERMESVM_HEAP_HV_MODE=HEAP_HV_PREFER32 \
    -DHERMES_ALLOW_BOOST_CONTEXT=0 \
    -DCMAKE_EXE_LINKER_FLAGS="-ldl" \
    -DCMAKE_SHARED_LINKER_FLAGS="-ldl"
ninja -C "$target" libhermesvm.so hermes

echo
echo "hermes:      $target/bin/hermes"
echo "libhermesvm: $target/lib/libhermesvm.so"
echo "hermesc:     $host/bin/hermesc   (compiles JS to .hbc on the build machine)"
