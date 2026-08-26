# React Native's own C++ test suites, cross-compiled and run on a television.
#
# ReactCommon ships thirty-six gtest suites and builds them with Buck, so there is no CMake
# for them anywhere in the npm package. Wiring them up is worth the trouble: they are the
# difference between "the sample looked right on screen" and evidence that the renderer
# this port depends on behaves the way its authors say it does - on armv7, against a
# patched Hermes, with a folly built here rather than by Meta's CI.
#
# The suites chosen are the ones this port actually rests on. Differentiator above all: the
# mutations it produces are exactly what platform/MountingManager.cpp consumes, so if it is
# wrong on this target, every screen is wrong in a way no screenshot would reveal.
include(FetchContent)

if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif ()

set(GOOGLETEST_TAG "v1.15.2" CACHE STRING "googletest release to test against")

FetchContent_Declare(googletest
        URL "https://github.com/google/googletest/archive/refs/tags/${GOOGLETEST_TAG}.tar.gz"
        URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926)
# Its own gtest_force_shared_crt is a Windows concern; what matters here is that googletest
# must not install anything and must not build its own tests.
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# googletest is not React Native's code and does not want React Native's flags - in
# particular the -include of a compat header meant for glibc 2.12 gaps it never touches.
foreach (_target gtest gtest_main gmock gmock_main)
    if (TARGET ${_target})
        target_compile_options(${_target} PRIVATE -w)
    endif ()
endforeach ()

set(RN_TESTS_DIR "${REACT_COMMON_DIR}/react/renderer")

# One executable per suite, so a crash in one does not hide the others - which matters far
# more here than on a desktop, where a segfault is a stack trace rather than a dead app.
function(add_rn_test_suite NAME)
    file(GLOB _sources CONFIGURE_DEPENDS ${ARGN})
    if (NOT _sources)
        message(WARNING "No test sources for ${NAME}")
        return()
    endif ()
    list(GET _sources 0 _first_source)

    add_executable(${NAME} ${_sources})
    # The suites include their subject by a path relative to the module they live in -
    # `internal/LongestIncreasingSubsequence.h` - because Buck compiles them from inside
    # that directory. Adding the module root reproduces that.
    get_filename_component(_module_root "${_first_source}" DIRECTORY)
    get_filename_component(_module_root "${_module_root}" DIRECTORY)
    target_include_directories(${NAME} PRIVATE "${_module_root}")

    target_link_libraries(${NAME} PRIVATE
            gtest gtest_main gmock
            react_webos_platform
            # The Qt half comes along because this port swapped its own TextLayoutManager
            # into React Native's target, and that one measures with QTextLayout. A suite
            # that measures text therefore needs a QGuiApplication; the ones here do not,
            # but they all need the symbols.
            react_webos_qt qt5-tv
            # The mounting suites build modal hosts, which live in their own component.
            rrc_modal
            ${RN_WEBOS_LIBS})
    target_compile_reactnative_options(${NAME} PRIVATE)
    set_target_properties(${NAME} PROPERTIES
            SKIP_BUILD_RPATH TRUE
            BUILD_WITH_INSTALL_RPATH TRUE
            INSTALL_RPATH "$ORIGIN/lib")
endfunction()

# Mounting: Differentiator, the shadow tree's life cycle, stacking contexts, state
# reconciliation. This is the suite that matters most to this port.
add_rn_test_suite(rn-test-mounting "${RN_TESTS_DIR}/mounting/tests/*.cpp")

# The pieces underneath it.
add_rn_test_suite(rn-test-core "${RN_TESTS_DIR}/core/tests/*.cpp")
add_rn_test_suite(rn-test-graphics "${RN_TESTS_DIR}/graphics/tests/*.cpp")
add_rn_test_suite(rn-test-attributedstring "${RN_TESTS_DIR}/attributedstring/tests/*.cpp")
add_rn_test_suite(rn-test-uimanager "${RN_TESTS_DIR}/uimanager/tests/*.cpp")
