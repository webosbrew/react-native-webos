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

# <Video> needs Qt Multimedia, which every television has and a development desktop may
# not - see qt5/CMakeLists.txt. RN_WEBOS_HAVE_VIDEO is read by MountingManager.cpp and
# ReactHost.cpp, which are the only two files that name the component.
# ... and a television may not either: webOS 1 ships no libQt5Multimedia at all, which
# qt5/CMakeLists.txt notices while building the stubs and reports as RN_WEBOS_QT_NO_Multimedia.
# Compiled out rather than dlopened for that case, because on a set with no such library
# there is nothing for <Video> to degrade TO - the component cannot work at any price, and a
# plugin that never loads is a more elaborate way of saying the same thing.
if (RN_WEBOS_QT_NO_Multimedia)
    set(RN_WEBOS_HAVE_VIDEO 0)
    set(RN_WEBOS_VIDEO_SRCS_COMPONENT "")
    set(RN_WEBOS_VIDEO_SRCS_VIEW "")
elseif (TARGET Qt5::Multimedia OR NOT RN_WEBOS_HOST)
    set(RN_WEBOS_HAVE_VIDEO 1)
    set(RN_WEBOS_VIDEO_SRCS_COMPONENT
            "${CMAKE_CURRENT_LIST_DIR}/../platform/VideoComponent.cpp")
    set(RN_WEBOS_VIDEO_SRCS_VIEW
            "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSVideoView.cpp")
else ()
    set(RN_WEBOS_HAVE_VIDEO 0)
    set(RN_WEBOS_VIDEO_SRCS_COMPONENT "")
    set(RN_WEBOS_VIDEO_SRCS_VIEW "")
endif ()
add_compile_definitions(RN_WEBOS_HAVE_VIDEO=${RN_WEBOS_HAVE_VIDEO})

