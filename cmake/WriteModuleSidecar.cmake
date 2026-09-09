# The sidecar .json that describes a native module, written from the module itself.
#
# THE SIDECAR IS THE ONLY CHECK THAT CAN REFUSE CLEANLY. dlopen runs a module's static
# constructors before it returns, so by the time the runtime can call rn_module_abi() the
# incompatible code has already run - see platform/ModuleLoader.h. Everything here therefore
# has to be right without the module having executed anything.
#
# NOTHING BELOW IS WRITTEN DOWN TWICE. The facts about the compile - RTTI, exceptions, the
# libstdc++ dual ABI, the architecture and float ABI, the C++ dialect, the compiler and the
# standard library - are obtained by RUNNING THE MODULE'S OWN COMPILER over
# include/react-native-webos/ModuleAbi.h and reading what its macros expand to. That is the
# same header, the same compiler and the same flags that produced the .so, so the sidecar
# cannot disagree with the library it describes except by somebody swapping one of them
# afterwards - which is exactly the case the loader's second check exists for.
#
# The floors are the other half, and they are NOT knowable at compile time: which GLIBCXX_
# and CXXABI_ symbol versions a module needs is decided by the LINK, not by the compile, and
# is readable only from the finished object. So they are read out of the .so's string table
# here, after it exists. ModuleAbi.h's defaults leave them unstated for exactly this reason.
#
# Run as `cmake -P`, from rn_webos_add_module's POST_BUILD step - and with RUNTIME_ABI=ON
# from cmake/Runtime.cmake, which describes the RUNTIME in the same vocabulary.
#
# TWO SHAPES, ONE WRITER. A sidecar says what a MODULE needs; abi.json says what the RUNTIME
# is and what it OFFERS - the same exact-match fields, and the ceilings `haveGlibcxx` and
# `haveCxxabi` where a module states floors. Both are written here because they exist to be
# read against each other: scripts/package-webos.js compares them before an ipk exists, on
# the machine whose terminal is not /dev/null. One writer for both halves, for the reason
# platform/ModuleLoader.cpp has one comparator for all three of its comparisons.

if (RUNTIME_ABI)
    set(_needed CXX HEADER_DIR HAVE_GLIBCXX HAVE_CXXABI QREAL_WIDTH OUT)
    # Only names the temporary probe file below; a runtime has no module name.
    set(MODULE_NAME "runtime")
else ()
    set(_needed CXX HEADER_DIR MODULE_NAME SO OUT)
endif ()
foreach (_required IN LISTS _needed)
    if (NOT DEFINED ${_required})
        message(FATAL_ERROR "WriteModuleSidecar.cmake: -D${_required}= is required")
    endif ()
endforeach ()

