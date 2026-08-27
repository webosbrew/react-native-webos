# On the host target there is no firmware to link against and no compatibility floor to
# enforce - the point of that build is to iterate on the renderer with a debugger and a
# resizable window, not to produce something shippable. So qt5-tv becomes the desktop's
# own Qt and everything downstream is unchanged, because qt5-tv is the only name the rest
# of the project knows.
#
# This is also why the host target must never be the one that decides: the desktop here is
# Qt 5.15 and the television is 5.12.3, so an API that arrived in between builds cleanly
# here and fails at link time on the target - which is exactly what the stubs below are
# for. A green host build is not a green build.
if (RN_WEBOS_HOST)
    find_package(Qt5 REQUIRED COMPONENTS Core Gui Qml Quick Network)
    # Optional here alone: <Video> is the television's hardware plane, reached through
    # wl_webos_foreign, and a desktop has no equivalent to iterate on. A host without
    # qtmultimedia5-dev builds everything else rather than refusing to configure.
    find_package(Qt5Multimedia QUIET)
    add_library(qt5-tv INTERFACE)
    target_link_libraries(qt5-tv INTERFACE
            Qt5::Core Qt5::Gui Qt5::Qml Qt5::Quick Qt5::Network)
    if (Qt5Multimedia_FOUND)
        target_link_libraries(qt5-tv INTERFACE Qt5::Multimedia)
    else ()
        message(STATUS "No Qt5Multimedia: the host build leaves <Video> out")
    endif ()
    message(STATUS "Qt for the host target: ${Qt5Core_VERSION} (the TV is 5.12.3)")
    return()
endif ()

# The Qt that is already on the TV: headers from upstream, symbols from the firmware.
#
# Ported from the webosbrew samples repository (qt/libqt5), which is where this technique
# was worked out; the only change is that there is one floor here instead of two. React
# Native needs a C++20 toolchain and a shipped libstdc++, so webOS 1 was never reachable.
#
# Every webOS release from 1.2 to 11 ships Qt 5 - Core, Gui, Qml and Quick - because
# LSM, the surface manager the entire UI lives in, is itself a Qt Quick compositor. So
# a Qt app on a TV ships no Qt at all, exactly like the SDL samples ship no SDL.
#
# What it does have to get right is which Qt it builds against. The versions run from
# 5.0.0 on webOS 1 to 5.12.12 on webOS 11, and Qt's compatibility promise points one
# way only: code built against an older Qt keeps working against a newer one, never
# the reverse. The NDK has 5.15.14 - newer than every TV, and with no QtQml at all -
# so building against it and running on 5.0.0 is precisely the direction Qt does not
# promise.
#
# Hence the stubs below. Each exports exactly the symbols one firmware dump lists for
# that library, and nothing else, which turns linking into the compatibility check:
# call an API that arrived after the floor release and the build fails, naming the
# mangled symbol it wanted. That is a better answer than -verify can give here, and it
# arrives before the ipk exists. See README.md for how to read the failure.

include(FetchContent)

# Extracted headers should be stamped with extraction time, not the tarball's 2023.
if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif ()

set(QT5_FLOOR_FIRMWARE "03.40.82.01-HE_DTV_W21P_AFADATAA" CACHE STRING
        "Firmware dump the Qt stubs are generated from - webOS 6.4, Qt 5.12.3")
set(WEBOS_FW_DATA_DIR "/usr/share/webosbrew/compat-checker/data" CACHE PATH
        "Firmware symbol dumps, as installed by the webosbrew toolbox")
set(WEBOS_FW_DATA_URL
        "https://raw.githubusercontent.com/webosbrew/dev-toolbox-cli/main/common/data"
        CACHE STRING "Where to fetch dumps from when WEBOS_FW_DATA_DIR has none")

# qtdeclarative is the one piece that is not on the machine already: the NDK's Qt is
# built without QtQml and QtQuick, so their headers have to come from upstream. Only
# headers - none of this is compiled. The tag matches the NDK's QtCore exactly, which
# keeps the two halves of the include path from disagreeing about anything.
set(QT5_DECLARATIVE_TAG "v5.15.14-lts-lgpl" CACHE STRING "qtdeclarative tag to take headers from")

