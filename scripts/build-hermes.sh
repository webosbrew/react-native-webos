#!/bin/bash
# Cross-builds Hermes for arm-webos-linux-gnueabi.
#
# Two stages, as Hermes requires: a host build for the compilers (shermes and hermesc,
# which export ImportHostCompilers.cmake), then the target build that imports them.
#
# The webOS-specific settings:
#   MADV_HUGEPAGE            glibc 2.12's headers predate Linux 2.6.38; the TV's 4.4
#                            kernel has the syscall, so defining the constant is enough
#   COMPRESSED_POINTERS=OFF  meaningless on a 32-bit target, and its default is on
#   INDIRECT_THREADING=OFF   the computed-goto interpreter. Built with GCC for armv7 it
#                            jumps to a garbage address on the first bytecode dispatch -
#                            the kernel reports "Unhandled prefetch abort ... at
#                            0x79532072", an address made of ASCII bytes. Hermes is
#                            developed with Clang, where this path is exercised
#   UNICODE_LITE             no ICU dependency
#   JSI_DIR                  build against React Native's JSI rather than the copy Hermes
#                            vendors. Two JSI implementations in one process is an ODR
#                            violation with a SIGBUS at the end of it: RN compiles
#                            ReactCommon/jsi, Hermes exports its own, and whichever the
#                            loader binds first decides the object layout everyone uses
#   -ldl                     glibc only folded libdl into libc in 2.34; the NDK targets 2.12
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
sdk="${WEBOS_SDK:-/opt/arm-webos-linux-gnueabi_sdk-buildroot}"
# Hermes is built with Clang: the GCC build of the pinned version jumps to a garbage
# address during VM init on armv7. HERMES_TOOLCHAIN=gcc to go back. React Native's own
# C++ still builds with GCC - both use libstdc++ and the Itanium ABI, so they mix.
case "${HERMES_TOOLCHAIN:-clang}" in
    gcc)
        toolchain="$sdk/share/buildroot/toolchainfile.cmake"
        # The Clang toolchain file carries these itself; buildroot's does not.
        extra_args=(
            -DCMAKE_CXX_FLAGS="-DMADV_HUGEPAGE=14 -DMADV_NOHUGEPAGE=15"
            -DCMAKE_EXE_LINKER_FLAGS="-ldl"
            -DCMAKE_SHARED_LINKER_FLAGS="-ldl")
        ;;
    *)
        toolchain="$here/cmake/webos-clang-toolchain.cmake"
        extra_args=()
        ;;
esac
# React Native pins a Hermes version and builds against its API. It records *two*:
# sdks/.hermesversion and sdks/.hermesv1version. The second is the one to use here,
# because it is the exact version of the `hermes-compiler` npm package React Native
# depends on - so the bytecode that prebuilt compiler emits (HBC 98) is the bytecode this
# VM reads, and no compiler has to be built or shipped to compile a bundle. Building
# .hermesversion (hermes-v0.17.0, HBC 96) instead means every consumer needs a hermesc of
# their own for their own host architecture. Building main is how you get "MicrotaskQueue
# must be enabled" - RN 0.86 configures a runtime option that newer Hermes has removed.
rn="${RN_DIR:-$here/node_modules/react-native}"
pinned=$(tr -d '\n' < "$rn/sdks/.hermesv1version" 2>/dev/null | sed 's/hermes-engine.*//')
tag="${HERMES_TAG:-${pinned:-main}}"
echo "hermes: $tag"
src="$here/hermes/src"
host="$here/hermes/build-host"
target="$here/hermes/build-webos"

# HERMES_HOST_ONLY builds the compilers and the host VM and stops.
#
# The host half needs no NDK at all - it is an ordinary x86-64 build - and something that
# only renders on a desktop should not have to install a 1.2 GB cross toolchain to get it.
# build.yml's smoke job is exactly that case: it builds rn-host and nothing for a
# television, and its Hermes fallback used to run this script whole and die on the line
# below with a message about a toolchain it has no reason to own.
host_only="${HERMES_HOST_ONLY:-}"

if [ -z "$host_only" ]; then
    [ -f "$toolchain" ] || { echo "No webOS NDK at $sdk - set WEBOS_SDK"; exit 1; }
fi

if [ ! -d "$src" ]; then
    mkdir -p "$here/hermes"
    git clone --depth 1 --branch "$tag" https://github.com/facebook/hermes.git "$src"
fi

# Hermes is not fully correct on 32-bit; patches/ carries the fixes, with the reasoning
# in each file's header. Applied here rather than committed into the checkout so that
# re-running against a different Hermes tag is a matter of deleting hermes/src.
for patch in "$here"/patches/hermes-*.patch; do
    [ -e "$patch" ] || continue
    if git -C "$src" apply --check "$patch" 2>/dev/null; then
        git -C "$src" apply "$patch"
        echo "applied $(basename "$patch")"
    elif git -C "$src" apply --reverse --check "$patch" 2>/dev/null; then
        :  # already applied
    else
        echo "$(basename "$patch") does not apply to $tag - check it is still needed"; exit 1
    fi
done

# The debugger is ON for the host and OFF for the television. It costs size, which a TV
# cares about and a development machine does not - and React Native's own CMake asks for
# -DHERMES_ENABLE_DEBUGGER=1 whenever CMAKE_BUILD_TYPE matches Debug, so without it here
# the host target cannot be built as Debug at all. Verified not to change what hermesc
# emits: the bytecode is byte-identical to the npm compiler's either way.
cmake -S "$src" -B "$host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DHERMES_ENABLE_DEBUGGER=ON
# hermesc compiles bundles; shermes compiles Hermes' own built-in JavaScript into the lean
# VM's internal unit, so it is needed to build libhermesvmlean.so even though nothing here
# compiles anything with it.
# libhermesvm.so for the host as well as the target: cmake/hermes.cmake uses it for the
# host build (-DRN_WEBOS_HOST=ON), which renders the same tree on a desktop.
ninja -C "$host" hermesc shermes libhermesvm.so

if [ -n "$host_only" ]; then
    echo
    echo "hermes (host only): $host/lib/libhermesvm.so"
    echo "hermesc:            $host/bin/hermesc"
    exit 0
fi

cmake -S "$src" -B "$target" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
    -DCMAKE_BUILD_TYPE=Release \
    -DIMPORT_HOST_COMPILERS="$host/ImportHostCompilers.cmake" \
    -DHERMES_ENABLE_DEBUGGER=OFF \
    -DHERMES_UNICODE_LITE=ON -DICU_FOUND=1 \
    -DJSI_DIR="$rn/ReactCommon/jsi" \
    -DHERMESVM_ALLOW_COMPRESSED_POINTERS=OFF \
    -DHERMESVM_INDIRECT_THREADING=OFF \
    -DHERMESVM_ALLOW_INLINE_ASM=OFF \
    "${extra_args[@]}"
# Two VMs, and the difference is the compiler. libhermesvm.so can compile JavaScript at
# runtime, which is what the dev server and eval() need; libhermesvmlean.so cannot, and is
# 1.8 MB smaller for it. An app developed against Metro needs the first; an app shipped as
# bytecode can take the second.
ninja -C "$target" libhermesvm.so libhermesvmlean.so hermes

echo
echo "hermes:    $target/bin/hermes"
echo "libhermesvm: $target/lib/libhermesvm.so"
echo "  lean:      $target/lib/libhermesvmlean.so   (no compiler, 1.8 MB smaller)"
echo "hermesc:   $host/bin/hermesc   (compiles JS to .hbc on the build machine)"
