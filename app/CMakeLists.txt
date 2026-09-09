# The example app, as an ipk.
#
# Nothing Qt is packaged: every webOS TV already has Qt Core, Gui, Qml and Quick, because
# LSM - the surface manager the whole UI lives in - is a Qt Quick compositor. ../qt5 links
# this against webOS 6.4's symbol table, so the linker refuses anything newer than the
# oldest set this is meant to run on.
#
# What is packaged is what the TV does not have: libstdc++ (the NDK's GCC 14 emits calls
# tagged GLIBCXX_3.4.29 and .31; the newest a TV has is 6.0.25) and Hermes.

include(seal)

# The Qt ABI check, on the two executables that contain one ABI and therefore have nothing
# to select between. app/compat.cpp is the same question asked by the compat binary, which
# uses the answer to pick a half; these can only use it to refuse, and refusing at the top
# of main() is what replaces dying at the first paint on a set whose Qt this was not built
# for. app/abiguard.cpp says what that looked like. The compat targets below deliberately
# do not list this source: they have already chosen, and a second opinion could only agree
# or contradict.
#
# The definition is the word qt5/CMakeLists.txt read off the floor firmware's dump - float
# or double - handed to the one file that needs it rather than to everything compiled here,
# and it is a type name because the guard asks sizeof about it rather than comparing text.
set_source_files_properties(abiguard.cpp PROPERTIES
        COMPILE_DEFINITIONS "RN_WEBOS_BUILT_QREAL=${qt5-abi-floor_QREAL}")

add_executable(rn-example main.cpp abiguard.cpp)

target_link_libraries(rn-example PRIVATE
        react_webos_qt
        react_webos_platform
        react_webos_qt_old_symbols
        ${RN_WEBOS_LIBS}
        qt5-tv
        # dladdr, which turns a crash backtrace into module+offset that addr2line takes
        # directly. glibc keeps it in libdl until 2.34, and the television is on 2.12.
        ${CMAKE_DL_LIBS})

# WHAT A dlopen'ED NATIVE MODULE LINKS AGAINST, AND WHAT IT COSTS.
#
# React Native's TurboModule core is a CMake OBJECT library (cmake/platform.cmake says why
# the whole closure has to be), so TurboModule's out-of-line code is linked into this
# executable and exists in no shared library at all. A module at <appdir>/lib/modules/ has
# exactly ONE undefined React Native symbol - measured on the instrument in probes/:
#
#   _ZN8facebook5react11TurboModuleC2ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE
#   St10shared_ptrINS0_11CallInvokerEE
#
# - and everything else it needs is in libjsi.so, which is shared. Without this option
# dlopen fails on that one symbol, which `nm rn-app` will happily show you is present: an
# executable's ordinary symbol table is not what the loader consults.
#
# THE COST IS REAL AND IT IS MEASURED. rn-app, stripped, for armv7:
#
#   4,581,620   neither                                              baseline
#   4,585,716   cmake/module-exports.map                                +4 kB
#   6,084,852   --export-dynamic                                    +1,503 kB
#
# The list won. --export-dynamic exports all 11,646 globals at a mean of 107 characters of
# mangled name, a third of the executable in string table that strip cannot remove, paid by
# every app whether or not it ships a module. What is in the list and what it costs to be
# wrong is in cmake/module-exports.map
# reads. On a partition where one set was found at 97% full with 17.9 MB free, 1.5 MB is not
# a rounding error, and this is the number to come back to if the runtime ever has to lose
# weight.
#
# The narrow list is NOT taken, and the reason is the failure it produces rather than the
# 600 kB it saves. A module needing one symbol nobody thought to put on the list fails at
# dlopen with an undefined reference to a function that is demonstrably inside the binary
# doing the loading - the single most confusing failure this whole mechanism can produce. It
# would happen on a television, where there is no console, and it would be paid by a module
# author who cannot see this file. The list above is right for the ONE instrument in probes/,
# which needs exactly one symbol; a module built from a codegen spec that returns a Promise
# already reaches further, into react_bridging's LongLivedObject, and nobody can enumerate
# where the next one will reach. Correct and fat beats lean and occasionally inexplicable,
# for a mechanism on its first landing.
#
# The third option, not taken either and the one worth revisiting: make the TurboModule core
# a SHARED library rather than one of the OBJECT libraries, so a module resolves it the
# ordinary way and nothing has to be exported at all. That is a change to React Native's own
# link closure - RN_WEBOS_LIBS in cmake/platform.cmake - and it has to be right about which
# of the sixty-odd libraries a module may reach, which is the narrow list's problem again
# with an ODR violation waiting behind a wrong answer.
rn_webos_export_dynamic(rn-example)