# --- the dumps -------------------------------------------------------------------
#
# Prefer the local install, because anyone who can run the -verify targets already has
# it; fall back to fetching the handful of files needed.
function(_qt5_fw_file FIRMWARE NAME OUT_VAR)
    set(_local "${WEBOS_FW_DATA_DIR}/${FIRMWARE}/${NAME}")
    if (EXISTS "${_local}")
        set(${OUT_VAR} "${_local}" PARENT_SCOPE)
        return()
    endif ()

    set(_cached "${CMAKE_CURRENT_BINARY_DIR}/fw/${FIRMWARE}/${NAME}")
    if (NOT EXISTS "${_cached}")
        message(STATUS "Fetching firmware symbols: ${FIRMWARE}/${NAME}")
        file(DOWNLOAD "${WEBOS_FW_DATA_URL}/${FIRMWARE}/${NAME}" "${_cached}"
                STATUS _status TLS_VERIFY ON)
        list(GET _status 0 _code)
        if (NOT _code EQUAL 0)
            list(GET _status 1 _message)
            file(REMOVE "${_cached}")
            message(FATAL_ERROR "Could not fetch ${NAME} for ${FIRMWARE}: ${_message}")
        endif ()
    endif ()
    set(${OUT_VAR} "${_cached}" PARENT_SCOPE)
endfunction()

# index.json maps SONAME -> dump file, which is what keeps the Qt version out of this
# file: libQt5Core.so.5 is libQt5Core.so.5.0.0.json on webOS 1 and .5.12.12.json on
# webOS 11, and only the dump knows which.
function(_qt5_stub_source FIRMWARE SONAME OUT_VAR)
    _qt5_fw_file("${FIRMWARE}" "index.json" _index_file)
    file(READ "${_index_file}" _index)
    string(REGEX MATCH "\"${SONAME}\"[ \t]*:[ \t]*\"([^\"]+)\"" _matched "${_index}")
    if (NOT _matched)
        message(FATAL_ERROR "${SONAME} is not in ${FIRMWARE} - "
                "that release has no such library, so nothing can link against it")
    endif ()
    _qt5_fw_file("${FIRMWARE}" "${CMAKE_MATCH_1}" _dump_file)

    file(READ "${_dump_file}" _dump)
    string(REGEX MATCH "\"symbols\"[ \t]*:[ \t]*\\[([^]]*)\\]" _ignored "${_dump}")
    string(REGEX MATCHALL "\"[^\"]+\"" _symbols "${CMAKE_MATCH_1}")

    # Assembly rather than the aliasing linker script webos-userland uses for its C
    # stubs, because a C++ library exports data as well as functions and the two cannot
    # share a symbol type. `QObject::staticMetaObject` and `typeinfo for QObject` are
    # objects; export them as %function and the linker resolves code that takes their
    # address to a PLT entry, so Qt walks a jump instruction thinking it is a
    # QMetaObject and the app dies in QMetaObjectPrivate::signalOffset. Typing every
    # symbol %object is the safe direction: calls still route through the PLT via their
    # own relocations, and addresses come out as addresses.
    set(_lines ".data\ndummy_data:\n.space 4\n")
    foreach (_symbol IN LISTS _symbols)
        # Dumps of webOS 4 and newer carry glibc-style version tags (Qt_5); older ones
        # do not. Strip them: an unversioned reference binds to the default version on
        # the sets that have one, which is the only form that works on both.
        string(REGEX REPLACE "@.*$" "" _symbol "${_symbol}")
        string(REGEX REPLACE "\"" "" _symbol "${_symbol}")
        string(APPEND _lines ".globl ${_symbol}\n.set ${_symbol}, dummy_data\n"
                ".type ${_symbol}, %object\n")
    endforeach ()

    set(_source "${CMAKE_CURRENT_BINARY_DIR}/${FIRMWARE}-${SONAME}.S")
    file(WRITE "${_source}" "${_lines}")
    set(${OUT_VAR} "${_source}" PARENT_SCOPE)
endfunction()

enable_language(ASM)

