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
# On the host it is whether this desktop happens to have QtMultimedia; on a television it
# is whether that generation shipped it, which qt5/CMakeLists.txt reads off the dump and
# publishes as <abi>_HAVE_VIDEO. Per ABI rather than global, because a compat build
# carries a webOS 1 half that has no such library and a modern half that does.
function(_rn_webos_video ABI NO_VIDEO OUT_HAVE OUT_SRCS)
    # The caller can refuse it outright, which the compat variant does. One executable has
    # one DT_NEEDED list, and naming a library webOS 1 does not ship stops the binary
    # loading there - which is the one thing that variant exists for. So <Video> is out of
    # the compat variant on every set, not only the old one, and the JavaScript sees the
    # same __webosCapabilities.video it sees on webOS 1. The standard variant keeps it.
    if (NO_VIDEO)
        set(${OUT_HAVE} 0 PARENT_SCOPE)
        set(${OUT_SRCS} "" PARENT_SCOPE)
        return()
    endif ()
    # The cache variable qt5/CMakeLists.txt sets, not `TARGET Qt5::Multimedia`: imported
    # targets are directory-scoped and this function runs somewhere else, so that test was
    # always false and the host build never had video.
    if (RN_WEBOS_HOST AND NOT RN_WEBOS_HOST_HAVE_MULTIMEDIA)
        set(${OUT_HAVE} 0 PARENT_SCOPE)
        set(${OUT_SRCS} "" PARENT_SCOPE)
        return()
    endif ()
    if (NOT RN_WEBOS_HOST AND DEFINED ${ABI}_HAVE_VIDEO AND NOT ${ABI}_HAVE_VIDEO)
        set(${OUT_HAVE} 0 PARENT_SCOPE)
        set(${OUT_SRCS} "" PARENT_SCOPE)
        return()
    endif ()
    set(${OUT_HAVE} 1 PARENT_SCOPE)
    set(${OUT_SRCS}
            "${CMAKE_CURRENT_LIST_DIR}/../platform/VideoComponent.cpp"
            "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSVideoView.cpp" PARENT_SCOPE)
endfunction()

