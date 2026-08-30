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
        # -Wno-, not -Wno-error=. React Native applies -Werror per target, after
        # anything set on the directory, so -Wno-error= here never decides anything -
        # and its own targets cannot be given a later flag. A warning turned OFF is
        # never emitted, so -Werror has nothing to promote and order stops mattering.
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-changes-meaning>")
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
        # These four are OFF, not merely not-an-error, and that distinction is the whole
        # reason a clean build works. -Wno-error= cannot win here: React Native applies
        # -Werror per target, which lands after anything set on the directory - ours at
        # position 65 of the command line, theirs at 77 - and its own targets are not ours
        # to add a later flag to. But -Werror only promotes warnings that are EMITTED, and
        # a warning turned off is never emitted, so -Wno- decides the question wherever it
        # sits. Same trick as -Wno-unknown-pragmas above.
        #
        # Every one of them is a diagnostic about React Native's own headers under GCC.
        # React Native is developed and CI'd with clang, where they do not fire; none is
        # this port's to fix, and none says anything about this port's code.
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-return-local-addr>"     # react/bridging/Base.h
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-pessimizing-move>"      # react/bridging/Convert.h
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-subobject-linkage>"     # jsinspector-modern
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-local-typedefs>"  # glog's logging.h
        # React Native deprecating its own legacy architecture, in headers this port has to
        # include. Turned back ON for this port's own targets, after their -Werror, so that
        # a deprecated QT call here still says so - see cmake/platform.cmake.
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated-declarations>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=return-type>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=sign-compare>"
        # SHELL: stops CMake de-duplicating the two -include flags into one; cstdint is
        # C++-only, so the C sources must not see it.
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include ${RN_WEBOS_COMPAT_DIR}/webos_compat.h>")
