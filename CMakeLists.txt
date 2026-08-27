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

if (NOT CMAKE_C_COMPILER MATCHES "arm-webos-linux-gnueabi")
    message(WARNING "This is meant to be cross-compiled with the openlgtv buildroot NDK; "
            "building for the host will not get far.")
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

add_subdirectory(app)

option(RN_WEBOS_BUILD_TESTS "Build React Native's own C++ test suites for the TV" ON)
if (RN_WEBOS_BUILD_TESTS)
    add_subdirectory(tests)
endif ()

option(RN_WEBOS_BUILD_PROBES "Build the probe programs that establish what works" ON)
if (RN_WEBOS_BUILD_PROBES)
    add_subdirectory(probes)
endif ()
