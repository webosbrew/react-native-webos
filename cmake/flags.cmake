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

# react-native-tvos gates every TV prop on Apple's TARGET_OS_TV - nextFocusUp/Down/Left/
# Right, hasTVPreferredFocus, isTVSelectable, autoFocus, trapFocus*, scrollSnapAlign and
# scrollSnapOffset on the view, scrollAnimationEnabled and snapToItemPadding on the scroll
# view. The headers do not include TargetConditionals.h, so on any build that is not Apple's
# the macro is simply undefined and the whole block compiles as #if 0: the props do not
# exist, and an app that sets one gets silence.
#
# The name is a lie on a webOS television and there is no honest alternative - the fork
# spells it this way and this port does not get to rename it. What makes it safe is that
# the lie is contained and checkable. Exactly seven files in ReactCommon mention the macro:
# BaseViewProps.h and .cpp, BaseScrollViewProps.h and .cpp, propsConversions.h, primitives.h
# - all prop plumbing - and RCTAttributedTextUtils.mm, which is Objective-C++ and is never
# compiled here. Nothing behind it is Apple-specific: std::optional<int>, bool, std::string.
# Anything that were Apple-only would fail loudly at compile rather than quietly at runtime,
# which is the property that makes this worth doing at all.
#
# Defining it in C++ is only half. View configs are static on this platform - js/setup.js
# says so - so the props must also be named in js/BaseViewConfig.webos.js, or they are
# dropped in JavaScript before they ever reach the shadow tree.
# Checked rather than assumed, because the failure without a check is a wall of "no member
# named nextFocusUp in ViewProps" from platform/ - which reads like this port is broken
# rather than like the wrong react-native is installed. Same lesson as the Hermes checkout:
# a precondition that is cheap to test should be tested where it can still be explained.
#
# RN_DIR is set by cmake/react-native.cmake, which the root CMakeLists includes AFTER this
# file, so the default path is spelled out here for the ordinary case and an override is
# honoured if somebody passed one.
if (DEFINED RN_DIR)
    set(_rn_for_tv_check "${RN_DIR}")
else ()
    set(_rn_for_tv_check "${CMAKE_CURRENT_LIST_DIR}/../node_modules/react-native")
endif ()
set(_base_view_props
        "${_rn_for_tv_check}/ReactCommon/react/renderer/components/view/BaseViewProps.h")
if (EXISTS "${_base_view_props}")
    file(STRINGS "${_base_view_props}" _tv_prop_line REGEX "nextFocusUp" LIMIT_COUNT 1)
    if (NOT _tv_prop_line)
        message(FATAL_ERROR
                "The react-native at ${_rn_for_tv_check} has no TV props.\n"
                "This platform builds against react-native-tvos, which adds nextFocusUp, "
                "hasTVPreferredFocus, trapFocus* and the rest to ViewProps. Install it "
                "under the react-native name:\n"
                "  \"react-native\": \"npm:react-native-tvos@0.86.2-0\"\n")
    endif ()
endif ()

add_compile_definitions(TARGET_OS_TV=1)

# Whoever built rn-app should not be legible in it. `strings build/runtime/rn-app` used to
# print 47 copies of this checkout's absolute path - the developer's home directory,
# shipped to every television - because assert(), the RN logging macros and folly's
# CHECK() all expand __FILE__, and CMake compiles from absolute paths. It also means the
# same source builds to different bytes in two different checkouts, which is the same
# reproducibility problem the hermesc stage path was on the JavaScript side (see
# scripts/package-webos.js): an artefact you cannot hash twice to the same value cannot be
# checked against its source.
#
# -ffile-prefix-map is the one flag that covers all three places a path leaks - __FILE__
# (-fmacro-prefix-map), DWARF (-fdebug-prefix-map) and profiling output - so the older
# two-flag spelling is not needed. It wants GCC 8 or clang 10; verified accepted, and
# verified to actually rewrite __FILE__, on all three compilers this builds with: the NDK's
# arm-webos-linux-gnueabi-gcc 14.2.0, a Debian 12 host gcc 12.2.0, and clang 14.0.6 for the
# webos-clang-toolchain path. Nothing this old is a plausible floor, so there is no version
# gate here the way there is for -Wchanges-meaning above.
#
# CMAKE_SOURCE_DIR is the repository root - flags.cmake is included from the top-level
# CMakeLists - and build/ lives under it, so build/_deps/qtdeclarative-src and the codegen
# output are covered by the same mapping. C and CXX only: the qt5/ link stubs are .S, and
# the assembler is not a compiler.
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.>")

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
