# React Native's C++ core, built for webOS.
#
# The subdirectory list is lifted from ReactAndroid/src/main/jni/CMakeLists.txt, minus the
# Android plumbing (fbjni bindings, the JNI TurboModule core). This works because RN's own
# CMake anticipates platforms that are neither Android nor Apple:
#
#   react_native_android_selector(platform_SRC
#           platform/android/react/renderer/graphics/*.cpp
#           platform/cxx/react/renderer/graphics/*.cpp)
#
# A platform/cxx fallback exists for graphics, utils, components/view, components/text,
# components/scrollview, components/modal, imagemanager and textlayoutmanager. Those cxx
# implementations are where a platform/webos will eventually sit - the text one especially,
# since it is a stub that measures nothing.

# Include roots that the Android build gets through target dependencies. A module that
# only *includes* a header - attributedstring reaching for ViewProps.h - never links the
# target that owns it, so the search path has to exist globally.
include_directories("${REACT_COMMON_DIR}")
include_directories("${REACT_COMMON_DIR}/callinvoker")
include_directories("${REACT_COMMON_DIR}/jsitooling")
# ReactCommon/TurboModule.h - the nativemodule siblings include it without linking the
# core that owns it.
include_directories("${REACT_COMMON_DIR}/react/nativemodule/core")
include_directories("${REACT_COMMON_DIR}/jsi")
# The codegen output: modules include <FBReactNativeSpec/FBReactNativeSpecJSI.h> without
# linking the target that produces it. cmake/codegen.cmake builds it.
include_directories("${CMAKE_CURRENT_LIST_DIR}/../codegen")
include_directories("${REACT_COMMON_DIR}/yoga")
# BEFORE the platform/cxx directories below, because it replaces one of their headers by
# name. platform/cxx's HostPlatformViewTraitsInitializer answers "false" to every question,
# which flattens away a <View> carrying nothing but trapFocusRight - and a flattened view
# is not in the tree FocusManager walks, so the trap does nothing at all. See the header
# for why the fork's own platform/tvos copy could not be used instead.
include_directories("${CMAKE_CURRENT_LIST_DIR}/../platform/reactnative")

foreach (_module
        react/renderer/components/view react/renderer/components/text
        react/renderer/components/scrollview react/renderer/components/modal
        react/renderer/graphics react/renderer/imagemanager
        react/renderer/textlayoutmanager react/utils)
    include_directories("${REACT_COMMON_DIR}/${_module}/platform/cxx")
endforeach ()

function(add_react_common_subdir relative_path)
    add_subdirectory("${REACT_COMMON_DIR}/${relative_path}" "ReactCommon/${relative_path}")
endfunction()