add_library(react_webos_platform OBJECT
        # bindHasComponentProvider - installs __nativeComponentRegistry__hasComponent, the
        # global RN's JS calls before it will resolve any host component.
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native/NativeComponentRegistryBinding.cpp"

        # The platform's own modules.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ExceptionsManager.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/JSRuntimeFactory.cpp")

target_include_directories(react_webos_platform PUBLIC
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native"
        "${CMAKE_CURRENT_LIST_DIR}/../platform")

target_link_libraries(react_webos_platform
        hermes-engine::hermesvm
        react_codegen_rncore
        react_nativemodule_core
        react_renderer_componentregistry
        react_renderer_core
        jsi
        folly_runtime
        glog)

target_compile_reactnative_options(react_webos_platform PRIVATE)


# React Native's text measurement is per-platform, and the one non-Android, non-Apple
# implementation it ships is a stub that answers with the constraint's minimum size - so
# every string measures as nothing. Swap the file out of React Native's own target rather
# than fork the target: the rest of what it compiles is cross-platform and wanted.
# The same swap for <Modal>. React Native asks the platform how big a modal's surface is
# through a free function, and the cross-platform implementation it ships answers {0, 0} -
# so a modal lays its children out at nothing. platform/ModalHostViewScreenSize.cpp answers
# with the surface ReactHost was given.
get_target_property(_modal_srcs rrc_modal SOURCES)
list(FILTER _modal_srcs EXCLUDE REGEX "platform/cxx/ModalHostViewUtils\\.cpp$")
list(APPEND _modal_srcs "${CMAKE_CURRENT_LIST_DIR}/../platform/ModalHostViewScreenSize.cpp")
set_target_properties(rrc_modal PROPERTIES SOURCES "${_modal_srcs}")
target_include_directories(rrc_modal PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../platform"
        "${CMAKE_CURRENT_LIST_DIR}/../codegen")

get_target_property(_textlayout_srcs react_renderer_textlayoutmanager SOURCES)
list(FILTER _textlayout_srcs EXCLUDE REGEX "platform/cxx/.*/TextLayoutManager\\.cpp$")
list(APPEND _textlayout_srcs "${CMAKE_CURRENT_LIST_DIR}/../platform/TextLayoutManager.cpp")
set_target_properties(react_renderer_textlayoutmanager PROPERTIES SOURCES "${_textlayout_srcs}")
target_include_directories(react_renderer_textlayoutmanager PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/../platform")
# Deliberately NOT linked against Qt any more. The measuring moved to
# platform/TextMeasure.cpp, which lives in the Qt layer, so this target is now ordinary
# cross-platform C++ that reaches Qt through a pointer - which is what lets one copy of it
# serve both halves of a universal build. See platform/TextMeasure.h.

# The Qt half of the platform: everything that mounts, draws or pumps an event loop. Kept
# apart from react_webos_platform above so that the headless probes - which have no window
# and no display - do not have to link Qt to run.
add_library(react_webos_qt OBJECT
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSTextView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextSupport.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextMeasure.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/KeyInput.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/FocusManager.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/CoreModules.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSImageView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSScrollView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSModalView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSBlurPass.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSDecorationMaterial.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSRoundedRect.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSBlendMode.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSShadowMaterial.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSGradientMaterial.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSColorFilter.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/PropAudit.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/CrashHandler.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSImageMaterial.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/Networking.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ImageLoader.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/Qt50Compat.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebSocketModule.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextInputComponent.cpp"
        ${RN_WEBOS_VIDEO_SRCS_COMPONENT}
        "$<IF:$<BOOL:${RN_WEBOS_HOST}>,${CMAKE_CURRENT_LIST_DIR}/../platform/LunaService.host.cpp,${CMAKE_CURRENT_LIST_DIR}/../platform/LunaService.cpp>"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/DevServer.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSTextInputView.cpp"
        ${RN_WEBOS_VIDEO_SRCS_VIEW}
        # BaseTextInputProps is the cross-platform half of React Native's text input, and
        # its own target compiles the Android half beside it - so this one source is taken
        # directly rather than by linking rrc_textinput.
        "${REACT_COMMON_DIR}/react/renderer/components/textinput/BaseTextInputProps.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/MountingManager.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ReactHost.cpp")

target_include_directories(react_webos_qt PUBLIC
        "${REACT_COMMON_DIR}/react/renderer/components/textinput"
        "${CMAKE_CURRENT_LIST_DIR}/../platform"
        "${CMAKE_CURRENT_LIST_DIR}/../qt5")

target_link_libraries(react_webos_qt
        # webOS' own helper library, header and all, straight from the NDK - which is why
        # nothing here has to declare LSError's layout or run a GMainLoop. It is the
        # service bus, so the host build has no use for it and no copy of it: see
        # platform/LunaService.host.cpp, which is what replaces everything it provided.
        $<$<NOT:$<BOOL:${RN_WEBOS_HOST}>>:helpers>
        qt5-tv
        react_webos_platform
        react_codegen_rncore
        react_renderer_scheduler
        react_renderer_uimanager
        react_renderer_mounting
        react_renderer_componentregistry
        react_renderer_core
        react_renderer_graphics
        rrc_view
        rrc_root
        rrc_image
        react_renderer_imagemanager
        react_nativemodule_core
        react_nativemodule_defaults
        react_utils
        jsi
        folly_runtime
        glog)

target_compile_reactnative_options(react_webos_qt PRIVATE)


# The whole of React Native's C++, as one list. ReactCommon is built as sixty-odd
# libraries with no umbrella target of its own, and the closure is the same for anything
# that hosts a React instance - so it is written down once here rather than copied into
# every executable.
#
# A variable and not an INTERFACE library, which would be the obvious shape: these are
# OBJECT libraries, and CMake adds an object library's files to a target that links it
# *directly* only. Behind an INTERFACE target the usage requirements propagate and the
# object files do not, so everything compiles, links, and fails with undefined references
# to the very sources that were built.
set(RN_WEBOS_LIBS
        rrc_root rrc_view rrc_text rrc_scrollview rrc_image rrc_modal
        rrc_legacyviewmanagerinterop
        react_renderer_core react_renderer_graphics react_renderer_debug
        react_renderer_attributedstring react_renderer_mounting
        react_renderer_componentregistry react_renderer_telemetry
        react_renderer_consistency react_renderer_observers_events
        react_renderer_scheduler react_renderer_uimanager
        react_renderer_runtimescheduler react_renderer_animations
        react_renderer_leakchecker react_renderer_imagemanager
        react_renderer_textlayoutmanager react_renderer_animationbackend
        react_renderer_viewtransition react_renderer_bridging react_renderer_dom
        react_renderer_element react_renderer_css react_renderer_animated
        react_renderer_uimanager_consistency
        react_renderer_observers_intersection react_renderer_observers_mutation
        react_codegen_rncore
        bridgeless bridgelesshermes react_cxxreact jsireact jserrorhandler jsitooling
        react_performance_timeline react_performance_cdpmetrics
        hermes_executor_common hermes_inspector_modern
        devtoolsruntimesettings react_nativemodule_devtoolsruntimesettings
        react_nativemodule_core react_nativemodule_defaults
        react_nativemodule_dom react_nativemodule_microtasks
        react_nativemodule_featureflags react_nativemodule_webperformance
        react_nativemodule_idlecallbacks react_nativemodule_intersectionobserver
        react_nativemodule_mutationobserver react_nativemodule_viewtransition
        react_utils react_debug react_featureflags react_timing react_bridging
        callinvoker reactperflogger logger oscompat
        jsinspector jsinspector_tracing jsinspector_cdp jsinspector_network
        yogacore folly_runtime glog double-conversion fmt fast_float
        jsi webos_compat hermes-engine::hermesvm
        pthread atomic
        CACHE INTERNAL "React Native's C++ link closure")
