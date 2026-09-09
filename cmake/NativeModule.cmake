# Native modules an app ships as .so files: what this build must tell the runtime about
# itself, and how a module is compiled and described.
#
# include/react-native-webos/ModuleAbi.h is the contract; this is the build's half of it.
# Two things live here because both are answers to the same question - "what ABI is this?" -
# and answering it in two places is how the two halves drift apart.
#
#   rn_webos_module_abi_definitions()   the facts the compiler cannot know, handed to
#                                       every translation unit this repository compiles
#   rn_webos_add_module()               a module target, plus the sidecar .json that the
#                                       loader reads BEFORE it opens the library
#
# Captured at file scope: inside a function CMAKE_CURRENT_LIST_DIR is the *calling* file's
# directory, so using it below would look for the public header next to whichever
# CMakeLists called this. Runtime.cmake and WebOSPackage.cmake keep their own the same way.
set(RN_WEBOS_MODULE_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")

# The React Native package and version, and the libstdc++ this build ships.
#
# All three are read off the files themselves rather than written down. A literal here would
# be a second place to remember on the day node_modules or the NDK moves, and the failure it
# causes - every module refused, or worse, every module accepted - is a long way from the
# line that was not edited.
function(rn_webos_module_abi_definitions)
    # react-native-tvos 0.86.2-0, not 0.86.2: the fork and the upstream package are not the
    # same C++ ABI at the same version number. ViewProps carries nextFocusUp, trapFocus* and
    # the rest only in the fork (cmake/flags.cmake refuses to configure without them), so a
    # module compiled against stock react-native lays out a different ViewProps and must not
    # be accepted here. The package NAME is therefore part of the identity, not decoration.
    file(READ "${RN_DIR}/package.json" _rn_package_json)
    string(REGEX MATCH "\"name\"[ \t]*:[ \t]*\"([^\"]+)\"" _m "${_rn_package_json}")
    set(_rn_name "${CMAKE_MATCH_1}")
    string(REGEX MATCH "\"version\"[ \t]*:[ \t]*\"([^\"]+)\"" _m "${_rn_package_json}")
    set(_rn_version "${CMAKE_MATCH_1}")
    if (NOT _rn_name OR NOT _rn_version)
        message(FATAL_ERROR "Could not read a name and version out of ${RN_DIR}/package.json")
    endif ()
    set(_tag "${_rn_name} ${_rn_version}")
    # char reactNative[32], and the compiler truncates a too-long initialiser silently.
    string(LENGTH "${_tag}" _tag_length)
    if (_tag_length GREATER 31)
        message(FATAL_ERROR
                "\"${_tag}\" does not fit RNModuleAbi::reactNative[32]. Widen the field and "
                "bump RN_MODULE_ABI_REVISION - a truncated tag compares equal to nothing.")
    endif ()

    # The header carries the same string as its fallback, for a module author compiling
    # against an installed package without this CMake. Checked rather than trusted, in the
    # spirit of the TV-props check in flags.cmake: a stale fallback would refuse every
    # module built outside the tree, and the reason would be invisible from either end.
    file(STRINGS "${RN_WEBOS_MODULE_CMAKE_DIR}/../include/react-native-webos/ModuleAbi.h"
            _fallback REGEX "^#define RN_MODULE_ABI_REACT_NATIVE ")
    if (NOT _fallback MATCHES "\"${_tag}\"")
        message(FATAL_ERROR
                "include/react-native-webos/ModuleAbi.h says ${_fallback}\n"
                "but this build is against \"${_tag}\". They are the same claim made twice; "
                "update the header.")
    endif ()

    # What a module may ask for and get. GLIBCXX_ and CXXABI_ are backward compatible - a
    # new libstdc++ keeps every old symbol version - so the NEWEST tag in the library we
    # ship is the ceiling on what a module may need. Read out of the .so with file(STRINGS)
    # rather than readelf: the version tags are ordinary NUL-terminated strings in .dynstr,
    # so this needs no binutils and works identically for the cross and host toolchains.
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.so.6
            OUTPUT_VARIABLE _libstdcxx OUTPUT_STRIP_TRAILING_WHITESPACE)
    if (NOT EXISTS "${_libstdcxx}")
        message(FATAL_ERROR "No libstdc++.so.6 from ${CMAKE_CXX_COMPILER} - got '${_libstdcxx}'")
    endif ()
    _rn_webos_newest_version("${_libstdcxx}" "GLIBCXX_" _have_glibcxx)
    _rn_webos_newest_version("${_libstdcxx}" "CXXABI_" _have_cxxabi)

    # Global, because platform/ModuleLoader.cpp builds the runtime's own tag out of the
    # macros the compiler defines for it, and a module compiled by rn_webos_add_module below
    # has to be given exactly the same ones. One set of definitions for both sides of a
    # comparison is the only way the comparison means anything.
    add_compile_definitions(
            "RN_MODULE_ABI_REACT_NATIVE=\"${_tag}\""
            "RN_WEBOS_HAVE_GLIBCXX=\"${_have_glibcxx}\""
            "RN_WEBOS_HAVE_CXXABI=\"${_have_cxxabi}\"")
    # The same two ceilings as CMake variables, because cmake/Runtime.cmake writes them into
    # the staged runtime's abi.json - what scripts/package-webos.js compares a module's
    # floors against before there is an ipk. A preprocessor definition is only readable by
    # something being compiled, and the packager is not.
    set(RN_WEBOS_HAVE_GLIBCXX "${_have_glibcxx}" CACHE INTERNAL "Newest GLIBCXX_ this build ships")
    set(RN_WEBOS_HAVE_CXXABI "${_have_cxxabi}" CACHE INTERNAL "Newest CXXABI_ this build ships")
    message(STATUS "Module ABI: ${_tag}, ships GLIBCXX_${_have_glibcxx} CXXABI_${_have_cxxabi}")