add_react_common_subdir(yoga)
# `yoga` and `glog_init` are defined only under if(ANDROID); ReactCommon links both
# unconditionally. These are the two genuine off-Android gaps in RN's build files.
add_library(yoga ALIAS yogacore)
add_library(glog_init STATIC "${RN_WEBOS_COMPAT_DIR}/glog_init.cpp")
# Not the empty stub it was. It installs the google::LogSink that carries every glog line -
# React Native's own included - into PmLog, so it needs glog's headers to name LogSink and
# platform/PmLog.h to reach the television's log. Neither comes free: this target is created
# here rather than by ReactCommon's own build files, so it has no link interface of its own.
target_link_libraries(glog_init PRIVATE glog)
target_include_directories(glog_init PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../platform")

add_react_common_subdir(runtimeexecutor)
add_react_common_subdir(react/timing)
add_react_common_subdir(reactperflogger)
add_react_common_subdir(logger)
add_react_common_subdir(jsi)
add_react_common_subdir(callinvoker)
add_react_common_subdir(oscompat)
add_react_common_subdir(react/featureflags)
add_react_common_subdir(react/debug)
add_react_common_subdir(react/utils)
add_react_common_subdir(react/renderer/debug)
add_react_common_subdir(react/renderer/graphics)
add_react_common_subdir(react/renderer/core)
add_react_common_subdir(react/renderer/componentregistry)
add_react_common_subdir(react/renderer/attributedstring)
add_react_common_subdir(react/renderer/mapbuffer)
add_react_common_subdir(react/renderer/telemetry)
add_react_common_subdir(react/renderer/mounting)
add_react_common_subdir(react/renderer/components/view)
# Our HostPlatformViewProps, which adds `elevation`. The header shadows ReactCommon's
# platform/cxx copy through the include path set above; the definitions have to be
# compiled somewhere, and that copy is a `using` alias with no .cpp of its own, so its
# target never had a source file to glob. Added to that target rather than to ours because
# ViewProps IS this class - every ReactCommon translation unit that parses a view's props
# needs these symbols, and putting them in the platform layer would make the dependency
# point the wrong way.
target_sources(rrc_view PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/../platform/reactnative/react/renderer/components/view/HostPlatformViewProps.cpp")
add_react_common_subdir(react/renderer/components/root)
add_react_common_subdir(react/renderer/textlayoutmanager)
add_react_common_subdir(react/renderer/components/text)
add_react_common_subdir(react/renderer/imagemanager)
add_react_common_subdir(react/renderer/components/scrollview)
add_react_common_subdir(react/renderer/components/image)
add_react_common_subdir(react/renderer/consistency)
add_react_common_subdir(react/renderer/runtimescheduler)
add_react_common_subdir(react/renderer/uimanager)
add_react_common_subdir(react/renderer/uimanager/consistency)
add_react_common_subdir(react/renderer/scheduler)
add_react_common_subdir(react/renderer/observers/events)
add_react_common_subdir(react/renderer/observers/intersection)
add_react_common_subdir(react/renderer/observers/mutation)
add_react_common_subdir(react/renderer/dom)
add_react_common_subdir(react/renderer/element)
add_react_common_subdir(react/renderer/css)
add_react_common_subdir(react/renderer/animations)
add_react_common_subdir(react/renderer/animationbackend)
add_react_common_subdir(react/renderer/viewtransition)
add_react_common_subdir(react/renderer/leakchecker)
add_react_common_subdir(react/renderer/bridging)
add_react_common_subdir(react/bridging)
add_react_common_subdir(react/performance/timeline)
add_react_common_subdir(react/performance/cdpmetrics)
add_react_common_subdir(jsinspector-modern)
add_react_common_subdir(jsinspector-modern/cdp)
add_react_common_subdir(jsinspector-modern/network)
add_react_common_subdir(jsinspector-modern/tracing)
add_react_common_subdir(react/renderer/components/legacyviewmanagerinterop)
add_react_common_subdir(cxxreact)
add_react_common_subdir(jsitooling)
add_react_common_subdir(jsiexecutor)
add_react_common_subdir(jserrorhandler)
add_react_common_subdir(react/runtime)
add_react_common_subdir(hermes/executor)
add_react_common_subdir(hermes/inspector-modern)
add_react_common_subdir(devtoolsruntimesettings)
add_react_common_subdir(react/nativemodule/devtoolsruntimesettings)
add_react_common_subdir(react/renderer/animated)
add_react_common_subdir(react/runtime/hermes)
# The C++ TurboModules a bundle needs at startup - performance, feature flags,
# microtasks, DOM - and the provider that hands them out by name.
# Despite having only a platform/android directory, the TurboModule core itself is
# cross-platform: its CMakeLists selects no platform sources and no fbjni when ANDROID is
# off, and it is where ReactCommon/TurboModule.h lives.
add_react_common_subdir(react/nativemodule/core)
add_react_common_subdir(react/nativemodule/defaults)
add_react_common_subdir(react/nativemodule/featureflags)
add_react_common_subdir(react/nativemodule/microtasks)
add_react_common_subdir(react/nativemodule/dom)
add_react_common_subdir(react/nativemodule/webperformance)
add_react_common_subdir(react/nativemodule/idlecallbacks)
add_react_common_subdir(react/nativemodule/intersectionobserver)
add_react_common_subdir(react/nativemodule/mutationobserver)
add_react_common_subdir(react/nativemodule/viewtransition)

# Needs react_codegen_rncore, which cmake/codegen.cmake builds from the generated sources.
add_react_common_subdir(react/renderer/components/modal)