# One set of stubs per floor, the way media/smp/common is built once per ABI generation.
# A sample picks its floor by which interface target it links, and gets a linker that
# refuses everything newer.
#
# libwebos-platform-interface is not Qt, but it is reached the same way and comes from the
# same dump: it is where LG's QPA plugin keeps the webOS-specific parts of a window, and
# webos_shell.h calls three of its functions. Linking it is what puts it in DT_NEEDED,
# which in turn is what lets a weak reference like setKeyMask resolve at startup rather
# than staying null.
function(_qt5_add_stub_set TARGET FIRMWARE)
    foreach (_module IN ITEMS Core Gui Network Qml Quick Multimedia webos-platform-interface)
        if (_module STREQUAL "webos-platform-interface")
            set(_soname "libwebos-platform-interface.so.1")
            set(_output "webos-platform-interface")
            set(_soversion 1)
        else ()
            set(_soname "libQt5${_module}.so.5")
            set(_output "Qt5${_module}")
            set(_soversion 5)
        endif ()
        _qt5_stub_source("${FIRMWARE}" "${_soname}" _source)
        add_library(${TARGET}-${_module}-stub SHARED "${_source}")
        # SOVERSION 5 is what names the file libQt5<x>.so.5 and stamps that SONAME into
        # anything linking it, which is how the loader finds the TV's copy. Never shipped.
        set_target_properties(${TARGET}-${_module}-stub PROPERTIES
                OUTPUT_NAME "${_output}"
                SOVERSION ${_soversion}
                LINKER_LANGUAGE C
                LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/stub/${TARGET}")
        # Nothing in the stub needs libc, and it is never loaded anyway.
        target_link_options(${TARGET}-${_module}-stub PRIVATE -nostdlib)
        target_link_libraries(${TARGET} INTERFACE ${TARGET}-${_module}-stub)
    endforeach ()
endfunction()

# --- the headers -----------------------------------------------------------------

# QtCore and QtGui come from the NDK. find_package is only for its include paths and
# for the moc it brings along - Qt5::Core is deliberately never linked, because that
# would put the NDK's 5.15 library on the link line and undo everything above.
find_package(Qt5 5.15 COMPONENTS Core Gui Network REQUIRED)

FetchContent_Declare(qtdeclarative
        URL "https://github.com/qt/qtdeclarative/archive/refs/tags/${QT5_DECLARATIVE_TAG}.tar.gz"
        URL_HASH SHA256=8683028e69ab782a05aecaadff9976fa404b8f1182b3ac1cde63d604230bb2a5
        SOURCE_SUBDIR do-not-add-this-project)
if (NOT qtdeclarative_POPULATED)
    message(STATUS "Fetching qtdeclarative ${QT5_DECLARATIVE_TAG} (the NDK has no QtQml headers)")
    FetchContent_MakeAvailable(qtdeclarative)
endif ()

# QtMultimedia, for the same reason and by the same route. The television has
# libQt5Multimedia and a mediaservice plugin - libqtmultimedia_umedia.so - which is LG's own
# QMediaPlayer backend over com.webos.media, driving the video plane through WebOSExported.
# Using it means not reimplementing the half of that this port had already started to.
FetchContent_Declare(qtmultimedia
        URL "https://github.com/qt/qtmultimedia/archive/refs/tags/${QT5_DECLARATIVE_TAG}.tar.gz"
        URL_HASH SHA256=f82c2133348fce58679cd69de62e271bdb91681c0c39e66034c450c2b9b9c55d
        SOURCE_SUBDIR do-not-add-this-project)
if (NOT qtmultimedia_POPULATED)
    message(STATUS "Fetching qtmultimedia ${QT5_DECLARATIVE_TAG} (the NDK has no QtMultimedia headers)")
    FetchContent_MakeAvailable(qtmultimedia)
endif ()

# A Qt module's source tree has no include/ directory - <QtQuick/QQuickView> and the
# lowercase headers next to it are generated by syncqt.pl, which every Qt build runs
# first. The NDK ships that script, so run it here for the same effect: a tree of
# one-line forwarding headers pointing back into the sources above.
set(_qtdeclarative_include "${CMAKE_CURRENT_BINARY_DIR}/qtdeclarative-include")
if (NOT EXISTS "${_qtdeclarative_include}/include/QtQuick/QQuickView")
    find_package(Perl REQUIRED)
    get_target_property(_moc Qt5::moc IMPORTED_LOCATION)
    get_filename_component(_qt_bin "${_moc}" DIRECTORY)
    message(STATUS "Generating QtQml and QtQuick headers with syncqt")
    execute_process(
            COMMAND "${PERL_EXECUTABLE}" "${_qt_bin}/syncqt.pl"
            -version "${Qt5Core_VERSION}"
            -outdir "${_qtdeclarative_include}"
            -builddir "${_qtdeclarative_include}"
            "${qtdeclarative_SOURCE_DIR}"
            OUTPUT_QUIET
            RESULT_VARIABLE _syncqt_result)
    if (NOT _syncqt_result EQUAL 0)
        message(FATAL_ERROR "syncqt.pl failed (${_syncqt_result})")
    endif ()
endif ()

# Headers only, stubs only - no Qt library from the NDK.
add_library(qt5-headers INTERFACE)
set(_qtmultimedia_include "${CMAKE_CURRENT_BINARY_DIR}/qtmultimedia-include")
if (NOT EXISTS "${_qtmultimedia_include}/include/QtMultimedia/QMediaPlayer")
    find_package(Perl REQUIRED)
    get_target_property(_moc Qt5::moc IMPORTED_LOCATION)
    get_filename_component(_qt_bin "${_moc}" DIRECTORY)
    message(STATUS "Generating QtMultimedia headers with syncqt")
    execute_process(
            COMMAND "${PERL_EXECUTABLE}" "${_qt_bin}/syncqt.pl"
            -version "${Qt5Core_VERSION}"
            -outdir "${_qtmultimedia_include}"
            -builddir "${_qtmultimedia_include}"
            "${qtmultimedia_SOURCE_DIR}"
            OUTPUT_QUIET
            RESULT_VARIABLE _syncqt_mm_result)
    if (NOT _syncqt_mm_result EQUAL 0)
        message(FATAL_ERROR "syncqt.pl failed for qtmultimedia (${_syncqt_mm_result})")
    endif ()
endif ()

target_include_directories(qt5-headers SYSTEM INTERFACE
        ${Qt5Core_INCLUDE_DIRS}
        ${Qt5Gui_INCLUDE_DIRS}
        ${Qt5Network_INCLUDE_DIRS}
        "${_qtdeclarative_include}/include"
        "${_qtmultimedia_include}/include"
        "${_qtmultimedia_include}/include/QtMultimedia"
        "${_qtdeclarative_include}/include/QtQml"
        "${_qtdeclarative_include}/include/QtQuick"
        # webos_shell.h, which is this directory's own
        "${CMAKE_CURRENT_SOURCE_DIR}")
# configure writes these, and it is not being run - see config/.
#
# BEFORE, and deliberately not SYSTEM: config/QtGui/qtgui-config.h has to be found ahead of
# the NDK's own, and every Qt directory here is a -isystem path. GCC searches every -I
# before any -isystem, so a plain include directory is what puts ours first - and
# #include_next inside it then still reaches the NDK's for everything it does not correct.
target_include_directories(qt5-headers BEFORE INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/config")

target_compile_definitions(qt5-headers INTERFACE ${Qt5Core_DEFINITIONS} ${Qt5Gui_DEFINITIONS})
# QT_NO_KEYWORDS, because Qt and React Native both want the word `emit`.
#
# Qt defines it as a macro that expands to nothing; ReactCommon's bridging/EventEmitter.h
# declares `void emit(...)`, and a translation unit that includes Qt first fails to parse it
# with an error pointing deep inside React Native. Nothing in this port uses emit, signals or
# slots - there is not a Q_OBJECT in it, because none of these classes has a signal - so the
# keywords cost nothing and their absence removes a trap from every file that mixes the two.
target_compile_definitions(qt5-headers INTERFACE QT_NO_KEYWORDS)
# Qt headers need position-independent code, and every Qt build compiles with it.
# -pie is not optional here, it is the other half of typing the stub symbols %object.
# In a position-dependent executable the linker answers a reference to library data with
# a copy relocation: the loader duplicates the bytes into the app's .bss, and the app and
# QtCore then hold two different QObject::staticMetaObject addresses. Qt compares
# meta-object pointers - qobject_cast, QML property lookup - so that silently stops
# working. A PIE reads the address out of the GOT and there is only ever one.
target_link_options(qt5-headers INTERFACE -pie)
target_compile_options(qt5-headers INTERFACE ${Qt5Core_EXECUTABLE_COMPILE_FLAGS}
        # This port ships its own libstdc++, so sized delete would resolve - but Qt's own
        # headers are compiled into this binary and the TV's Qt was not built with it.
        -fno-sized-deallocation)

add_library(qt5-tv INTERFACE)
target_link_libraries(qt5-tv INTERFACE qt5-headers)
_qt5_add_stub_set(qt5-tv "${QT5_FLOOR_FIRMWARE}")
