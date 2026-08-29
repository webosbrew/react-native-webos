cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0057 NEW)   # if(... IN_LIST ...), which script mode does not enable by default

# Run by the rn-*-sealed-check target: fails the build if the two ABI halves define any
# symbol in common. See cmake/seal.cmake for what that would mean.
function(_defined_symbols OBJECT OUT_VAR)
    execute_process(COMMAND "${NM}" --defined-only --extern-only "${OBJECT}"
            OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
    if (NOT _rc EQUAL 0)
        message(FATAL_ERROR "nm failed on ${OBJECT}")
    endif ()
    string(REPLACE "\n" ";" _lines "${_out}")
    set(_syms "")
    foreach (_line IN LISTS _lines)
        if (_line MATCHES "^[0-9a-fA-F]* [A-Za-z] (.+)$")
            list(APPEND _syms "${CMAKE_MATCH_1}")
        endif ()
    endforeach ()
    set(${OUT_VAR} "${_syms}" PARENT_SCOPE)
endfunction()

_defined_symbols("${FIRST}" _first)
_defined_symbols("${SECOND}" _second)

set(_common "")
foreach (_symbol IN LISTS _first)
    if (_symbol IN_LIST _second)
        list(APPEND _common "${_symbol}")
    endif ()
endforeach ()

if (_common)
    list(LENGTH _common _n)
    string(REPLACE ";" "\n  " _pretty "${_common}")
    message(FATAL_ERROR
            "The two ABI halves both define ${_n} symbol(s):\n  ${_pretty}\n"
            "The linker would keep one body and use it for both, so one half would read "
            "the other's field offsets. Either the sealing pass missed them - check that "
            "the half compiles with -fvisibility=hidden - or something new is deliberately "
            "exported, in which case it must be ABI-neutral and defined once, outside both "
            "halves. See cmake/seal.cmake.")
endif ()

list(LENGTH _first _n_first)
list(LENGTH _second _n_second)
message(STATUS
        "Sealed halves share no defined symbol (${_n_first} and ${_n_second} exported)")
