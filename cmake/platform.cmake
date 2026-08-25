# The pieces React Native leaves to a platform to compile.
#
# Not everything in ReactCommon is built by ReactCommon. A few sources sit in the tree but
# are compiled by whichever platform needs them - on Android by the fabricjni target, on
# Apple by a podspec. They are ordinary cross-platform C++; only the build files are
# platform-owned, so this is where webOS picks them up.
#
# This target is also the seed of the platform layer proper: mounting Fabric's transactions
# onto QQuickItems, measuring text with QTextLayout, turning remote-control keys into React
# Native events. None of that exists yet.

add_library(react_webos_platform OBJECT
        # bindHasComponentProvider - installs __nativeComponentRegistry__hasComponent, the
        # global RN's JS calls before it will resolve any host component.
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native/NativeComponentRegistryBinding.cpp")

target_include_directories(react_webos_platform PUBLIC
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native")

target_link_libraries(react_webos_platform
        react_renderer_componentregistry
        react_renderer_core
        jsi
        folly_runtime
        glog)

target_compile_reactnative_options(react_webos_platform PRIVATE)