# The probe. Every line is `key=<macro>`, and -E replaces each macro with what the compiler
# thinks it is. -P suppresses the linemarkers that would otherwise be interleaved with them.
set(_probe "${CMAKE_CURRENT_BINARY_DIR}/rn-module-abi-probe-${MODULE_NAME}.cpp")
file(WRITE "${_probe}" "#include <react-native-webos/ModuleAbi.h>
rtti=RN_MODULE_ABI_HAS_RTTI
exceptions=RN_MODULE_ABI_HAS_EXCEPTIONS
cxx11string=RN_MODULE_ABI_HAS_CXX11_STRING
debugcontainers=RN_MODULE_ABI_HAS_DEBUG_CONTAINERS
revision=RN_MODULE_ABI_REVISION
qreal=RN_MODULE_ABI_QREAL
cxxStd=__cplusplus
target=RN_MODULE_ABI_TARGET
compiler=RN_MODULE_ABI_COMPILER
stdlib=RN_MODULE_ABI_STDLIB
reactNative=RN_MODULE_ABI_REACT_NATIVE
")

set(_flags -E -P -x c++ "-I${HEADER_DIR}")
if (DEFINED CXX_STD AND NOT CXX_STD STREQUAL "")
    list(APPEND _flags "-std=gnu++${CXX_STD}")
else ()
    list(APPEND _flags "-std=gnu++20")
endif ()
if (DEFINED QREAL AND NOT QREAL STREQUAL "")
    list(APPEND _flags "-DRN_MODULE_ABI_QREAL=${QREAL}")
endif ()
# Nothing else of the module's compile line is passed, and nothing needs to be: the probe
# includes only ModuleAbi.h, whose answers depend on the TOOLCHAIN and the standard, not on
# anything a module defines for itself. RN_MODULE_ABI_REACT_NATIVE included - the module's
# .so is compiled with the -D that cmake/NativeModule.cmake puts on everything, and the
# header's fallback is checked against that same value at configure time, so the two cannot
# differ. That check is what makes it safe to let the fallback answer here.

execute_process(COMMAND "${CXX}" ${_flags} "${_probe}"
        OUTPUT_VARIABLE _expanded ERROR_VARIABLE _errors RESULT_VARIABLE _status)
if (NOT _status EQUAL 0)
    message(FATAL_ERROR "Could not preprocess ${_probe} with ${CXX}:\n${_errors}")
endif ()
file(REMOVE "${_probe}")

# `"GNU " "14.2.0"` is two adjacent string literals, which C++ concatenates and this has to
# as well. Then the surrounding quotes come off, because these are going into JSON where
# they will be quoted again.
function(_rn_value TEXT OUT)
    string(REGEX REPLACE "\"[ \t]*\"" "" TEXT "${TEXT}")
    string(REGEX REPLACE "^[ \t]*\"" "" TEXT "${TEXT}")
    string(REGEX REPLACE "\"[ \t]*$" "" TEXT "${TEXT}")
    string(STRIP "${TEXT}" TEXT)
    set(${OUT} "${TEXT}" PARENT_SCOPE)
endfunction()

string(REPLACE "\n" ";" _lines "${_expanded}")
foreach (_line IN LISTS _lines)
    if (_line MATCHES "^([A-Za-z0-9_]+)=(.*)$")
        _rn_value("${CMAKE_MATCH_2}" _value)
        set(_probe_${CMAKE_MATCH_1} "${_value}")
    endif ()
endforeach ()

# __cplusplus expands to 202002L, and JSON has no integer suffixes.
string(REGEX REPLACE "[LlUu]+$" "" _probe_cxxStd "${_probe_cxxStd}")

math(EXPR _abi_flags
        "(${_probe_rtti} * 1) + (${_probe_exceptions} * 2) + (${_probe_cxx11string} * 4) + (${_probe_debugcontainers} * 8)")

# The floors, read off the finished library. A module DEFINES no symbol versions of its own -
# it only requires them - so the newest tag of each family present in its string table is
# precisely what it needs. file(STRINGS) rather than readelf, so that this needs no binutils
# on the path and behaves the same for the cross and the host toolchain.
function(_rn_needed FILE PREFIX OUT)
    file(STRINGS "${FILE}" _all REGEX "^${PREFIX}[0-9]+(\\.[0-9]+)*$")
    set(_best "")
    foreach (_tag IN LISTS _all)
        string(REGEX REPLACE "^${PREFIX}" "" _version "${_tag}")
        if (_best STREQUAL "" OR _version VERSION_GREATER _best)
            set(_best "${_version}")
        endif ()
    endforeach ()
    set(${OUT} "${_best}" PARENT_SCOPE)
endfunction()

# The runtime's half. Everything above the floors is identical - the same probe, the same
# compiler, the same header - because "what ABI is this" is one question and the two answers
# have to be comparable field for field. What differs is the direction: a runtime states the
# NEWEST symbol versions it ships, which is the ceiling on what a module may ask for, and
# they are read off the libstdc++ it ships rather than off the module (cmake/NativeModule.cmake
# does that reading and hands them here). qrealWidth is `null` for a compat runtime carrying
# both Qt ABIs: which half is in force is not decided until app/compat.cpp has asked the
# television, so a package-time comparison against it would be a guess.
if (RUNTIME_ABI)
    if (QREAL_WIDTH STREQUAL "any")
        set(_qreal "null")
    else ()
        set(_qreal "${QREAL_WIDTH}")
    endif ()
    file(WRITE "${OUT}" "{
  \"revision\": ${_probe_revision},
  \"abiFlags\": ${_abi_flags},
  \"qrealWidth\": ${_qreal},
  \"reactNative\": \"${_probe_reactNative}\",
  \"target\": \"${_probe_target}\",
  \"cxxStd\": ${_probe_cxxStd},
  \"haveGlibcxx\": \"${HAVE_GLIBCXX}\",
  \"haveCxxabi\": \"${HAVE_CXXABI}\",
  \"compiler\": \"${_probe_compiler}\",
  \"stdlib\": \"${_probe_stdlib}\"
}
")
    return ()
endif ()

_rn_needed("${SO}" "GLIBCXX_" _min_glibcxx)
_rn_needed("${SO}" "CXXABI_" _min_cxxabi)
# GLIBC_ and not GLIBCXX_: the regex above anchors on a digit after the underscore, which
# the C++ tags do not have there.
_rn_needed("${SO}" "GLIBC_" _min_glibc)

# A sidecar that deliberately describes the library as something it is not. There is exactly
# one caller - the refusal instrument in probes/CMakeLists.txt - and it exists because a
# refusal path that has never been taken is a refusal path that does not work.
if (DEFINED FORCE_REACT_NATIVE AND NOT FORCE_REACT_NATIVE STREQUAL "")
    set(_probe_reactNative "${FORCE_REACT_NATIVE}")
endif ()

file(WRITE "${OUT}" "{
  \"name\": \"${MODULE_NAME}\",
  \"revision\": ${_probe_revision},
  \"abiFlags\": ${_abi_flags},
  \"qrealWidth\": ${_probe_qreal},
  \"reactNative\": \"${_probe_reactNative}\",
  \"target\": \"${_probe_target}\",
  \"cxxStd\": ${_probe_cxxStd},
  \"minGlibcxx\": \"${_min_glibcxx}\",
  \"minCxxabi\": \"${_min_cxxabi}\",
  \"minGlibc\": \"${_min_glibc}\",
  \"compiler\": \"${_probe_compiler}\",
  \"stdlib\": \"${_probe_stdlib}\"
}
")