# The stubs are a link-time fiction, so no RPATH may point at them. lib/ is where the ipk
# puts what it does ship, and $ORIGIN is resolved by the loader at startup.
set_target_properties(rn-example PROPERTIES
        SKIP_BUILD_RPATH TRUE
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN/lib")

# Staged under its SONAME rather than its real name: the NDK ships libstdc++.so.6.0.33 and
# the loader looks for libstdc++.so.6. ipk archives cannot carry symlinks, so it has to be
# a real file under the name that is looked up.
configure_file("${WEBOS_SDK}/arm-webos-linux-gnueabi/lib/libstdc++.so.6.0.33"
        "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6" COPYONLY)

# libatomic, for the same reason and by the same route. webOS 4.10.0 and earlier do not
# ship it, and the static check names three findings that are all this one absence:
# the missing library plus __atomic_load and __atomic_store. Shipping it is 14 KB and
# removes three quarters of what stands between this port and webOS 3.4.0.
configure_file("${WEBOS_SDK}/arm-webos-linux-gnueabi/lib/libatomic.so.1.2.0"
        "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1" COPYONLY)

webos_add_ipk(
        TARGET rn-example
        APPID org.webosbrew.rn.example
        TITLE "React Native"
        COLOR "#00d8ff"
        WEBOS_VERSIONS "${RN_WEBOS_RELEASES}"
        ASSETS "${CMAKE_BINARY_DIR}/bundle/example/assets"
        BUNDLE_LIBS
        "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6"
        "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1"
        "${RN_WEBOS_HERMES_VM}"
        # jsi is the one part of ReactCommon that is a shared library, because Hermes links
        # it too and two copies in one process is an ODR violation with a SIGBUS at the end.
        "$<TARGET_FILE:jsi>"
        MEDIA "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.js"
        "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.hbc")

# Metro first, then hermesc. Both outputs are in the build directory, so neither can be
# left behind by a checkout or go stale between one.
webos_bundle_js(rn-example-bundle
        ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/../examples/apps/basic/index.js"
        OUT_DIR "${CMAKE_BINARY_DIR}/bundle/example")
add_dependencies(rn-example-ipk rn-example-bundle)

# Bytecode from the source bundle. app/main.cpp prefers the .hbc and falls back to the
# .js, so a tree without hermesc still produces a working ipk - only a slower one. Both
# are listed as MEDIA; webos_add_ipk packages only the .hbc when it exists, because the
# .js beside it would be 834 KB the application never reads.
webos_compile_bundle(rn-example-bundle-hbc
        "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.js"
        "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.hbc")
if (TARGET rn-example-bundle-hbc)
    add_dependencies(rn-example-bundle-hbc rn-example-bundle)
    add_dependencies(rn-example-ipk rn-example-bundle-hbc)
endif()


# The same binary again, staged under a neutral name with the libraries it needs, as the
# thing an app installs rather than builds. Nothing here is specific to the example.
# Which Hermes goes in is whichever the build was configured for - see cmake/hermes.cmake
# and RN_WEBOS_HERMES_LEAN - and the directory is named after it, so both can exist side by
# side in one build tree.
webos_add_runtime(
        TARGET rn-example
        OUT "${RN_WEBOS_RUNTIME_DIR}"
        LIBS
        "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6"
        # libatomic, which webOS 4.10.0 and earlier do not ship. It is 14 KB and it is not
        # optional: it is in DT_NEEDED, so its absence is refused at load rather than on
        # first use. The ipk targets above have always listed it; the runtime did not, so
        # an app packaged the npm way - which is the way an app is meant to be packaged -
        # got a binary that could not start on any set below webOS 5.
        "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1"
        "${RN_WEBOS_HERMES_VM}"
        "$<TARGET_FILE:jsi>")

# The same binary, packaged around React Native's own new-app screen - what `react-native
# init` generates. It is a test of the platform rather than a sample: if the screen React
# Native ships renders and can be driven with a remote, the port is honest about what it
# supports. Its assets are a directory tree, because <Image> resolves them by path.
add_executable(rn-official main.cpp abiguard.cpp)

target_link_libraries(rn-official PRIVATE
        react_webos_qt
        react_webos_platform
        react_webos_qt_old_symbols
        ${RN_WEBOS_LIBS}
        qt5-tv
        ${CMAKE_DL_LIBS})

rn_webos_export_dynamic(rn-official)

set_target_properties(rn-official PROPERTIES
        SKIP_BUILD_RPATH TRUE
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN/lib")

webos_add_ipk(
        TARGET rn-official
        APPID org.webosbrew.rn.official
        TITLE "React Native (official screen)"
        COLOR "#087ea4"
        WEBOS_VERSIONS "${RN_WEBOS_RELEASES}"
        # Deliberately the older lifecycle interface. Some apps must use version 1, and a
        # platform that only works under 2 would not know it - so one of the two apps here
        # runs under each, and the difference is exercised rather than assumed.
        LIFECYCLE_VERSION 1
        ASSETS "${CMAKE_BINARY_DIR}/bundle/examples/apps/official/assets"
        BUNDLE_LIBS
        "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6"
        "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1"
        "${RN_WEBOS_HERMES_VM}"
        "$<TARGET_FILE:jsi>"
        MEDIA "${CMAKE_BINARY_DIR}/bundle/examples/apps/official/bundle.webos.js"
        "${CMAKE_BINARY_DIR}/bundle/examples/apps/official/bundle.webos.hbc")

# This one shipped source until now, and paid 453 ms of parsing for it at every launch.
webos_bundle_js(rn-official-bundle
        ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/../examples/apps/official/index.js"
        OUT_DIR "${CMAKE_BINARY_DIR}/bundle/examples/apps/official")
add_dependencies(rn-official-ipk rn-official-bundle)

webos_compile_bundle(rn-official-bundle-hbc
        "${CMAKE_BINARY_DIR}/bundle/examples/apps/official/bundle.webos.js"
        "${CMAKE_BINARY_DIR}/bundle/examples/apps/official/bundle.webos.hbc")
if (TARGET rn-official-bundle-hbc)
    add_dependencies(rn-official-bundle-hbc rn-official-bundle)
    add_dependencies(rn-official-ipk rn-official-bundle-hbc)
endif()


# --- the compat variant -------------------------------------------------------------
#
# The same application again, built to run on webOS 1 as well as everything since. Not a
# replacement for the one above and not a default: it is a second product, staged beside
# it, and an app chooses by which runtime directory it installs.
#
#   build/runtime/            webOS 2.2.3 and up, with <Video>
#   build/runtime-compat/     webOS 1 and up, without <Video>
#
# What makes it one binary rather than two is that the Qt-facing layer is compiled twice -
# once against webOS 1's qreal=float Qt, once against the qreal=double Qt of everything
# since - and each copy sealed so the two cannot see each other's symbols. app/compat.cpp
# holds main() and asks the installed libQt5Quick which it is; cmake/seal.cmake is the
# mechanism, and app/compat.cpp's header comment is the reasoning.
#
# The cost is <Video>, and it is not a choice: one executable has one DT_NEEDED list, that
# list is resolved before main(), and webOS 1 ships no libQt5Multimedia. Hence two products
# rather than one - the trade is real, so it is made where someone can see it.
if (RN_WEBOS_COMPAT)
    rn_webos_seal_half(_half_modern rn-half-${qt5-abi-floor_QREAL} qt5-abi-floor
            react_webos_qt_compat rn_webos_main_${qt5-abi-floor_QREAL})
    rn_webos_seal_half(_half_old rn-half-${qt5-abi-second_QREAL} qt5-abi-second
            react_webos_qt_compat_old rn_webos_main_${qt5-abi-second_QREAL})
    rn_webos_check_sealed(rn-sealed-check "${_half_modern}" "${_half_old}")

    add_executable(rn-example-compat compat.cpp "${_half_modern}" "${_half_old}")
    target_link_libraries(rn-example-compat PRIVATE
            # helpers is webOS' own luna-service library. It reached the executable as a
            # usage requirement of the Qt layer; the halves are plain object files now, and
            # an object file carries no link libraries, so it is named here instead.
            helpers
            react_webos_platform
            react_webos_qt_old_symbols
            ${RN_WEBOS_LIBS}
            # Stubs unioned over both firmwares, so setX(float) and setX(double) are both
            # nameable even though no television has both.
            qt5-compat
            ${CMAKE_DL_LIBS})
    # Same as the single-ABI executables. The sealing is unaffected: cmake/seal.cmake makes
    # each half's symbols LOCAL in the object file, and --export-dynamic exports what is
    # global - so a sealed half stays invisible to the other half and to a module, which is
    # exactly right. A module that names a Qt type must match the half that won, which is
    # what RNModuleAbi::qrealWidth is for.
    rn_webos_export_dynamic(rn-example-compat)

    set_target_properties(rn-example-compat PROPERTIES
            SKIP_BUILD_RPATH TRUE
            BUILD_WITH_INSTALL_RPATH TRUE
            INSTALL_RPATH "$ORIGIN/lib")

    webos_add_ipk(
            TARGET rn-example-compat
            APPID org.webosbrew.rn.example.compat
            TITLE "React Native (compat)"
            COLOR "#00d8ff"
            # Which half is for which releases, for the verification - a compat ipk cannot
            # be held to "no findings", because the dormant half is reported missing on
            # every set. See scripts/check-compat.py.
            COMPAT_HALVES "${qt5-abi-floor_RELEASES}" "${_half_modern}"
                          "${qt5-abi-second_RELEASES}" "${_half_old}"
            ASSETS "${CMAKE_BINARY_DIR}/bundle/example/assets"
            BUNDLE_LIBS
            "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6"
            "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1"
            "${RN_WEBOS_HERMES_VM}"
            "$<TARGET_FILE:jsi>"
            MEDIA "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.js"
            "${CMAKE_BINARY_DIR}/bundle/example/bundle.webos.hbc")
    add_dependencies(rn-example-compat-ipk rn-example-bundle)
    if (TARGET rn-example-bundle-hbc)
        add_dependencies(rn-example-compat-ipk rn-example-bundle-hbc)
    endif ()

    webos_add_runtime(
            TARGET rn-example-compat
            NAME rn-runtime-compat
            OUT "${RN_WEBOS_RUNTIME_DIR}-compat"
            # This binary carries both Qt ABIs and picks one on the television, so which
            # qreal a module would have to have been built for is not knowable while an ipk
            # is being made. abi.json says `null` and package-webos.js declines to compare
            # it rather than guessing - a module that names no Qt type says ANY and is
            # unaffected, which is nearly all of them.
            QREAL any
            LIBS
            "${CMAKE_BINARY_DIR}/shipped/libstdc++.so.6"
            "${CMAKE_BINARY_DIR}/shipped/libatomic.so.1"
            "${RN_WEBOS_HERMES_VM}"
            "$<TARGET_FILE:jsi>")
endif ()
