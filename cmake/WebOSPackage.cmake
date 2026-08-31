# webos_add_ipk(TARGET <exe-target>
#               APPID <com.example.app>
#               TITLE <"Human Readable">
#               [VERSION <1.0.0>]
#               [ICON <path/to/icon.png>]   defaults to assets/icons/<target minus media->.png
#               [COLOR <#rrggbb>]           written to both appinfo iconColor and bgColor.
#                                           iconColor fills behind the icon - without it the
#                                           launcher default shows through the icon's
#                                           transparent corners - and bgColor is the tile
#                                           background. One value for both, matching the
#                                           icon, so the tile reads as a single block.
#               [WEBOS_VERSIONS <">=5">]    webOS releases this variant targets
#               [BUNDLE_LIBS <lib> ...]     shared objects to ship in lib/
#               [MEDIA <file> ...]          data files staged next to the binary
#               )
#
# Adds three targets:
#   <exe-target>-ipk      stage + ares-package  ->  ${CMAKE_BINARY_DIR}/dist/<appid>_<ver>_<arch>.ipk
#   <exe-target>-install  ares-install of the above (honours $ENV{ARES_DEVICE})
#   <exe-target>-verify   webosbrew-ipk-verify against firmware symbol dumps
#
# Deliberately built out of `cmake -E` commands rather than CPack: the packaging step
# should be as readable as what it packages. Ported from the webosbrew samples repository.

