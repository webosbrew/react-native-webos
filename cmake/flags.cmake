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
# -Wchanges-meaning is GCC 14, which is what the NDK ships. A development host is often
# older - Debian 12 is GCC 12 - and GCC treats -Wno-error= for a warning it does not know
# as an error itself, so asking for it unconditionally breaks the host build on the first
# file. Gated by version rather than by target: it is a fact about the compiler.
# ReactCommon has several of these - `using ConcreteState = ConcreteState<StateDataT>`
# inside a template, and ConcreteShadowNode::Props beside class Props - and clang accepts
# them all. GCC does not, and the two GCC generations disagree about how loudly:
#
#   GCC 14   a named warning, -Wchanges-meaning, which can be downgraded
#   GCC 12   an error by default, downgraded only by -fpermissive
#
# Asking for the 14 flag on 12 is itself an error ("no option -Wchanges-meaning"), so this
# is by version rather than by target - the NDK is 14, a development desktop is often not.
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    if (CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 14)
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=changes-meaning>")
    else ()
        add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>")
        # Six ReactCommon headers write `class RN_EXPORT [[deprecated(...)]] Name`, which
        # puts a C++ attribute after a GNU one. GCC 14 and clang parse it; GCC 12 does not,
        # and the result is a wall of errors that look like a broken header rather than a
        # dialect difference. RN_EXPORT is only ever visibility("default"), and upstream
        # already defines it empty on platforms that do not want it - so emptying it moves
        # the attribute into the position every compiler accepts. Nothing is being shipped
        # from a build that needs this.
        add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-DRN_EXPORT=>")
    endif ()
endif ()

# SPIKE: react-native-tvos gates its TV props on Apple's TARGET_OS_TV, and does not include
# TargetConditionals.h - so on any non-Apple build the block is #if 0 and nextFocusUp,
# hasTVPreferredFocus, trapFocus*, autoFocus and the ScrollView TV props all vanish.
#
# Seven files in ReactCommon mention the macro; six are prop plumbing (view and scrollview
# props, their conversions, TVParallaxProperties) and the seventh is an Objective-C++ .mm
# this port never compiles. Nothing behind it is Apple-specific - std::optional<float>,
# bool, Float - so turning it on is safe here even though the name is a lie on webOS.
add_compile_definitions(TARGET_OS_TV=1)

add_compile_options(
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=class-memaccess>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=maybe-uninitialized>"
        # Off rather than merely not-an-error. `#pragma mark` is Xcode's code-folding
        # marker; React Native uses it in about three thousand places across its headers,
        # GCC does not implement it, and the result was 1661 of this build's 1853 warnings.
        # Nothing here would ever write one, so the only thing the warning could report is
        # somebody else's editor hint - while burying the hundred-odd warnings that are
        # about this code. The other -Wno-error= lines below stay as they are: those
        # warnings say something, they just must not stop the build.
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unknown-pragmas>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=pragmas>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=return-type>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=sign-compare>"
        # SHELL: stops CMake de-duplicating the two -include flags into one; cstdint is
        # C++-only, so the C sources must not see it.
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include ${RN_WEBOS_COMPAT_DIR}/webos_compat.h>")
