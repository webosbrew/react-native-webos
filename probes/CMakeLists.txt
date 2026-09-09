# The probes are the record of what has actually been run on a TV, kept building so the
# claims stay true. Each one is small and prints what it proved - the probe IS the record,
# which is why it keeps building rather than being written down somewhere that goes stale.
#
#   ares-push -d <tv> build/probes/p4-fabric-layout /media/developer/temp/p4/p4
#   ../scripts/ship-libs.sh /media/developer/temp/p4     (locally, then push lib/)
#   ares-do -d <tv> exec 'cd /media/developer/temp/p4 && ./p4'

function(add_probe name)
    add_executable(${name} "${name}.cpp")
    set_target_properties(${name} PROPERTIES
            INSTALL_RPATH "$ORIGIN/lib"
            BUILD_WITH_INSTALL_RPATH TRUE)
    target_link_libraries(${name} PRIVATE ${ARGN})
endfunction()

# Everything from here to the host-safe probes below is about a television - a shipped
# libstdc++, Hermes on armv7, the mounting layer against real Qt - and either links what a
# desktop build does not have or proves nothing when run on one.
if (NOT RN_WEBOS_HOST)

# P1: C++20 with a shipped libstdc++. Needs nothing from React Native.
add_probe(p1-cxx20 pthread)

# P3: the JSI seam - JS calling C++, C++ calling JS, and a HostObject.
# jsi now comes from React Native's copy: Hermes is built with -DJSI_DIR pointing at it,
# so there is exactly one JSI implementation in the process.
add_probe(p3-jsi hermes-engine::hermesvm jsi)

# P4: Fabric itself - descriptors, props parsing, a shadow tree, and Yoga layout.
# Deliberately not the scheduler: that needs codegen output. See scripts/run-codegen.js.
add_probe(p4-fabric-layout
        rrc_root rrc_view
        react_renderer_core react_renderer_graphics react_renderer_debug
        react_renderer_attributedstring react_renderer_mounting
        react_renderer_componentregistry react_renderer_telemetry
        react_utils react_debug react_featureflags react_timing
        yogacore folly_runtime glog double-conversion fmt fast_float
        jsi reactperflogger logger webos_compat
        jsinspector jsinspector_tracing jsinspector_cdp jsinspector_network
        oscompat rrc_legacyviewmanagerinterop
        # folly's SharedMutex needs pthread rwlocks; armv7 needs libatomic for 64-bit
        # atomics. Both are separate libraries in glibc 2.12.
        pthread atomic)

# P5: the mutations a platform layer would consume - Create, Insert, Update - pulled out
# of a real commit. Needs the scheduler side of Fabric, and so the codegen output.
add_probe(p5-mounting
        rrc_root rrc_view
        react_renderer_core react_renderer_graphics react_renderer_debug
        react_renderer_attributedstring react_renderer_mounting
        react_renderer_componentregistry react_renderer_telemetry
        react_renderer_consistency react_renderer_observers_events
        react_utils react_debug react_featureflags react_timing
        yogacore folly_runtime glog double-conversion fmt fast_float
        jsi reactperflogger logger webos_compat
        jsinspector jsinspector_tracing jsinspector_cdp jsinspector_network
        oscompat rrc_legacyviewmanagerinterop
        pthread atomic)

# P6: React Native's JavaScript driving React Native's C++ renderer. Everything the
# hand-written prelude in examples/apps/basic/ faked now comes from ReactCommon.
add_probe(p6-react-instance
        rrc_root rrc_view
        react_renderer_core react_renderer_graphics react_renderer_debug
        react_renderer_attributedstring react_renderer_mounting
        react_renderer_componentregistry react_renderer_telemetry
        react_renderer_consistency react_renderer_observers_events
        react_renderer_scheduler react_renderer_uimanager
        react_renderer_runtimescheduler react_renderer_animations
        react_renderer_leakchecker react_renderer_imagemanager
        react_renderer_textlayoutmanager react_renderer_animationbackend
        react_renderer_viewtransition react_renderer_bridging react_renderer_dom
        react_renderer_element react_renderer_css react_codegen_rncore
        rrc_text rrc_scrollview rrc_legacyviewmanagerinterop
        bridgeless bridgelesshermes react_cxxreact jsireact jserrorhandler jsitooling
        react_webos_platform react_renderer_animated
        react_performance_timeline react_performance_cdpmetrics
        hermes_executor_common hermes_inspector_modern
        devtoolsruntimesettings react_nativemodule_devtoolsruntimesettings
        react_nativemodule_core react_nativemodule_defaults
        react_nativemodule_dom react_nativemodule_microtasks
        react_nativemodule_featureflags react_nativemodule_webperformance
        react_nativemodule_idlecallbacks react_nativemodule_intersectionobserver
        react_nativemodule_mutationobserver react_nativemodule_viewtransition
        react_renderer_uimanager_consistency
        react_renderer_observers_intersection react_renderer_observers_mutation
        react_utils react_debug react_featureflags react_timing react_bridging
        callinvoker reactperflogger logger oscompat
        jsinspector jsinspector_tracing jsinspector_cdp jsinspector_network
        yogacore folly_runtime glog double-conversion fmt fast_float
        jsi webos_compat hermes-engine::hermesvm
        pthread atomic)

