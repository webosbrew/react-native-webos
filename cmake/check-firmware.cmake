# Make webosbrew-ipk-verify's findings a build failure.
#
# The tool reports and always exits 0 - there is no --strict and no exit-code contract - so
# a target that just runs it is a check that cannot fail. That is not hypothetical: reading
# rnComponent with QJsonValue::toString() left the app dead on every television in range,
# the tool said so plainly
#
#     * Symbol _ZNK10QJsonValue8toStringEv is undefined (bound lazily)
#
# and `cmake --build build --target rn-example-verify` exited 0 anyway. CI caught this class
# of thing only because its own step greps for "All OK" by hand; the CMake target did not.
#
# "Bound lazily" is not a mitigation for an ordinary build. It means the loader will not
# resolve the symbol until something calls it, so the process starts and dies later, or
# dies immediately with nothing on stdout - which on a set where stdout goes nowhere is the
# worst failure of the three. A compat binary is the one case where a lazily-bound missing
# symbol is expected, and that case does not come through here: it goes to
# scripts/check-compat.py, which allows exactly the symbols the DORMANT sealed half
# references and the live one does not - computed from the halves rather than matched
# against a name pattern, so it cannot quietly admit anything else.
execute_process(
        COMMAND webosbrew-ipk-verify -S -d ${EXTRA_ARGS} "${IPK}"
        OUTPUT_VARIABLE _out ERROR_VARIABLE _err RESULT_VARIABLE _status)
message("${_out}${_err}")
if (NOT _status EQUAL 0)
    message(FATAL_ERROR "webosbrew-ipk-verify could not run (exit ${_status}).")
endif ()
# The tool prints "All OK" only when it examined the package and found nothing. Its absence
# is a finding OR a run that examined nothing, and both have to fail here - a gate that
# passes when it could not do its job is the failure mode this file exists to prevent.
if (NOT _out MATCHES "All OK")
    message(FATAL_ERROR
            "Firmware symbol check failed for ${IPK}.\n"
            "Every symbol above is one the television does not export. Lazily bound means "
            "the app starts and dies when that code is reached, not that it is safe.")
endif ()
