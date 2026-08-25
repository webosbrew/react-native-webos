# folly, glog, double-conversion, fmt and fast_float - built with React Native's own
# recipes, at the versions React Native pins.
#
# scripts/fetch-third-party.sh downloads each release and lays it out the way RN's Gradle
# does, then copies RN's CMakeLists.txt into it. Nothing here is a fork: the build files
# are React Native's, and the only thing this file adds is Boost.
#
# RN builds Boost itself, but only for Boost.Context's per-ABI assembly, which folly does
# not need. The NDK already carries Boost 1.83 headers - the exact version RN pins - so
# the target is empty and the headers come from the sysroot.

set(RN_WEBOS_THIRD_PARTY_DIR "${CMAKE_CURRENT_LIST_DIR}/../third-party/src"
        CACHE PATH "Where fetch-third-party.sh put the sources")

if (NOT EXISTS "${RN_WEBOS_THIRD_PARTY_DIR}/folly/CMakeLists.txt")
    message(FATAL_ERROR
            "Third-party sources are missing from ${RN_WEBOS_THIRD_PARTY_DIR}.\n"
            "Run:  npm run third-party\n")
endif ()

# These are include roots for anything that compiles here. RN's own modules mostly pick
# them up by linking folly_runtime, but a handful include <folly/dynamic.h> or
# <glog/logging.h> without linking anything - which works on Android because its build
# assembles one big target.
include_directories(
        "${RN_WEBOS_THIRD_PARTY_DIR}/folly"
        "${RN_WEBOS_THIRD_PARTY_DIR}/glog/exported"
        "${RN_WEBOS_THIRD_PARTY_DIR}/double-conversion"
        "${RN_WEBOS_THIRD_PARTY_DIR}/fmt/include"
        "${RN_WEBOS_THIRD_PARTY_DIR}/fast_float/include")

add_library(boost INTERFACE)

add_library(webos_compat STATIC "${RN_WEBOS_COMPAT_DIR}/webos_compat.c")

foreach (_dependency IN ITEMS fast_float fmt double-conversion glog folly)
    add_subdirectory("${RN_WEBOS_THIRD_PARTY_DIR}/${_dependency}"
            "third-party/${_dependency}")
endforeach ()
