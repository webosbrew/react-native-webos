# Where React Native is, and the two helper modules its own build files expect.
#
# Included before anything else, because the third-party recipes under
# ReactAndroid/src/main/jni/third-party include react-native-flags.cmake by way of
# ${REACT_COMMON_DIR} too.
#
if (NOT DEFINED RN_DIR)
    set(RN_DIR "${CMAKE_CURRENT_LIST_DIR}/../node_modules/react-native" CACHE PATH
            "React Native package to build against")
endif ()
if (NOT EXISTS "${RN_DIR}/ReactCommon")
    message(FATAL_ERROR "No React Native at ${RN_DIR} - run npm install, or set -DRN_DIR")
endif ()

set(REACT_COMMON_DIR "${RN_DIR}/ReactCommon")
# jsinspector-modern includes RN's SoMerging helper by absolute path. The helper returns
# immediately when ANDROID is off, so it only has to be findable.
set(REACT_ANDROID_DIR "${RN_DIR}/ReactAndroid")

include("${REACT_COMMON_DIR}/cmake-utils/internal/react-native-platform-selector.cmake")
include("${REACT_COMMON_DIR}/cmake-utils/react-native-flags.cmake")

