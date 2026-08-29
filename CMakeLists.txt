# React Native for webOS TVs.
#
#   cmake -B build -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=/opt/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake \
#     -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#
# Prerequisites, in order: `npm install`, `npm run third-party`, `npm run hermes`.
# docs/PORTING.md says what is proven to work and what is not.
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

# One binary for every television, rather than one per Qt ABI.
#
# webOS 1 runs a Qt built with qreal=float and everything since runs qreal=double, which
# changes the size of QRectF, QPointF and QSizeF - a different ABI, not a missing API, so
# no amount of runtime checking bridges it from inside one compilation. A compat build
# compiles the Qt-facing layer TWICE, seals each copy so the two cannot see each other's
# symbols, links both into one executable, and picks one at startup by asking the Qt that
# is actually installed which it is. docs/PORTING.md has the whole story under "One binary
# for both ABIs".
#
# It rests on lazy binding: the half that does not run leaves its Qt calls unresolved, and
# the loader only minds an undefined function when something calls it. That is the default
# and the verify target checks it, but it is an assumption the two-executable alternative
# does not make - which is why this is an option rather than the only way.
#
# OFF builds exactly what this port built before it existed: one ABI, chosen by
# QT5_FLOOR_FIRMWARE, and no sealing pass anywhere near it.
# Renamed from RN_WEBOS_UNIVERSAL. Refused rather than ignored, because an existing build
# directory would otherwise keep the old variable, stop being read, and silently take this
# option's default instead - which is the opposite of what someone who set it to OFF asked
# for.
if (DEFINED RN_WEBOS_UNIVERSAL)
    message(FATAL_ERROR "RN_WEBOS_UNIVERSAL is now RN_WEBOS_COMPAT. Configure with "
            "-URN_WEBOS_UNIVERSAL -DRN_WEBOS_COMPAT=${RN_WEBOS_UNIVERSAL}.")
endif ()

option(RN_WEBOS_COMPAT "One binary for both Qt ABIs, webOS 1 included" ON)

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
    # No tests/ or probes/ either: both are about what a TV does, and both link things
    # this build deliberately does not have.
    add_subdirectory(host)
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
