# The desktop build of the same renderer. See host/main.cpp for what it is and is not.
add_executable(rn-host main.cpp)

target_link_libraries(rn-host PRIVATE
        react_webos_qt
        react_webos_platform
        ${RN_WEBOS_LIBS}
        qt5-tv)

# So that a module dlopened by --modules can resolve TurboModule's out-of-line code, which
# is inside this executable and in no shared library. See rn_webos_export_dynamic.
rn_webos_export_dynamic(rn-host)
