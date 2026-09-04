# Cross-compiling for webOS with Clang instead of the NDK's GCC.
#
# Used for Hermes only. React Native's own C++ builds fine with GCC, but Hermes is
# developed and shipped with Clang - Android's armv7 builds of the version React Native
# pins are Clang builds - so this is the compiler upstream actually tests.
#
# It arrived as a suspect rather than as a policy, and the outcome is worth keeping: v0.17
# died inside makeHermesRuntime() on the TV with "Unhandled prefetch abort ... at
# 0x6f206570", which is not an address but the bytes "pe o" out of the middle of a string
# literal, and GCC 14 miscompiling an engine developed with Clang was the obvious first
# guess. It crashed identically built with Clang, which ruled the compiler out - the fault
# was Hermes' own kMaxNumFields, 8 field offsets per cell kind where a 32-bit build needs 9,
# raised by patches/hermes-metadata-max-fields.patch. So nothing here is a workaround for a
# GCC bug; the toolchain was simply kept afterwards.
#
# Mixing the two compilers is safe here: both use the Itanium C++ ABI and the same
# libstdc++, so the only thing that must match exactly is the ARM ABI itself. The NDK's
# GCC reports:
#
#   -march=armv7-a+mp+sec+neon-fp16  -mcpu=cortex-a9  -mfloat-abi=softfp
#   -mfpu=neon-fp16                  ARM mode, not Thumb
#
# softfp in particular: getting that wrong passes floats in the wrong registers and fails
# in ways that look like anything but a float ABI mismatch.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

if (NOT DEFINED WEBOS_SDK)
    set(WEBOS_SDK "/opt/arm-webos-linux-gnueabi_sdk-buildroot")
endif ()

set(_triple armv7-unknown-linux-gnueabi)
set(_sysroot "${WEBOS_SDK}/arm-webos-linux-gnueabi/sysroot")
set(_cxx_headers "${WEBOS_SDK}/arm-webos-linux-gnueabi/include/c++/14.2.0")

find_program(CLANG_C_COMPILER NAMES clang-19 clang-18 clang-17 clang-16 clang-15 clang-14 clang REQUIRED)
find_program(CLANG_CXX_COMPILER NAMES clang++-19 clang++-18 clang++-17 clang++-16 clang++-15 clang++-14 clang++ REQUIRED)

set(CMAKE_C_COMPILER "${CLANG_C_COMPILER}")
set(CMAKE_CXX_COMPILER "${CLANG_CXX_COMPILER}")
set(CMAKE_C_COMPILER_TARGET "${_triple}")
set(CMAKE_CXX_COMPILER_TARGET "${_triple}")
set(CMAKE_SYSROOT "${_sysroot}")

set(_gcc_runtime "${WEBOS_SDK}/lib/gcc/arm-webos-linux-gnueabi/14.2.0")

# -B and the -L pair are what let Clang link at all here: it needs the GCC runtime bits
# (crtbeginS.o, libgcc) and, crucially, the sysroot's own /usr/lib/libc.so, which is a
# linker script rather than a library. Without that last path the link fails on
# GLIBC_PRIVATE symbols inside libpthread, which is a confusing way to be told "you linked
# libc the wrong way".
set(_arm_flags "-mcpu=cortex-a9 -mfloat-abi=softfp -mfpu=neon-fp16 -marm")
string(APPEND _arm_flags " --gcc-toolchain=${WEBOS_SDK}")
string(APPEND _arm_flags " -B${_gcc_runtime} -L${_gcc_runtime}")
string(APPEND _arm_flags " -L${_sysroot}/usr/lib -L${_sysroot}/lib")
string(APPEND _arm_flags " --ld-path=${WEBOS_SDK}/bin/arm-webos-linux-gnueabi-ld")

# Facts about this target rather than about any one project: glibc 2.12's headers predate
# MADV_HUGEPAGE (the TV's 4.4 kernel has the syscall); dlopen lives in libdl until glibc
# 2.34; clock_gettime lives in librt until 2.17.
string(APPEND _arm_flags " -DMADV_HUGEPAGE=14 -DMADV_NOHUGEPAGE=15")

# ASM is a separate language to CMake, and one nothing here needed until Hermes began
# vendoring boost::context - whose stack switching is hand-written .S per architecture.
# Without a target triple the assembler is the host's: an ARM file then fails on its very
# first line, ".syntax unified", as "unknown directive", and every mnemonic after it.
set(CMAKE_ASM_COMPILER "${CLANG_C_COMPILER}")
set(CMAKE_ASM_COMPILER_TARGET "${_triple}")
set(CMAKE_ASM_FLAGS_INIT "${_arm_flags}")

set(CMAKE_C_FLAGS_INIT "${_arm_flags}")
# libstdc++ from the NDK, found explicitly: clang otherwise reaches for the host's
# cross-gcc headers, which are for a different target entirely.
set(CMAKE_CXX_FLAGS_INIT "${_arm_flags} -nostdinc++ -isystem ${_cxx_headers} -isystem ${_cxx_headers}/arm-webos-linux-gnueabi")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_arm_flags} -ldl -lrt")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_arm_flags} -ldl -lrt")

set(CMAKE_FIND_ROOT_PATH "${_sysroot}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
