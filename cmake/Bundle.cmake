# Metro, as a build step.
#
# Both example bundles used to be built by hand and left in the source tree, gitignored,
# and webos_add_ipk packaged whatever file happened to be there. Nothing checked how old
# it was. That is not a theoretical hazard: examples/apps/official shipped a bundle sixteen
# hours older than the JavaScript it was built from, and the new-app screen's cards
# silently stopped responding to the remote - focus moved, OK did nothing - because six
# modules had resolved differently when it was made. Nothing said a word.
#
# So the build owns it now, the output lives in the build directory like every other
# generated file, and a stale bundle cannot be packaged because there is no file to go
# stale: it is rebuilt whenever anything it is made from changes.
#
#   webos_bundle_js(<target> ENTRY <index.js> OUT_DIR <dir>)
#
# leaves <dir>/bundle.webos.js and <dir>/assets, and defines <target> to depend on.

find_program(NODE_EXECUTABLE NAMES node REQUIRED)
set(RN_CLI "${CMAKE_CURRENT_LIST_DIR}/../node_modules/react-native/cli.js" CACHE FILEPATH
        "React Native's CLI, which is what `npx react-native` runs")

# What Metro reads that CMake can know about. Metro's own dependency graph reaches into
# node_modules and cannot be expressed here, so this covers the sources that actually
# change during development: the app's JavaScript, the platform's, and the configuration
# that decides how either resolves. CONFIGURE_DEPENDS so a new file is noticed.
function(_webos_bundle_inputs out_var entry_dir)
    file(GLOB_RECURSE _app CONFIGURE_DEPENDS "${entry_dir}/*.js" "${entry_dir}/*.jsx"
            "${entry_dir}/*.ts" "${entry_dir}/*.tsx")
    file(GLOB_RECURSE _platform CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/js/*.js")
    set(${out_var}
            ${_app} ${_platform}
            "${CMAKE_SOURCE_DIR}/metro-config.js"
            "${CMAKE_SOURCE_DIR}/metro.config.js"
            "${CMAKE_SOURCE_DIR}/babel.config.js"
            "${CMAKE_SOURCE_DIR}/package.json"
            # An `npm install` can change what a bundle contains without a source file
            # changing, and the lockfile is the one thing that always moves when it does.
            "${CMAKE_SOURCE_DIR}/package-lock.json"
            PARENT_SCOPE)
endfunction()

function(webos_bundle_js target)
    cmake_parse_arguments(B "" "ENTRY;OUT_DIR" "" ${ARGN})
    if (NOT B_ENTRY OR NOT B_OUT_DIR)
        message(FATAL_ERROR "webos_bundle_js: ENTRY and OUT_DIR are required")
    endif ()
    if (NOT EXISTS "${RN_CLI}")
        message(FATAL_ERROR "No React Native CLI at ${RN_CLI}. Run: npm install")
    endif ()

    get_filename_component(_entry_dir "${B_ENTRY}" DIRECTORY)
    _webos_bundle_inputs(_inputs "${_entry_dir}")

    set(_js "${B_OUT_DIR}/bundle.webos.js")
    # --assets-dest gets its own directory, and Metro writes `assets/<path from the project
    # root>` inside it - which is exactly the shape the bundle asks for at run time, so the
    # ipk stages this directory's contents unchanged. Created unconditionally because an
    # app with no images produces nothing at all, and the packaging step should not have to
    # care which kind of app it is.
    add_custom_command(
            OUTPUT "${_js}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${B_OUT_DIR}/assets"
            COMMAND "${NODE_EXECUTABLE}" "${RN_CLI}" bundle
            --platform webos
            --entry-file "${B_ENTRY}"
            --dev false
            --bundle-output "${_js}"
            --assets-dest "${B_OUT_DIR}/assets"
            DEPENDS ${_inputs}
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            COMMENT "Bundling ${B_ENTRY}"
            VERBATIM)
    add_custom_target(${target} DEPENDS "${_js}")
endfunction()
