# What this toolchain needs that React Native's own flags do not provide.
#
# Two separate problems, and it is worth keeping them apart:
#
#   glibc 2.12   the NDK targets it deliberately, which is what makes binaries run on
#                every webOS release. Missing constants and wrappers are patched in
#                compat/webos_compat.h rather than worked around per call site.
#
#   GCC vs clang RN is developed and CI'd with clang and compiles with -Werror. GCC's
#                warning set differs enough that the whole tail is noise: Apple's
#                "#pragma mark", clang-only "#pragma GCC diagnostic" names, folly's F14
#                memcpy of non-trivial iterators, GCC 14's -Wchanges-meaning. None of
#                them indicate a real defect on this platform.
#
# The one that is a genuine upstream bug rather than a difference of opinion is <cstdint>:
# RN reaches for uint8_t and friends without including it, which works only because libc++
# leaks it transitively. libstdc++ 14 does not.

set(RN_WEBOS_COMPAT_DIR "${CMAKE_CURRENT_LIST_DIR}/../compat" CACHE INTERNAL "")

# Every one of these is a compiler flag, and the assembler is not a compiler: the Qt link
# stubs in qt5/ are .S files, and a -include of a C header makes the assembler try to
# assemble <sys/socket.h>. Hence the COMPILE_LANGUAGE guards throughout.
add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=class-memaccess>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=maybe-uninitialized>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=unknown-pragmas>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=pragmas>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=return-type>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=sign-compare>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=changes-meaning>"
        # SHELL: stops CMake de-duplicating the two -include flags into one; cstdint is
        # C++-only, so the C sources must not see it.
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include ${RN_WEBOS_COMPAT_DIR}/webos_compat.h>")
