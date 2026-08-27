# The desktop build of the same renderer. See host/main.cpp for what it is and is not.
add_executable(rn-host main.cpp)

target_link_libraries(rn-host PRIVATE
        react_webos_qt
        react_webos_platform
        ${RN_WEBOS_LIBS}
        qt5-tv)
