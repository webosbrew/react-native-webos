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

add_library(hermes-engine::hermesvm SHARED IMPORTED)
set_target_properties(hermes-engine::hermesvm PROPERTIES
        IMPORTED_LOCATION "${HERMES_BUILD_DIR}/lib/libhermesvm.so"
        INTERFACE_INCLUDE_DIRECTORIES
        "${HERMES_SRC_DIR}/API;${HERMES_SRC_DIR}/API/jsi;${HERMES_SRC_DIR}/public;${HERMES_SRC_DIR}/include;${HERMES_BUILD_DIR}/lib/config")