# Not a milestone - a crash catcher, for the Hermes-on-armv7 investigation.
add_probe(p7-hermes-crash hermes-engine::hermesvm jsi)
target_link_options(p7-hermes-crash PRIVATE -rdynamic)
# Same reason: the terminate handler prints a backtrace, and -rdynamic keeps the names.
target_link_options(p6-react-instance PRIVATE -rdynamic)

endif ()

# P8: the TV focus props survive parsing into ViewProps. Small on purpose - it needs the
# view component descriptor and nothing else - and it ASSERTS, because the failure it
# guards against (TARGET_OS_TV undefined, or a react-native without the fork) produces no
# error of its own, only props that quietly do not exist.
add_probe(p8-tv-focus
        rrc_root rrc_view
        react_renderer_core react_renderer_graphics react_renderer_debug
        react_renderer_attributedstring react_renderer_mounting
        react_renderer_componentregistry react_renderer_telemetry
        react_utils react_debug react_featureflags react_timing
        yogacore folly_runtime glog double-conversion fmt fast_float
        jsi reactperflogger logger
        jsinspector jsinspector_tracing jsinspector_cdp jsinspector_network
        oscompat rrc_legacyviewmanagerinterop
        pthread atomic)

# --- the native-module instruments ---------------------------------------------------
#
# Three shared objects that exercise platform/ModuleLoader.cpp end to end, driven from
# JavaScript by examples/conformance/modules. They are instruments and not products: no ipk
# packages them and cmake/Runtime.cmake does not stage them, exactly as no probe above is
# shipped. What they are for is that a contract nobody has exercised is not a contract.
#
# Outside the `if (NOT RN_WEBOS_HOST)` above on purpose. The loader is portable C++ - dlfcn,
# folly and jsi - and the desktop is the machine where the suite can actually be RUN. The
# cross build compiles the same three for armv7 so that the ARM link, which is the half that
# tests the export surface on the target, is exercised by every build.
#
#   cmake --build build-host --target rn-module-probe rn-module-shadow rn-module-stale
#   ./build-host/host/rn-host --modules build-host/modules --bundle <the suite> --smoke 8000
set(RN_WEBOS_MODULE_PROBE_DIR "${CMAKE_BINARY_DIR}/modules" CACHE INTERNAL
        "Where the native-module instruments are staged")

# The one that works. RN_PROBE_MODULE_NAME defaults to RNWebOSModuleProbe.
rn_webos_add_module(NAME probe
        SOURCES module-probe.cpp
        OUT_DIR "${RN_WEBOS_MODULE_PROBE_DIR}")

# The one that lies about itself. Byte for byte the same code as probe.so, described by a
# sidecar claiming it was built against a React Native this runtime is not - which is the
# ONE check that can refuse before any of the module's code has run, so it is the one worth
# proving works. What the suite asserts is both halves of the promise: that the name is not
# registered, and that the app started anyway.
rn_webos_add_module(NAME stale
        SOURCES module-probe.cpp
        OUT_DIR "${RN_WEBOS_MODULE_PROBE_DIR}"
        DEFINES RN_PROBE_MODULE_NAME="RNWebOSModuleStale"
        WRONG_REACT_NATIVE "react-native 0.72.0")

# The one that tries to be NetInfo. Its sidecar is honest and its ABI is right, so it loads;
# what it must not do is take a name the runtime serves itself. Two separate mechanisms stop
# it - the provider consults plugins last, and addModule refuses the name - and the suite
# checks the outcome an app would see: WebOSNetInfo is still NetInfo. The name is the one
# platform/NetInfo.h publishes, because claiming an invented name would test nothing.
rn_webos_add_module(NAME shadow
        SOURCES module-probe.cpp
        OUT_DIR "${RN_WEBOS_MODULE_PROBE_DIR}"
        DEFINES RN_PROBE_MODULE_NAME="WebOSNetInfo")

# The one written against include/react-native-webos/Module.h, which is the shape an author is
# offered. Its own file says what the suite asserts through it; what matters here is that it is
# added exactly as the three above are - the same one call, with no include directory named,
# because the base class needs four of React Native's and rn_webos_add_module supplies them.
rn_webos_add_module(NAME base
        SOURCES module-base.cpp
        OUT_DIR "${RN_WEBOS_MODULE_PROBE_DIR}")

add_custom_target(rn-module-probes
        DEPENDS rn-module-probe rn-module-stale rn-module-shadow rn-module-base)
