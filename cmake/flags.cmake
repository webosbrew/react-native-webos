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

add_compile_options(
        -Wno-error
        -Wno-error=class-memaccess
        -Wno-error=maybe-uninitialized
        -Wno-error=unknown-pragmas
        -Wno-error=pragmas
        -Wno-error=return-type
        -Wno-error=sign-compare
        -Wno-error=changes-meaning
        # SHELL: stops CMake de-duplicating the two -include flags into one; cstdint is
        # C++-only, so the C sources must not see it.
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>"
        "SHELL:-include ${RN_WEBOS_COMPAT_DIR}/webos_compat.h")