set(WEBOS_PACKAGE_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(webos_add_ipk)
    cmake_parse_arguments(IPK ""
            "TARGET;APPID;TITLE;VERSION;ICON;COLOR;WEBOS_VERSIONS;ASSETS;LIFECYCLE_VERSION"
            "BUNDLE_LIBS;MEDIA;COMPAT_HALVES" ${ARGN})

    if (NOT IPK_TARGET OR NOT IPK_APPID OR NOT IPK_TITLE)
        message(FATAL_ERROR "webos_add_ipk: TARGET, APPID and TITLE are required")
    endif ()
    if (NOT IPK_VERSION)
        set(IPK_VERSION "1.0.0")
    endif ()
    # Icons are white artwork on transparency, named after the target; the colour behind
    # them comes from COLOR below, which webOS paints itself.
    if (NOT IPK_ICON)
        set(IPK_ICON "${CMAKE_SOURCE_DIR}/assets/icon.png")
    endif ()
    if (NOT EXISTS "${IPK_ICON}")
        message(FATAL_ERROR "No icon at ${IPK_ICON}")
    endif ()
    if (NOT IPK_COLOR)
        set(IPK_COLOR "#1f6feb")
    endif ()
    # webOS' native lifecycle interface. Version 2 lets SAM pause an app and bring it back
    # rather than killing and relaunching it, which for React Native is the difference
    # between resuming and re-evaluating the whole bundle. Version 1 exists because some
    # apps need it - the platform reads whichever is declared and adapts.
    if (NOT IPK_LIFECYCLE_VERSION)
        set(IPK_LIFECYCLE_VERSION 2)
    endif ()

    set(_stage "${CMAKE_CURRENT_BINARY_DIR}/staging-${IPK_TARGET}")
    set(_dist "${CMAKE_BINARY_DIR}/dist")
    set(IPK_MAIN "$<TARGET_FILE_NAME:${IPK_TARGET}>")

    # appinfo.json is generated so the app id and title live in exactly one place: the
    # sample's CMakeLists, next to the compile definitions that select the webOS variant.
    configure_file("${WEBOS_PACKAGE_MODULE_DIR}/appinfo.json.in"
            "${CMAKE_CURRENT_BINARY_DIR}/${IPK_TARGET}-appinfo.json.gen" @ONLY)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${IPK_TARGET}-appinfo.json"
            INPUT "${CMAKE_CURRENT_BINARY_DIR}/${IPK_TARGET}-appinfo.json.gen")

    set(_stage_cmds
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_stage}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_stage}" "${_stage}/lib" "${_dist}"
            COMMAND "${CMAKE_COMMAND}" -E copy
            "${CMAKE_CURRENT_BINARY_DIR}/${IPK_TARGET}-appinfo.json" "${_stage}/appinfo.json"
            COMMAND "${CMAKE_COMMAND}" -E copy "${IPK_ICON}" "${_stage}/icon.png"
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${IPK_TARGET}>" "${_stage}/")

    # `cmake -E copy` dereferences symlinks, which matters: ipk archives cannot carry them,
    # so every bundled lib has to be staged as a real file under its SONAME.
    # Copied into lib/ rather than to a named destination, so that a generator expression
    # like $<TARGET_FILE:jsi> works here: the basename is only known at build time.
    foreach (_lib IN LISTS IPK_BUNDLE_LIBS)
        list(APPEND _stage_cmds
                COMMAND "${CMAKE_COMMAND}" -E copy "${_lib}" "${_stage}/lib/")
    endforeach ()

    # `react-native bundle --assets-dest` writes a directory tree, and the paths inside the
    # bundle are relative to it, so it has to land in the application directory with its
    # shape intact rather than be flattened alongside the binary.
    if (IPK_ASSETS)
        list(APPEND _stage_cmds
                COMMAND "${CMAKE_COMMAND}" -E copy_directory "${IPK_ASSETS}" "${_stage}/")
    endif ()

    # A .hbc and the .js it was compiled from are the same program, and the application
    # reads the .hbc whenever it is there - so packaging both ships the bundle twice, and
    # the copy that is never read is not the small one. The .js stays when no bytecode was
    # produced, which is the no-hermesc fallback rather than a choice.
    foreach (_media IN LISTS IPK_MEDIA)
        if (_media MATCHES "\\.hbc$")
            get_filename_component(_hbc_name "${_media}" NAME)
            string(REGEX REPLACE "\\.hbc$" ".js" _shadowed "${_hbc_name}")
            foreach (_other IN LISTS IPK_MEDIA)
                get_filename_component(_other_name "${_other}" NAME)
                if (_other_name STREQUAL _shadowed)
                    list(REMOVE_ITEM IPK_MEDIA "${_other}")
                    message(STATUS
                            "${IPK_APPID}: packaging ${_hbc_name}, not ${_other_name}")
                endif ()
            endforeach ()
        endif ()
    endforeach ()

    if (IPK_MEDIA)
        list(APPEND _stage_cmds
                COMMAND "${CMAKE_COMMAND}" "-DMEDIA_FILES=${IPK_MEDIA}"
                -P "${WEBOS_PACKAGE_MODULE_DIR}/CheckSampleMedia.cmake")
        foreach (_media IN LISTS IPK_MEDIA)
            list(APPEND _stage_cmds COMMAND "${CMAKE_COMMAND}" -E copy "${_media}" "${_stage}/")
        endforeach ()
    endif ()

    # Last, so that anything staged above is covered. Debug info and symbol tables are
    # most of what an unstripped ipk weighs - see cmake/StripStaged.cmake for why this is
    # a packaging step and not a link flag.
    list(APPEND _stage_cmds
            COMMAND "${CMAKE_COMMAND}" "-DSTRIP=${CMAKE_STRIP}" "-DSTAGE=${_stage}"
            "-DMAIN=${IPK_MAIN}" -P "${WEBOS_PACKAGE_MODULE_DIR}/StripStaged.cmake")

    set(_ipk "${_dist}/${IPK_APPID}_${IPK_VERSION}_arm.ipk")

    add_custom_target(${IPK_TARGET}-ipk
            ${_stage_cmds}
            COMMAND ares-package "${_stage}" -o "${_dist}" --force-arch "arm"
            DEPENDS ${IPK_TARGET}
            COMMENT "Packaging ${IPK_APPID}"
            VERBATIM)

    add_custom_target(${IPK_TARGET}-install
            COMMAND ares-install "${_ipk}"
            DEPENDS ${IPK_TARGET}-ipk
            COMMENT "Installing ${IPK_APPID}"
            VERBATIM)

    # webosbrew-ipk-verify reports, per firmware release, any symbol the ipk needs that the
    # TV does not export. This is the objective answer to the _GLIBCXX_USE_CXX11_ABI and
    # glibc-version questions, so it gets a first-class target rather than a README note.
    #
    # WEBOS_VERSIONS scopes it to the releases the variant is *for*. Without it the check
    # also reports the generations this build deliberately does not target - which is
    # informative to read once, but is not a build failure.
    # A compat binary cannot be held to "no findings": it carries both Qt ABIs, and on
    # any given set one of them is unreachable code whose calls never happen, so its
    # symbols are reported missing and that is correct. COMPAT_HALVES names them -
    # releases, sealed object, releases, sealed object - and the check becomes the sharper
    # claim scripts/check-compat.py makes: no missing library, nothing bound eagerly,
    # and nothing missing that the half which actually RUNS there needs.
    if (IPK_COMPAT_HALVES)
        list(GET IPK_COMPAT_HALVES 0 _first_releases)
        list(GET IPK_COMPAT_HALVES 1 _first_object)
        list(GET IPK_COMPAT_HALVES 2 _second_releases)
        list(GET IPK_COMPAT_HALVES 3 _second_object)
        add_custom_target(${IPK_TARGET}-verify
                COMMAND "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/check-compat.py"
                        --nm "${CMAKE_NM}" --ipk "${_ipk}"
                        --half "${_first_releases}" "${_first_object}"
                        --half "${_second_releases}" "${_second_object}"
                DEPENDS ${IPK_TARGET}-ipk "${_first_object}" "${_second_object}"
                COMMENT "Verifying ${IPK_APPID}, both ABIs, against firmware symbol dumps"
                VERBATIM)
        return()
    endif ()

    # Through check-firmware.cmake rather than directly: the tool always exits 0, so a
    # target that ran it could report a missing symbol and still succeed - which is exactly
    # what it did for QJsonValue::toString().
    set(_verify_args)
    if (IPK_WEBOS_VERSIONS)
        list(APPEND _verify_args -r "${IPK_WEBOS_VERSIONS}")
    endif ()
    add_custom_target(${IPK_TARGET}-verify
            COMMAND ${CMAKE_COMMAND} -DIPK=${_ipk} "-DEXTRA_ARGS=${_verify_args}"
                    -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/check-firmware.cmake"
            DEPENDS ${IPK_TARGET}-ipk
            COMMENT "Verifying ${IPK_APPID} against firmware symbol dumps"
            VERBATIM)
endfunction()
