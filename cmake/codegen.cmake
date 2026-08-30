# react_codegen_rncore - the C++ React Native's codegen writes from the JS specs.
#
# ReactCommon links this target by name and includes its headers as
# react/renderer/components/FBReactNativeSpec/..., so neither name is ours to choose. What
# is ours is that scripts/run-codegen.js builds the schema with `--platform webos` and
# asks only for the platform-neutral generators - descriptors, events, states, props and
# modulesCxx - so nothing Android or Apple ends up in here.

set(RN_WEBOS_CODEGEN_DIR "${CMAKE_CURRENT_LIST_DIR}/../codegen" CACHE PATH
        "Where run-codegen.js put its output")

if (NOT EXISTS "${RN_WEBOS_CODEGEN_DIR}/react/renderer/components/FBReactNativeSpec/EventEmitters.h")
    message(FATAL_ERROR
            "Codegen output is missing from ${RN_WEBOS_CODEGEN_DIR}.\n"
            "Run:  npm run codegen\n")
endif ()

file(GLOB RN_WEBOS_CODEGEN_SRC CONFIGURE_DEPENDS "${RN_WEBOS_CODEGEN_DIR}/*.cpp")

add_library(react_codegen_rncore OBJECT ${RN_WEBOS_CODEGEN_SRC})
target_include_directories(react_codegen_rncore PUBLIC "${RN_WEBOS_CODEGEN_DIR}")
target_link_libraries(react_codegen_rncore
        react_renderer_core
        react_renderer_debug
        react_renderer_graphics
        react_renderer_imagemanager
        react_renderer_componentregistry
        rrc_view
        react_debug
        react_utils
        folly_runtime
        glog
        jsi)
target_compile_reactnative_options(react_codegen_rncore PRIVATE)
# After theirs, deliberately. reactnative_FLAGS ends in -Werror and target options are
# appended in call order, so ours has to come second to win - cmake/flags.cmake's global
# -Wno-error lands at position 65 of the command line and React Native's -Werror at 77.
# React Native is developed with clang and compiles clean there; GCC 14 has opinions about
# its headers - changes-meaning, pessimizing-move, subobject-linkage - that are not this
# port's to fix and must not stop its build.
#
# SHELL: because CMake DE-DUPLICATES compile options, and cmake/flags.cmake already
# put a -Wno-error on the directory. Without the prefix this second one is dropped
# as a duplicate and the earlier position is kept - which is the losing one.
target_compile_options(react_codegen_rncore PRIVATE "SHELL:-Wno-error" "SHELL:-Wdeprecated-declarations")
