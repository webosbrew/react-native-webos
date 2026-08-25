# The probes are the record of what has actually been run on a TV, kept building so the
# claims stay true. Each one is small and prints what it proved. docs/PORTING.md has the
# results and the dates.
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

# P1: C++20 with a shipped libstdc++. Needs nothing from React Native.
add_probe(p1-cxx20 pthread)

# P3: the JSI seam - JS calling C++, C++ calling JS, and a HostObject.
add_probe(p3-jsi hermes-engine::hermesvm)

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
