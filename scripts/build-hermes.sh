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
#   UNICODE_QT               platform_unicode through QLocale/QString/QDateTime, which is
#                            the ICU libQt5Core already links on every set. Replaces
#                            UNICODE_LITE, whose convertToCase and normalize have empty
#                            bodies and whose dateFormat returns the string "dateFormat
#                            not implemented" - so toUpperCase, normalize, localeCompare
#                            and toLocaleDateString were all silently wrong on a
#                            television. Passed to BOTH configures below on purpose: the
#                            host used to get Hermes' default and link the desktop's ICU,
#                            which is why no check in this repository ever saw it. See
#                            patches/hermes-platform-unicode-qt.patch and issue #43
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
# HERMES_UNICODE_QT here as well as on the target, and that is the whole point of it.
# The host build used to take Hermes' default - system ICU - while the television took
# UNICODE_LITE, so rn-host, which is the target every automated check in this repository
# runs against, had WORKING Unicode and the set did not. A bug that only exists where
# nothing looks is not a bug anyone finds. Both halves now compile the same
# PlatformUnicodeQt.cpp, so the desktop's answers are the television's answers.
# This is what makes the host need Qt5 development headers to build Hermes at all; it
# already needed them for rn-host itself, see qt5/CMakeLists.txt.
cmake -S "$src" -B "$host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DHERMES_ENABLE_DEBUGGER=ON \
    -DHERMES_UNICODE_QT=ON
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

# The Qt the TARGET half links: a stub, never the NDK's real libQt5Core.
#
# qt5/CMakeLists.txt says why for the application - "Qt5::Core is deliberately never
# linked, because that would put the NDK's 5.15 library on the link line and undo
# everything above" - and Hermes needs the same treatment now that platform_unicode is
# Qt-backed. Linking the NDK's copy was tried and produced a binary that
# webosbrew-ipk-verify rejected on all fourteen firmwares: the NDK's library carries
# glibc-style symbol versions, so every reference came out `...@Qt_5` while the dumps
# record bare names, and webOS 1's Qt 5.0 has no version definitions at all.
#
# Headers still come from the NDK, which is what find_package(Qt5) in Hermes' own
# lib/Platform/Unicode/CMakeLists.txt is for. Only the library is swapped.
#
# Inside "$target" so that it is cached and restored with the build it belongs to; build.yml
# caches hermes/build-webos and would otherwise restore a CMakeCache naming a file that no
# longer exists. Never shipped: it exports addresses of a four-byte dummy and exists only to
# satisfy the linker and to stamp DT_NEEDED libQt5Core.so.5 onto libhermesvm.so.
qt_stub="$target/qt-stub"
mkdir -p "$qt_stub"
python3 "$here/scripts/qt-core-stub.py" \
    --data "${WEBOS_FW_DATA_DIR:-/usr/share/webosbrew/compat-checker/data}" \
    --cache "$qt_stub/fw" \
    --firmware "${QT5_FLOOR_FIRMWARE:-03.40.82.01-HE_DTV_W21P_AFADATAA}" \
    --firmware "${QT5_SECOND_FIRMWARE:-03.23.06.01-HE_DTV_WT1M_AFAAABAA}" \
    --soname libQt5Core.so.5 --out "$qt_stub/libQt5Core.S"
"$sdk/bin/arm-webos-linux-gnueabi-gcc" -shared -nostdlib \
    -Wl,-soname,libQt5Core.so.5 -o "$qt_stub/libQt5Core.so.5" "$qt_stub/libQt5Core.S"

# HERMES_MEMORY_INSTRUMENTATION, on, and it has to be said explicitly here.
#
# Its default in Hermes is ${HERMES_ENABLE_DEBUGGER} (hermes/src/CMakeLists.txt:247), and the
# line below turns the debugger off - so this build had it off by inheritance rather than by
# anybody deciding it. What it gates is createSnapshotToFile: the Chrome-format
# .heapsnapshot that DevTools' Comparison view diffs, which is the only instrument that
# answers "WHICH objects are being retained, and by what" rather than "how many bytes".
#
# On a desktop that is a convenience - the host Hermes has had it all along, because its
# configure asks for the debugger. On a television it is the whole answer. Every memory
# finding this port has - #72's 17 MB/min, #73's 4 MB staircase - came from RSS sampled from
# outside, which cannot tell a retained object from a segment the GC has not released, and
# both issues are open BECAUSE that instrument ran out. A set is also the only place the
# question can be asked at all: the desktop's numbers did not survive hardware once, and
# there is no reason to trust that they would the next time.
#
# Without it the method still links - the jsi::Instrumentation virtual is always there - and
# throws std::logic_error from its body, which platform/HeapLog.cpp catches and reports.
# heapLog itself needs none of this: getHeapInfo and collectGarbage are ungated and work on
# the Hermes already on the set.
#
# The cost is a rebuild and some size; it changes every compile line in the VM, because it
# is an add_definitions. It is NOT an ABI hazard for this port even though it changes the
# layout of Hermes' internal VTable: nothing outside libhermesvm.so includes a header that
# reads it - platform/JSRuntimeFactory.cpp is the only file here that includes
# <hermes/hermes.h> at all, and that header reaches only Public/RuntimeConfig.h and jsi.
cmake -S "$src" -B "$target" -G Ninja \
    -DHERMES_QT_CORE_LIBRARY="$qt_stub/libQt5Core.so.5" \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
    -DCMAKE_BUILD_TYPE=Release \
    -DIMPORT_HOST_COMPILERS="$host/ImportHostCompilers.cmake" \
    -DHERMES_ENABLE_DEBUGGER=OFF \
    -DHERMES_MEMORY_INSTRUMENTATION=ON \
    -DHERMES_UNICODE_QT=ON -DHERMES_UNICODE_LITE=OFF -DICU_FOUND=1 \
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