endfunction()

# The highest PREFIX<dotted version> string in a binary.
function(_rn_webos_newest_version FILE PREFIX OUT)
    file(STRINGS "${FILE}" _all REGEX "^${PREFIX}[0-9]+(\\.[0-9]+)*$")
    set(_best "0")
    foreach (_tag IN LISTS _all)
        string(REPLACE "${PREFIX}" "" _version "${_tag}")
        if (_version VERSION_GREATER _best)
            set(_best "${_version}")
        endif ()
    endforeach ()
    if (_best STREQUAL "0")
        message(FATAL_ERROR "No ${PREFIX} version tags in ${FILE}")
    endif ()
    set(${OUT} "${_best}" PARENT_SCOPE)
endfunction()

# Where React Native's ReactCommon is, from wherever this file happens to have been included.
#
# THE POINT OF THIS IS THAT IT WORKS OUT OF TREE. Inside the repository cmake/react-native.cmake
# has already settled it and REACT_COMMON_DIR is simply believed. Outside, there is no such
# file: the author has an npm install and a toolchain, this .cmake comes out of the installed
# package, and React Native is a sibling of it in the same node_modules. That is a relationship
# the package can work out for itself, and asking the author to state it - a second copy of a
# path npm already decided - is a thing to be wrong about on the day the package moves under a
# scope, or does not.
#
# So: RN_DIR or NODE_MODULES if either was given, otherwise walk up from this file looking for
# a node_modules with react-native in it. Both layouts are covered by the two patterns, since
# a scoped install puts the package one directory deeper than an unscoped one and the walk
# passes through node_modules either way.
function(_rn_webos_react_common OUT)
    if (DEFINED REACT_COMMON_DIR AND EXISTS "${REACT_COMMON_DIR}/jsi/jsi/jsi.h")
        set(${OUT} "${REACT_COMMON_DIR}" PARENT_SCOPE)
        return()
    endif ()

    set(_candidates "")
    if (DEFINED RN_DIR)
        list(APPEND _candidates "${RN_DIR}/ReactCommon")
    endif ()
    if (DEFINED NODE_MODULES)
        list(APPEND _candidates "${NODE_MODULES}/react-native/ReactCommon")
    endif ()
    set(_dir "${RN_WEBOS_MODULE_CMAKE_DIR}")
    foreach (_step RANGE 6)
        list(APPEND _candidates
                "${_dir}/node_modules/react-native/ReactCommon"
                "${_dir}/react-native/ReactCommon")
        get_filename_component(_dir "${_dir}" DIRECTORY)
    endforeach ()

    foreach (_candidate IN LISTS _candidates)
        # jsi.h rather than the directory, because an empty or half-installed node_modules is
        # a real state and finding it would be worse than not finding anything: the failure
        # would be a missing header in the middle of a compile rather than this message.
        if (EXISTS "${_candidate}/jsi/jsi/jsi.h")
            get_filename_component(_candidate "${_candidate}" REALPATH)
            set(${OUT} "${_candidate}" PARENT_SCOPE)
            return()
        endif ()
    endforeach ()

    message(FATAL_ERROR
            "rn_webos_add_module: no react-native beside ${RN_WEBOS_MODULE_CMAKE_DIR}. Run npm "
            "install in the app, or pass -DNODE_MODULES=<app>/node_modules.")
