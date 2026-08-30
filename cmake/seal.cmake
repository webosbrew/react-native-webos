# Sealing one ABI half of a compat binary.
#
# A compat build compiles the Qt-facing layer twice, against two Qt ABIs that disagree
# about the size of QRectF. Both copies then have to live in one executable, and by default
# they cannot: they define the same symbols. Two kinds, and both are fatal in a different
# way.
#
#   Strong definitions - WebOSView::updateOutline and every other non-inline member - are
#   a plain multiple-definition error. Loud, at least.
#
#   Weak COMDAT definitions - the implicit destructors, the inline accessors, anything the
#   compiler chose not to inline - are NOT an error. The linker keeps one body and throws
#   the other away, and the half whose body was discarded then runs the other half's field
#   offsets against its own objects. Measured on this tree, that is ~WebOSView,
#   ~WebOSTextView, ~WebOSScrollView, ~WebOSImageNode and WebOSScrollView::contentParent().
#   Nothing warns. The screen is just wrong somewhere.
#
# So each half is sealed: everything it defines becomes local to it, and only its entry
# point stays visible. Two steps, and the first is not optional -
#
#   ld -r --force-group-allocation    dissolves the COMDAT section groups. Without it the
#                                     linker still merges by group signature, decides one
#                                     half's group is redundant, discards it, and then
#                                     fails on references into the section it just dropped.
#                                     Visibility is not consulted at that point, which is
#                                     why -fvisibility=hidden alone does not do this.
#   objcopy --keep-global-symbol      makes every symbol local EXCEPT the entry point.
#                                     Not --localize-hidden, which sounds right and is not:
#                                     it skips STB_GNU_UNIQUE bindings by design, and it
#                                     cannot touch symbols something declared with explicit
#                                     default visibility - which is every Qt class
#                                     (Q_CORE_EXPORT) and every jsi template (JSI_EXPORT).
#                                     Naming what survives, rather than what does not, is
#                                     the only form of this that cannot quietly miss one.
#
# What is NOT sealed is anything the half only references: undefined symbols are untouched,
# so React Native, Hermes and libc are still the single shared copies the executable links
# once. Only what a half DEFINES is duplicated, which is ~260 KB of it.
function(rn_webos_seal_half OUT_VAR NAME ABI LAYER ENTRY)
    # main.cpp is Qt-facing too - it builds the QGuiApplication and the QQuickWindow - so
    # it is compiled per ABI along with everything else, under the entry point name this
    # half answers to.
    add_library(${NAME}-entry OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")
    target_link_libraries(${NAME}-entry PRIVATE ${ABI} ${LAYER} react_webos_platform
            ${RN_WEBOS_LIBS} jsi folly_runtime glog)
    target_compile_definitions(${NAME}-entry PRIVATE RN_WEBOS_ENTRY=${ENTRY})
    target_compile_options(${NAME}-entry PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden
            # GCC gives a static local in an inline function or template STB_GNU_UNIQUE
            # binding, which guarantees one instance process-wide - and which objcopy will
            # not localise, because localising it is precisely what the binding forbids.
            # The guarantee is the wrong one here: each half needs its own. Without this
            # the sealing pass silently leaves a few hundred symbols global and the link
            # fails on every one of them.
            -fno-gnu-unique)
    target_compile_reactnative_options(${NAME}-entry PRIVATE)
    target_compile_options(${NAME}-entry PRIVATE "SHELL:-Wno-error" "SHELL:-Wdeprecated-declarations")

    set(_merged "${CMAKE_CURRENT_BINARY_DIR}/${NAME}.merged.o")
    set(_sealed "${CMAKE_CURRENT_BINARY_DIR}/${NAME}.sealed.o")
    add_custom_command(OUTPUT "${_sealed}"
            COMMAND "${CMAKE_LINKER}" -r --force-group-allocation
                    $<TARGET_OBJECTS:${LAYER}> $<TARGET_OBJECTS:${NAME}-entry>
                    -o "${_merged}"
            COMMAND "${CMAKE_OBJCOPY}" --keep-global-symbol=${ENTRY}
                    "${_merged}" "${_sealed}"
            # The object files themselves, not just the targets that produce them: naming an
            # object library in DEPENDS orders the command after it but does not make the
            # sealed output depend on its contents, so editing a source would leave a stale
            # seal linked into the binary.
            DEPENDS ${LAYER} ${NAME}-entry
                    $<TARGET_OBJECTS:${LAYER}> $<TARGET_OBJECTS:${NAME}-entry>
            COMMENT "Sealing ${NAME} (${ENTRY})"
            COMMAND_EXPAND_LISTS
            VERBATIM)
    add_custom_target(${NAME} DEPENDS "${_sealed}")
    set(${OUT_VAR} "${_sealed}" PARENT_SCOPE)
endfunction()

# The gate. Two sealed halves must share no defined symbol at all - if they do, the linker
# is about to choose one body for both, which is the silent failure this whole arrangement
# exists to prevent. Checked rather than trusted, because the set of symbols the compiler
# emits out of line is a mood: -Os, or a newer GCC, brings Qt's own inlines back into it.
function(rn_webos_check_sealed TARGET FIRST SECOND)
    add_custom_target(${TARGET}
            COMMAND "${CMAKE_COMMAND}"
                    -DNM=${CMAKE_NM} -DFIRST=${FIRST} -DSECOND=${SECOND}
                    -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/check-sealed.cmake"
            DEPENDS "${FIRST}" "${SECOND}"
            COMMENT "Checking the two ABI halves share no defined symbol"
            VERBATIM)
endfunction()
