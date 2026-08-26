# The JavaScript engine, presented to React Native's build exactly as its Android prefab
# would be: an imported target called hermes-engine::hermesvm.
#
# scripts/build-hermes.sh cross-builds it. Hermes has no JIT for 32-bit ARM - lib/VM/JIT
# contains an arm64 backend and nothing else, and Config.h gates it on __aarch64__ - so
# this is the interpreter plus ahead-of-time bytecode, which is also what RN ships on
# Android.

set(HERMES_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}/../hermes/src" CACHE PATH "Hermes checkout")
set(HERMES_BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/../hermes/build-webos" CACHE PATH
        "Hermes cross build")

if (NOT EXISTS "${HERMES_BUILD_DIR}/lib/libhermesvm.so")
    message(FATAL_ERROR
            "No Hermes for webOS at ${HERMES_BUILD_DIR}.\n"
            "Run:  npm run hermes\n")
endif ()

# Hermes compiles itself with a set of HERMESVM_* macros - which GC, whether the heap is
# contiguous, the segment size - and several of them change the layout of the very structs
# a consumer passes in, RuntimeConfig and GCConfig among them. Compiling against the
# headers without those defines produces a binary that agrees with Hermes about nothing:
# makeHermesRuntime() takes a config it reads differently and dies on a bus error, before
# printing anything.
#
# React Native's Android build gets these from the hermes-engine prefab. Here they are
# read back out of the Hermes build itself, so they cannot drift from it.
file(STRINGS "${HERMES_BUILD_DIR}/build.ninja" _hermes_flag_line
        REGEX "-DHERMESVM_" LIMIT_COUNT 1)
string(REGEX MATCHALL "-D(HERMESVM_[A-Za-z0-9_]*(=[0-9]+)?|HERMES_CHECK_NATIVE_STACK)"
        _hermes_flags "${_hermes_flag_line}")
set(HERMES_COMPILE_DEFINITIONS "")
foreach (_flag IN LISTS _hermes_flags)
    string(REGEX REPLACE "^-D" "" _flag "${_flag}")
    list(APPEND HERMES_COMPILE_DEFINITIONS "${_flag}")
endforeach ()
list(REMOVE_DUPLICATES HERMES_COMPILE_DEFINITIONS)
if (NOT HERMES_COMPILE_DEFINITIONS)
    message(FATAL_ERROR "Could not read Hermes' own compile definitions from "
            "${HERMES_BUILD_DIR}/build.ninja - without them the config structs disagree.")
endif ()
message(STATUS "Hermes was built with: ${HERMES_COMPILE_DEFINITIONS}")

add_library(hermes-engine::hermesvm SHARED IMPORTED)
set_target_properties(hermes-engine::hermesvm PROPERTIES
        IMPORTED_LOCATION "${HERMES_BUILD_DIR}/lib/libhermesvm.so"
        INTERFACE_COMPILE_DEFINITIONS "${HERMES_COMPILE_DEFINITIONS}"
        INTERFACE_INCLUDE_DIRECTORIES
        "${HERMES_SRC_DIR}/API;${HERMES_SRC_DIR}/API/jsi;${HERMES_SRC_DIR}/public;${HERMES_SRC_DIR}/include")

# The host compiler, which turns a Metro bundle into bytecode the television maps rather
# than parses. Built alongside the VM by scripts/build-hermes.sh - the same source tree, so
# the bytecode version always matches the runtime that will read it.
set(HERMESC "${CMAKE_CURRENT_LIST_DIR}/../hermes/build-host/bin/hermesc" CACHE FILEPATH
        "Hermes compiler, for precompiling bundles to bytecode")

# webos_compile_bundle(<js> <hbc-output>) - and a target to depend on.
#
# Parsing 830 KB of JavaScript costs this television about 340 ms and delays its first frame
# to 951 ms. The same bundle as bytecode reaches its first frame at 199 ms, because there is
# nothing to parse: Hermes maps the file and runs. The bytecode is larger on disk - 1.25 MB
# against 830 KB - which is a trade an app shipped in an ipk should always take.
function(webos_compile_bundle target js hbc)
    if (NOT EXISTS "${HERMESC}")
        message(WARNING
                "No hermesc at ${HERMESC}; packaging the source bundle instead. "
                "Run `npm run hermes` for a first frame about five times sooner.")
        return()
    endif()
    add_custom_command(
            OUTPUT "${hbc}"
            COMMAND "${HERMESC}" -emit-binary -O -out "${hbc}" "${js}"
            DEPENDS "${js}" "${HERMESC}"
            COMMENT "Compiling ${js} to Hermes bytecode"
            VERBATIM)
    add_custom_target(${target} DEPENDS "${hbc}")
endfunction()
