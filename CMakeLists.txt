# React Native for webOS TVs.
#
#   cmake -B build -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=/opt/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake \
#     -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#
# Prerequisites, in order: `npm install`, `npm run third-party`, `npm run hermes`.
cmake_minimum_required(VERSION 3.18)
project(react-native-webos LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The host target: the same renderer, on a desktop, so that work on it does not need a
# television in the loop. Everything in platform/ is portable Qt except LunaService, and
# qt5/ becomes the desktop's own Qt - see those files for what changes and what does not.
#
# It builds no ipk and runs no lifecycle. It is for iterating, and it does not get a vote:
# the desktop is Qt 5.15 and the TV is 5.12.3, so only the target build proves anything.
option(RN_WEBOS_HOST "Build for this machine instead of a television, for development" OFF)

# Assertions on by default here, and that is the point rather than an oversight: the
# television build is Release, so react_native_assert is compiled out of it and React
# Native's own checks never run. The first thing this target ever did was fail one of
# them - SurfaceHandler::start() asserting a layout direction that ReactHost had never
# set - which the TV had been quietly getting away with.
#
# Debug, which needs one thing to be true elsewhere:
# ReactCommon/hermes/{executor,inspector-modern}/CMakeLists.txt read CMAKE_BUILD_TYPE
# directly - `if(${CMAKE_BUILD_TYPE} MATCHES Debug)` asks for -DHERMES_ENABLE_DEBUGGER=1 -
# so a Debug build only compiles against a Hermes that has the debugger in it.
# scripts/build-hermes.sh builds the host VM with it and the television's without, because
# a TV pays for the size and a development machine does not.
if (RN_WEBOS_HOST AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Assertions on, and a JavaScript debugger" FORCE)
endif ()

if (NOT RN_WEBOS_HOST AND NOT CMAKE_C_COMPILER MATCHES "arm-webos-linux-gnueabi")
    message(WARNING "This is meant to be cross-compiled with the openlgtv buildroot NDK; "
            "building for the host will not get far. For a desktop build, configure with "
            "-DRN_WEBOS_HOST=ON.")
endif ()

# A second product, for the televisions the ordinary one cannot reach.
#
# webOS 1 runs a Qt built with qreal=float and everything since runs qreal=double, which
# changes the size of QRectF, QPointF and QSizeF - a different ABI, not a missing API, so no
# amount of runtime checking bridges it from inside one compilation. The compat variant
# compiles the Qt-facing layer TWICE, seals each copy so the two cannot see each other's
# symbols, links both into one executable, and picks at startup by asking the Qt that is
# actually installed which it is - app/compat.cpp is that decision, and its header comment
# is the long version.
#
# It is built ALONGSIDE the ordinary one rather than instead of it, because the two are not
# the same product:
#
#   build/runtime/          webOS 2.2.3 and up, with <Video>
#   build/runtime-compat/   webOS 1 and up, without <Video>
#
# <Video> is the price and it is not negotiable within one binary: an executable has one
# DT_NEEDED list, that list is resolved before main(), and webOS 1 ships no libQt5Multimedia.
# So an app chooses by which runtime it installs, and neither choice is hidden in a default.
#
# The compat variant also rests on lazy binding - the half that does not run leaves its Qt
# calls unresolved, and the loader only minds an undefined function when something calls it.
# That is the default and the verify target checks it, but it is an assumption the ordinary
# build does not make.
#
# OFF skips it, which is a faster build and nothing else.
option(RN_WEBOS_COMPAT "Also build the compat runtime: one binary, both Qt ABIs, webOS 1 up" ON)

# Not on the desktop. The host target links this machine's own Qt, so there is one ABI and
# no firmware dump to read a second one out of - and the host build exists to iterate, not
# to be shipped anywhere.
if (RN_WEBOS_HOST AND RN_WEBOS_COMPAT)
    set(RN_WEBOS_COMPAT OFF CACHE BOOL "" FORCE)
endif ()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(WEBOS_SDK "/opt/arm-webos-linux-gnueabi_sdk-buildroot" CACHE PATH
        "The openlgtv buildroot NDK, for the libstdc++ that has to be shipped")

include(flags)
include(react-native)
# After react-native.cmake, which is what settles RN_DIR - the package this build's ABI tag
# is read out of. Before anything is compiled, because it defines what every translation
# unit here must agree about with a module loaded at runtime.
include(NativeModule)
rn_webos_module_abi_definitions()
include(third-party)
include(hermes)
include(reactcommon)
include(codegen)

# Qt comes before the platform layer, which links it: headers from upstream, symbols from
# the TV's own firmware dumps. Nothing Qt is ever shipped.
add_subdirectory(qt5)

include(platform)
include(WebOSPackage)
include(Bundle)
include(Runtime)

if (RN_WEBOS_HOST)
    # No app/, because an ipk is a television's idea and ares-package is not on a desktop.
    # No tests/ either: they are about what a TV does and link things this build does not
    # have. probes/ is included, but it adds only the ones that are not about a television -
    # see the guard there. A probe that checks how React Native parses props is answering
    # the same question on either machine, and the host is the machine where it can be RUN:
    # the cross build can compile an armv7 probe but a runner cannot execute it.
    add_subdirectory(host)
    add_subdirectory(probes)
else ()
    add_subdirectory(app)

    option(RN_WEBOS_BUILD_TESTS "Build React Native's own C++ test suites for the TV" ON)
    if (RN_WEBOS_BUILD_TESTS)
        add_subdirectory(tests)
    endif ()

    option(RN_WEBOS_BUILD_PROBES "Build the probe programs that establish what works" ON)
    if (RN_WEBOS_BUILD_PROBES)
        add_subdirectory(probes)
    endif ()
endif ()
