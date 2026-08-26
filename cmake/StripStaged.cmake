# Strip the binaries in a staging directory, just before they are packaged.
#
# Run as a build step rather than by linking with -s, so that build/ keeps the unstripped
# originals: every crash on the television is diagnosed by feeding the pc and lr from the
# crash handler to addr2line, and that needs symbols and debug info which must not be in
# the ipk. The shipped and the debuggable are the same binary, stripped on the way out.
#
# Called with -DSTRIP=<strip> -DSTAGE=<dir> -DMAIN=<executable name>. The libraries are
# globbed rather than listed because their basenames are not known until build time - a
# bundled lib arrives through $<TARGET_FILE:...> - while the executable is named, because
# nothing distinguishes it from the data files beside it.
if (NOT STRIP OR NOT STAGE OR NOT MAIN)
    message(FATAL_ERROR "StripStaged.cmake needs -DSTRIP=, -DSTAGE= and -DMAIN=")
endif ()

file(GLOB _staged "${STAGE}/lib/*.so*")
list(APPEND _staged "${STAGE}/${MAIN}")

foreach (_f IN LISTS _staged)
    file(SIZE "${_f}" _before)
    execute_process(COMMAND "${STRIP}" --strip-all "${_f}" RESULT_VARIABLE _rc)
    if (NOT _rc EQUAL 0)
        message(FATAL_ERROR "Could not strip ${_f}")
    endif ()
    file(SIZE "${_f}" _after)
    get_filename_component(_name "${_f}" NAME)
    message(STATUS "stripped ${_name}: ${_before} -> ${_after}")
endforeach ()
