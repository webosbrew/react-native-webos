# The prebuilt runtime: the half of an app that is not its JavaScript.
#
# rn-example and rn-official are the same program - same main.cpp, same link closure, and
# byte-identical after strip - because nothing about a React Native app for this platform
# is compiled in. What differs between two apps is the bundle, the assets and the appinfo.
#
# So the binary and its libraries are staged once, under a neutral name, as the thing an
# app installs from npm instead of building. scripts/package-webos.js turns this plus an
# app's JavaScript into an ipk, and needs no compiler to do it.
#
#   cmake --build build --target rn-runtime      ->  build/runtime/
#
# Captured at file scope: inside a function CMAKE_CURRENT_LIST_DIR is the *calling*
# file's directory, so using it below would look for StripStaged.cmake next to whichever
# CMakeLists called this. WebOSPackage.cmake keeps its own directory the same way.
set(WEBOS_RUNTIME_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(webos_add_runtime)
    cmake_parse_arguments(RT "" "TARGET;OUT;NAME;QREAL" "LIBS" ${ARGN})
    if (NOT RT_TARGET)
        message(FATAL_ERROR "webos_add_runtime: TARGET is required")
    endif ()
    if (NOT RT_OUT)
        set(RT_OUT "${CMAKE_BINARY_DIR}/runtime")
    endif ()
    if (NOT RT_NAME)
        set(RT_NAME rn-runtime)
    endif ()

    # A webOS 1 runtime is not called runtime/, because it is not interchangeable with one.
    #
    # Both builds staged their output under the same name: a tree configured for webOS 1
    # produced build-webos1/runtime/ and a tree configured for webOS 2.2.3 and up produced
    # build/runtime/, and scripts/package-webos.js --runtime <path> accepts either without
    # a word. That is how a webOS 1 binary reached a uh6100 on webOS 3.4.0, where it ran
    # until the first paint and died on an undefined _ZN6QColor8fromRgbFEffff - the two
    # differ by qreal, so the packaging step cannot tell them apart by looking inside
    # either. Naming the directory after the ABI is what makes the mistake visible while
    # the path is still being typed. app/abiguard.cpp catches the same mistake later, on
    # the set; this is the half of it that happens before an install.
    #
    # Only the float side is renamed. build/runtime/ has to keep its name: package-webos.js
    # resolves the alias `full` to build/runtime, and the published runtimes are named that
    # way already.
    if (qt5-abi-floor_QREAL STREQUAL "float")
        set(RT_OUT "${RT_OUT}-webos1")
    endif ()

    # Which qreal a module must have been built for, if it names any Qt type at all. The
    # floor ABI's, because that is the Qt this binary was linked against - except for a
    # compat runtime, which carries both halves and does not choose until app/compat.cpp has
    # asked the television. Its caller passes ANY, and abi.json then says `null`: not
    # "either is fine", but "this cannot be decided before the set is known".
    if (NOT RT_QREAL)
        if (qt5-abi-floor_QREAL STREQUAL "float")
            set(RT_QREAL 4)
        else ()
            set(RT_QREAL 8)
        endif ()
    endif ()

    set(_cmds
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${RT_OUT}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${RT_OUT}/lib"
            # Where an app stages the native modules it ships. Made empty rather than left
            # absent so that the shape of a runtime says what it accepts - platform/
            # ModuleLoader.cpp treats a missing directory as "this app has no native
            # modules", which is the ordinary case, so its absence would be indistinguishable
            # from the feature not existing.
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${RT_OUT}/lib/modules"
            # The public headers a module author compiles against.
            #
            # Here, in the runtime, rather than only in the repository: an app installs this
            # package from npm and never clones anything, so `#include
            # <react-native-webos/ModuleAbi.h>` has to resolve against something the package
            # contains. scripts/pack-runtime.sh tars the whole directory and publish.yml
            # unpacks it into the tarball, so staging it here is all it takes to ship it.
            #
            # This is also why the header includes nothing of this port's - see its own
            # comment. React Native's headers come from the app's own node_modules, which a
            # module author has anyway; nothing else of platform/ has to leave the tree.
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${WEBOS_RUNTIME_MODULE_DIR}/../include" "${RT_OUT}/include"
            # What this runtime IS, in the vocabulary a module's sidecar uses, so that
            # scripts/package-webos.js can refuse a mismatched module while there is still a
            # terminal to say so in - the check ModuleAbi.h calls the one that matters,
            # because SAM sends a native app's stderr to /dev/null and a developer's shell
            # does not. Written by the same script that writes a sidecar; see it for why one
            # writer describes both halves of a comparison.
            #
            # Beside the runtime and NOT in the ipk: like include/, it has no reader on a
            # television. package-webos.js skips both when it stages.
            COMMAND "${CMAKE_COMMAND}"
            "-DRUNTIME_ABI=ON"
            "-DCXX=${CMAKE_CXX_COMPILER}"
            "-DCXX_STD=${CMAKE_CXX_STANDARD}"
            "-DHEADER_DIR=${WEBOS_RUNTIME_MODULE_DIR}/../include"
            "-DHAVE_GLIBCXX=${RN_WEBOS_HAVE_GLIBCXX}"
            "-DHAVE_CXXABI=${RN_WEBOS_HAVE_CXXABI}"
            "-DQREAL_WIDTH=${RT_QREAL}"
            "-DOUT=${RT_OUT}/abi.json"
            -P "${WEBOS_RUNTIME_MODULE_DIR}/WriteModuleSidecar.cmake"
            # Named rn-app rather than after whichever example built it: appinfo.json's
            # "main" is what the shell runs, and an app writing its own appinfo should not
            # have to know which sample this came from.
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${RT_TARGET}>" "${RT_OUT}/rn-app")
    foreach (_lib IN LISTS RT_LIBS)
        list(APPEND _cmds COMMAND "${CMAKE_COMMAND}" -E copy "${_lib}" "${RT_OUT}/lib/")
    endforeach ()

    # Same reasoning as the ipk: stripped here, symbols kept in build/ for addr2line.
    list(APPEND _cmds
            COMMAND "${CMAKE_COMMAND}" "-DSTRIP=${CMAKE_STRIP}" "-DSTAGE=${RT_OUT}"
            "-DMAIN=rn-app" -P "${WEBOS_RUNTIME_MODULE_DIR}/StripStaged.cmake")

    add_custom_target(${RT_NAME}
            ${_cmds}
            DEPENDS ${RT_TARGET}
            COMMENT "Staging the prebuilt runtime in ${RT_OUT}"
            VERBATIM)
endfunction()
