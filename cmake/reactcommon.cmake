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
include_directories("${REACT_COMMON_DIR}/yoga")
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
add_react_common_subdir(react/renderer/components/root)
add_react_common_subdir(react/renderer/textlayoutmanager)
add_react_common_subdir(react/renderer/components/text)
add_react_common_subdir(react/renderer/imagemanager)
add_react_common_subdir(react/renderer/components/scrollview)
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
add_react_common_subdir(react/runtime/hermes)

# Not yet: anything needing react_codegen_rncore, which RN's codegen produces. See
# scripts/run-codegen.js and docs/PORTING.md.
#   add_react_common_subdir(react/renderer/components/modal)