endfunction()

# libjsi.so, which is the ONE React Native library a module links rather than resolving out of
# the executable - see the note on the function below for why it is the exception.
#
# Only consulted when the project has not already provided a `jsi` target: in this repository
# React Native's own build defines one, and an app's build file may import it by hand. Outside
# both, it is in the staged runtime this package ships, and there is no reason an author should
# have to write out that path.
function(_rn_webos_import_jsi)
    if (TARGET jsi)
        return()
    endif ()
    # Any of the staged runtimes will do. They differ in the Qt ABI they were built for and in
    # what they carry, and libjsi.so names no Qt type in any of them.
    file(GLOB _found "${RN_WEBOS_MODULE_CMAKE_DIR}/../runtime*/lib/libjsi.so")
    if (NOT _found)
        message(FATAL_ERROR
                "rn_webos_add_module: no libjsi.so in ${RN_WEBOS_MODULE_CMAKE_DIR}/../runtime*/lib. "
                "Add an IMPORTED target named jsi pointing at the one this app ships.")
    endif ()
    list(GET _found 0 _libjsi)
    add_library(jsi SHARED IMPORTED)
    set_target_properties(jsi PROPERTIES IMPORTED_LOCATION "${_libjsi}")
endfunction()

# A native module: one shared object plus the sidecar .json beside it.
#
#   rn_webos_add_module(NAME hello SOURCES hello.cpp OUT_DIR <where>)
#
# The .so and the .json land together in OUT_DIR, which is what an app stages at
# <appdir>/lib/modules/ and what `rn-host --modules` is pointed at.
#
# It is ONE CALL, and the include path is the reason that is worth saying. React Native's
# headers are laid out as one include root per component - TurboModule.h under
# react/nativemodule/core, CallInvoker.h under callinvoker, jsi.h under jsi, and the
# react/bridging headers the first of those pulls in rooted at ReactCommon itself - and an
# author who has to name those four has to know a directory layout that is not theirs and
# that upstream is free to change. So this names them, off the app's own node_modules; see
# _rn_webos_react_common below for how that is found from outside this tree.
#
# WHAT A MODULE LINKS, and what it must not. It links jsi, because that is the one part of
# ReactCommon that is a SHARED library - Hermes links it too, and two copies of jsi in one
# process is an ODR violation with a SIGBUS at the end (app/CMakeLists.txt says so where it
# packages it). Everything else it needs from React Native - TurboModule's constructor above
# all - is resolved from the EXECUTABLE at dlopen time, which is why rn-app and rn-host are
# linked with --export-dynamic. React Native's TurboModule core is an OBJECT library, so its
# out-of-line code is inside rn-app and nowhere else; without --export-dynamic those symbols
# are in the executable's symbol table and not in its DYNAMIC one, and a module that
# subclasses TurboModule fails to load with an undefined reference to a function that is
# demonstrably present in the binary it is loading into.
#
# It also does NOT link the ReactCommon object libraries. Linking them would give the module
# its own copy of React Native's statics - a second ReactNativeFeatureFlags, a second
# TurboModuleBinding - which is the same ODR hazard by another route.
function(rn_webos_add_module)
    cmake_parse_arguments(M "" "NAME;OUT_DIR;QREAL;WRONG_REACT_NATIVE" "SOURCES;LIBS;DEFINES" ${ARGN})
    if (NOT M_NAME OR NOT M_SOURCES)
        message(FATAL_ERROR "rn_webos_add_module: NAME and SOURCES are required")
    endif ()
    if (NOT M_OUT_DIR)
        set(M_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/modules")
    endif ()

    set(_target "rn-module-${M_NAME}")
    add_library(${_target} MODULE ${M_SOURCES})
    set_target_properties(${_target} PROPERTIES
            OUTPUT_NAME "${M_NAME}"
            PREFIX ""
            LIBRARY_OUTPUT_DIRECTORY "${M_OUT_DIR}"
            # $ORIGIN/.. is <appdir>/lib, where libjsi.so and the shipped libstdc++ are.
            # The executable's own RPATH does not extend to a library it dlopens.
            SKIP_BUILD_RPATH TRUE
            BUILD_WITH_INSTALL_RPATH TRUE
            INSTALL_RPATH "$ORIGIN/..")
    # This package's public headers, and React Native's own four roots beside them. The four
    # are what <react-native-webos/Module.h> resolves against, and they are added here rather
    # than left to the caller for the reason in the note above this function.
    _rn_webos_react_common(_react_common)
    target_include_directories(${_target} PRIVATE
            "${RN_WEBOS_MODULE_CMAKE_DIR}/../include"
            "${_react_common}/react/nativemodule/core"
            "${_react_common}/callinvoker"
            "${_react_common}/jsi"
            "${_react_common}")
    _rn_webos_import_jsi()
    target_link_libraries(${_target} PRIVATE jsi ${M_LIBS})
    if (M_DEFINES)
        target_compile_definitions(${_target} PRIVATE ${M_DEFINES})
    endif ()
    # NOTHING CHECKS THIS LINK, and that is worth knowing rather than working around. A
    # module's remaining undefined symbols are meant to be satisfied by the EXECUTABLE at
    # dlopen time, so -Wl,--no-undefined cannot be used here: it would refuse the one thing
    # this design depends on. A typo in a React Native name therefore survives the build and
    # surfaces as a dlopen failure, which the loader reports through PmLog with the mangled
    # name in it - `nm -D --undefined-only <module>.so | c++filt` is how to read it, and a
    # symbol that is not obviously React Native's is a mistake rather than a missing export.

    # The sidecar, written after the .so exists because half of what goes in it is read out
    # of the finished file. See cmake/WriteModuleSidecar.cmake for the whole of why the
    # facts about the compile are obtained by running the compiler rather than by writing
    # them down here.
    add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}"
            "-DCXX=${CMAKE_CXX_COMPILER}"
            "-DCXX_STD=${CMAKE_CXX_STANDARD}"
            "-DHEADER_DIR=${RN_WEBOS_MODULE_CMAKE_DIR}/../include"
            "-DMODULE_NAME=${M_NAME}"
            "-DQREAL=${M_QREAL}"
            "-DSO=$<TARGET_FILE:${_target}>"
            "-DOUT=${M_OUT_DIR}/${M_NAME}.json"
            "-DFORCE_REACT_NATIVE=${M_WRONG_REACT_NATIVE}"
            -P "${RN_WEBOS_MODULE_CMAKE_DIR}/WriteModuleSidecar.cmake"
            COMMENT "Describing ${M_NAME}.so in ${M_NAME}.json"
            VERBATIM)
