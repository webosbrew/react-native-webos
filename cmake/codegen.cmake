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
