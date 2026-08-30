# The JavaScript engine, presented to React Native's build exactly as its Android prefab
# would be: an imported target called hermes-engine::hermesvm.
#
# scripts/build-hermes.sh cross-builds it. Hermes has no JIT for 32-bit ARM - lib/VM/JIT
# contains an arm64 backend and nothing else, and Config.h gates it on __aarch64__ - so
# this is the interpreter plus ahead-of-time bytecode, which is also what RN ships on
# Android.

set(HERMES_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}/../hermes/src" CACHE PATH "Hermes checkout")
# The host target renders the same tree on a desktop, so it wants the host VM - same
# source, same bytecode version, built for x86-64 by the same script.
if (RN_WEBOS_HOST)
    set(_hermes_build "build-host")
else ()
    set(_hermes_build "build-webos")
endif ()
set(HERMES_BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/../hermes/${_hermes_build}" CACHE PATH
        "Hermes build to link against")

if (NOT EXISTS "${HERMES_BUILD_DIR}/lib/libhermesvm.so")
    message(FATAL_ERROR
            "No Hermes for webOS at ${HERMES_BUILD_DIR}.\n"
            "Run:  npm run hermes\n")
endif ()

# The source is checked as explicitly as the build, because the two can be present
# separately and the failure when they are is unreadable. Nothing below reads
# HERMES_SRC_DIR at configure time - it only goes into an imported target's include
# directories - and a directory that does not exist there is not an error until the
# generate step, which then reports it once per consumer - six times in the cross build,
# four of them inside React Native's own CMakeLists - as "the installation package was
# faulty and references files it does not provide", naming Hermes rather than the checkout
# nobody made. build.yml cached the build output without the source on the strength of
# that message and stayed red for four commits.
if (NOT EXISTS "${HERMES_SRC_DIR}/API/jsi")
    message(FATAL_ERROR
            "No Hermes checkout at ${HERMES_SRC_DIR}.\n"
            "The build in ${HERMES_BUILD_DIR} is not enough on its own: ReactCommon "
            "compiles against Hermes' headers, which live in the source tree.\n"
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

# Which VM the target points at is a build-time choice, and it has to be this one rather
# than a second imported target beside it: ReactCommon names hermes-engine::hermesvm in
# three of its own CMakeLists - hermes/executor, hermes/inspector-modern and
# react/runtime/hermes - so an executable that linked a differently-named target would
# still pull the full library in transitively and need both on the television.
#
# The two differ only in whether the compiler front end is present:
#
#   full   libhermesvm.so      compiles JavaScript, so the dev server and eval() work
#   lean   libhermesvmlean.so  bytecode only, and 1.8 MB smaller stripped
#
# Nothing but the link changes, so switching this and rebuilding relinks rather than
# recompiling. See app/CMakeLists.txt, which stages a runtime named after the choice.
option(RN_WEBOS_HERMES_LEAN
        "Link the VM without its compiler: bytecode only, 1.8 MB smaller" OFF)

if (RN_WEBOS_HERMES_LEAN)
    set(RN_WEBOS_HERMES_VM "${HERMES_BUILD_DIR}/lib/libhermesvmlean.so")
    set(RN_WEBOS_RUNTIME_DIR "${CMAKE_BINARY_DIR}/runtime-lean" CACHE INTERNAL "")
    if (NOT EXISTS "${RN_WEBOS_HERMES_VM}")
        message(FATAL_ERROR
                "No ${RN_WEBOS_HERMES_VM}.\n"
                "Run:  npm run hermes\n")
    endif ()
else ()
    set(RN_WEBOS_HERMES_VM "${HERMES_BUILD_DIR}/lib/libhermesvm.so")
    set(RN_WEBOS_RUNTIME_DIR "${CMAKE_BINARY_DIR}/runtime" CACHE INTERNAL "")
endif ()
message(STATUS "Hermes VM: ${RN_WEBOS_HERMES_VM}")

add_library(hermes-engine::hermesvm SHARED IMPORTED)
set_target_properties(hermes-engine::hermesvm PROPERTIES
        IMPORTED_LOCATION "${RN_WEBOS_HERMES_VM}"
        INTERFACE_COMPILE_DEFINITIONS "${HERMES_COMPILE_DEFINITIONS}"
        INTERFACE_INCLUDE_DIRECTORIES
        "${HERMES_SRC_DIR}/API;${HERMES_SRC_DIR}/API/jsi;${HERMES_SRC_DIR}/public;${HERMES_SRC_DIR}/include")

# The host compiler, which turns a Metro bundle into bytecode the television maps rather
# than parses. It runs on the build machine, so it is the one piece of Hermes that nobody
# should have to build: React Native depends on the `hermes-compiler` npm package, which
# ships it prebuilt for linux64, macOS and win64, and scripts/build-hermes.sh pins the VM
# to the matching tag. Verified rather than assumed - the locally built hermesc at that
# tag and the npm one produce byte-identical bytecode for the same bundle.
#
# The local build is still the fallback, for a host npm has no binary for.
if (CMAKE_HOST_APPLE)
    set(_hermesc_host "osx-bin")
elseif (CMAKE_HOST_WIN32)
    set(_hermesc_host "win64-bin")
else ()
    set(_hermesc_host "linux64-bin")
endif ()
set(_hermesc_npm
        "${CMAKE_CURRENT_LIST_DIR}/../node_modules/hermes-compiler/hermesc/${_hermesc_host}/hermesc")
if (EXISTS "${_hermesc_npm}")
    set(_hermesc_default "${_hermesc_npm}")
else ()
    set(_hermesc_default "${CMAKE_CURRENT_LIST_DIR}/../hermes/build-host/bin/hermesc")
endif ()
set(HERMESC "${_hermesc_default}" CACHE FILEPATH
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
            COMMAND "${HERMESC}" -w -emit-binary -O -out "${hbc}" "${js}"
            DEPENDS "${js}" "${HERMESC}"
            COMMENT "Compiling ${js} to Hermes bytecode"
            VERBATIM)
    add_custom_target(${target} DEPENDS "${hbc}")
endfunction()