endfunction()

# What an executable must export so that a module dlopened into it can link.
#
# THIS IS THE PART THAT IS EASY TO GET WRONG, and it is not obvious from the outside.
# libjsi.so is shared, so a module resolves jsi::Runtime, jsi::String and the rest against
# it in the ordinary way. Everything ELSE of React Native's is built as CMake OBJECT
# libraries - cmake/platform.cmake's RN_WEBOS_LIBS says so, and says why an INTERFACE target
# would not work - which means their out-of-line code is linked directly into rn-app and
# exists in no shared library at all. The one a module cannot do without is
# TurboModule::TurboModule(std::string, std::shared_ptr<CallInvoker>): every module has a
# class derived from TurboModule, and every such class calls that constructor.
#
# An executable's ordinary symbol table is not consulted by the dynamic loader. Without
# this, dlopen fails with an undefined reference to a function that `nm rn-app` will happily
# show you is present - which reads like a broken module rather than like a link option
# nobody set. --export-dynamic puts the executable's defined symbols into .dynsym, where the
# loader looks, and the executable is first in the global lookup scope, so a module binds to
# rn-app's copy rather than making its own.
#
# It is also what keeps ONE copy of the weak symbols. TurboModule has no key function, so
# its vtable and typeinfo are emitted weakly wherever they are needed - in the module as
# well as in the executable. With the executable exporting them, the module's copies are
# preempted at load and there is one type identity; without it there would be two, and
# dynamic_cast between them would silently fail.
#
# The cost is measured, not assumed: see the note in app/CMakeLists.txt where it is applied.
function(rn_webos_export_dynamic TARGET)
    # A LIST, not --export-dynamic: the difference is 1.5 MB of string table in every app.
    # cmake/module-exports.map says what is in it and what it costs to be wrong.
    set(map "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/module-exports.map")
    target_link_options(${TARGET} PRIVATE "LINKER:--dynamic-list=${map}")
    set_property(TARGET ${TARGET} APPEND PROPERTY LINK_DEPENDS "${map}")
endfunction()