add_library(react_webos_platform OBJECT
        # bindHasComponentProvider - installs __nativeComponentRegistry__hasComponent, the
        # global RN's JS calls before it will resolve any host component.
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native/NativeComponentRegistryBinding.cpp"

        # The platform's own modules.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ExceptionsManager.cpp"
        # The --log-file sink. Here rather than in the Qt layer because both halves write
        # to it - the console binding from the Qt side, ExceptionsManager from this one -
        # and a compat build compiles and SEALS the Qt layer twice, so a copy over there
        # would be two copies with one open file between them. See platform/JsLog.h.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/JsLog.cpp"
        # The heap instrument, here for JsLog's reason and one of its own: it keeps a sample
        # counter and reads the environment once, and a compat build compiling the Qt layer
        # twice would give the two sealed halves a counter each. It needs jsi and /proc and
        # nothing else, so it does not belong over there anyway.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/HeapLog.cpp"
        # The image loader's stage counters, which HeapLog prints and the Qt layer
        # increments. Here for the same two reasons HeapLog is: they are process-wide state,
        # and the Qt layer is compiled twice and sealed in a compat build - so a definition
        # over there would be two sets of counters with one log line between them. The file
        # is <atomic> and nothing else; see platform/ImageStageCounters.h.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ImageStageCounters.cpp"
        # The .so modules an app ships, and the ABI checking that has to happen before one
        # of them is trusted. Here rather than in the Qt layer for JsLog's reason and one of
        # its own: a compat build compiles the Qt layer twice and seals each copy, so a
        # loader over there would be two loaders with one lib/modules/ between them - two
        # dlopens of the same file, two RNRegistrars, and a module registered twice under
        # one name. It needs dlfcn, folly and jsi and nothing of Qt's; the one Qt fact it
        # cannot get for itself, sizeof(qreal), is handed to it by ReactHost.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ModuleLoader.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/JSRuntimeFactory.cpp")

target_include_directories(react_webos_platform PUBLIC
        "${REACT_COMMON_DIR}/react/renderer/componentregistry/native"
        # The public contract header, which the loader includes by the same
        # <react-native-webos/ModuleAbi.h> spelling a module author writes. PUBLIC so the Qt
        # layer sees it too - ReactHost holds a ModuleLoader, whose header mentions the type.
        "${CMAKE_CURRENT_LIST_DIR}/../include"
        "${CMAKE_CURRENT_LIST_DIR}/../platform")

target_link_libraries(react_webos_platform
        hermes-engine::hermesvm
        react_codegen_rncore
        react_nativemodule_core
        react_renderer_componentregistry
        react_renderer_core
        jsi
        folly_runtime
        glog
        # dlopen and dlsym, for ModuleLoader.cpp. glibc keeps them in libdl until 2.34 and
        # the television is on 2.12, so this is a real library rather than an empty variable
        # there - and it has to be named HERE rather than only on the executables, because
        # everything that links this layer inherits the reference. The probes did not name
        # it and stopped linking the moment the loader arrived.
        ${CMAKE_DL_LIBS})

target_compile_reactnative_options(react_webos_platform PRIVATE)

# Qt symbols older firmware never exported, compiled ONCE for the whole binary - not per
# ABI half, because they are ABI-neutral and one definition serves both. Its own target
# because react_webos_platform above is deliberately Qt-free, so that the headless probes
# do not have to link Qt to run, and this needs Qt's headers.
add_library(react_webos_qt_old_symbols OBJECT
        "${CMAKE_CURRENT_LIST_DIR}/../platform/QtOldSymbols.cpp")
# Headers only, never the stubs. Both stub sets carry the same SONAMEs - a stub IS
# libQt5Quick.so.5 as far as the linker is concerned - so dragging the floor's set onto an
# executable that also links the union set puts two libQt5Quick.so.5 on the line, and the
# first one wins. The floor's has no setX(float) in it, and the float half stops linking.
if (RN_WEBOS_HOST)
    target_link_libraries(react_webos_qt_old_symbols qt5-tv)
else ()
    target_link_libraries(react_webos_qt_old_symbols qt5-headers)
endif ()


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
# serve both halves of a compat build. See platform/TextMeasure.h.

# The Qt half of the platform: everything that mounts, draws or pumps an event loop. Kept
# apart from react_webos_platform above so that the headless probes - which have no window
# and no display - do not have to link Qt to run.
# The Qt half of the platform: everything that mounts, draws or pumps an event loop. Kept
# apart from react_webos_platform above so that the headless probes - which have no window
# and no display - do not have to link Qt to run.
#
# A function, because a compat build needs two of it. Everything below is compiled once
# per Qt ABI, against that ABI's headers, and the two results are sealed so neither can
# see the other's symbols - which is the only way two different sizeof(QRectF) coexist in
# one binary. ABI is the interface target carrying QT_COORD_TYPE and the once-inline
# workarounds for that generation; on the host it is just the desktop's Qt.
function(rn_webos_add_qt_layer TARGET ABI NO_VIDEO)
    _rn_webos_video("${ABI}" "${NO_VIDEO}" _have_video _video_srcs)

add_library(${TARGET} OBJECT
        ${_video_srcs}
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSTextView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextSupport.cpp"
        # The app's own fonts. Here rather than in react_webos_platform because it is
        # QFontDatabase and nothing else, and because the table it builds is read by
        # TextSupport.cpp two lines above - a compat build compiles both of them once
        # per ABI, so the pair stays inside whichever half is the one that runs.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/FontRegistry.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextMeasure.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/KeyInput.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/FocusManager.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/CoreModules.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSImageView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSScrollView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSModalView.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSBlurPass.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSGL.cpp"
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
        # Compiled for both targets. It talks to the bus only through LunaService, whose
        # host stub reports no subscription at all - so the desktop exercises the module's
        # honest-degradation path rather than needing a second implementation of it.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/NetInfo.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ImageLoader.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/Qt50Compat.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebSocketModule.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/TextInputComponent.cpp"
        # The webOS half of <TextInput>'s props - secureTextEntry and the rest of what
        # BaseTextInputProps leaves to each platform. See WebOSTextInputProps.h.
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSTextInputProps.cpp"
                "$<IF:$<BOOL:${RN_WEBOS_HOST}>,${CMAKE_CURRENT_LIST_DIR}/../platform/LunaService.host.cpp,${CMAKE_CURRENT_LIST_DIR}/../platform/LunaService.cpp>"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/DevServer.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/WebOSTextInputView.cpp"
        # BaseTextInputProps is the cross-platform half of React Native's text input, and
        # its own target compiles the Android half beside it - so this one source is taken
        # directly rather than by linking rrc_textinput.
        "${REACT_COMMON_DIR}/react/renderer/components/textinput/BaseTextInputProps.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/MountingManager.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../platform/ReactHost.cpp")

target_include_directories(${TARGET} PUBLIC
        "${REACT_COMMON_DIR}/react/renderer/components/textinput"
        "${CMAKE_CURRENT_LIST_DIR}/../platform"
        "${CMAKE_CURRENT_LIST_DIR}/../qt5")

target_link_libraries(${TARGET}
        # webOS' own helper library, header and all, straight from the NDK - which is why
        # nothing here has to declare LSError's layout or run a GMainLoop. It is the
        # service bus, so the host build has no use for it and no copy of it: see
        # platform/LunaService.host.cpp, which is what replaces everything it provided.
        $<$<NOT:$<BOOL:${RN_WEBOS_HOST}>>:helpers>
        ${ABI}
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

target_compile_reactnative_options(${TARGET} PRIVATE)
    target_compile_definitions(${TARGET} PRIVATE RN_WEBOS_HAVE_VIDEO=${_have_video})

    # Which target this is, for the one place where a desktop and a television disagree
    # about what an interface MEANS rather than about whether it exists: Qt's own gstreamer
    # backend implements QVideoWindowControl, and it paints into the app's window instead of
    # positioning a hardware plane - see platform/WebOSVideoView.cpp. Always defined, 0 or 1,
    # so `#if RN_WEBOS_HOST_BUILD` reads the same way RN_WEBOS_HAVE_VIDEO already does.
    target_compile_definitions(${TARGET} PRIVATE
            RN_WEBOS_HOST_BUILD=$<BOOL:${RN_WEBOS_HOST}>)

    # Hidden by default, so that the sealing pass in app/CMakeLists.txt can localise every
    # symbol this half defines and leave only its entry point global. Without it the two
    # halves collide on every non-inline member they both define - WebOSView::updateOutline
    # and a thousand others - and, worse, quietly share the COMDAT copies of the inline
    # ones, where one half would be reading the other's field offsets.
    if (NO_VIDEO)
        target_compile_options(${TARGET} PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden
                # GCC gives a static local in an inline function or template STB_GNU_UNIQUE
                # binding, which guarantees one instance process-wide - and which objcopy will
                # not localise, because localising it is precisely what the binding forbids.
                # The guarantee is the wrong one here: each half needs its own. Without this
                # the sealing pass silently leaves a few hundred symbols global and the link
                # fails on every one of them.
                -fno-gnu-unique)
    endif ()
endfunction()

# The standard variant: one Qt ABI, whichever QT5_FLOOR_FIRMWARE names, with <Video> if
# that generation has QtMultimedia. On the host it is the desktop's own Qt.
if (RN_WEBOS_HOST)
    rn_webos_add_qt_layer(react_webos_qt qt5-tv OFF)
else ()
    rn_webos_add_qt_layer(react_webos_qt qt5-abi-floor OFF)
endif ()

# And the compat variant, which is two of them: the same sources compiled against each Qt
# ABI, sealed apart by cmake/seal.cmake, and linked into one binary that picks at startup.
# Both go without <Video> - see _rn_webos_video above.
#
# One binary can carry both halves because of lazy binding: the half that does not run
# leaves its Qt calls unresolved, and the loader only minds an undefined function when
# something calls it. The shipped binary relies on this already - both
# _ZN10QQuickItem4setXEf and _ZN10QQuickItem4setXEd are present, each as an R_ARM_JUMP_SLOT
# through the PLT. What is NOT lazy is data, and any function whose address is taken, which
# is why a signal connected by pointer-to-member has to resolve at load whichever half runs.
#
# Still two products and not one option choosing a winner, because an app cannot be given
# both properties at once and should not have the trade decided by a default it never read:
# build/runtime/ runs on webOS 2.2.3 and up and has <Video> (rn-app 4,269,140 bytes),
# build/runtime-compat/ runs on webOS 1 and up and does not (5,012,748). The choice is made
# by which directory scripts/package-webos.js is pointed at; it takes either.
if (RN_WEBOS_COMPAT)
    rn_webos_add_qt_layer(react_webos_qt_compat qt5-abi-floor ON)
    rn_webos_add_qt_layer(react_webos_qt_compat_old qt5-abi-second ON)
endif ()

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
