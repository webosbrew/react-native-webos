// The size a <Modal> lays its children out in.
//
// React Native asks the platform for this through a free function with no context - Apple's
// implementation reads UIScreen, Android's reads the display metrics - and the shipped
// cross-platform one returns {0, 0}, which lays a modal out at nothing. cmake/platform.cmake
// leaves that file out and compiles this instead.
//
// A television has exactly one surface and it is the whole screen, so the answer is the
// surface ReactHost was given. It is a global because the signature has nowhere else to put
// it; ReactHost sets it before any modal can be laid out.
#include <react/renderer/components/modal/ModalHostViewUtils.h>

#include "ModalHostViewScreenSize.h"

namespace {
facebook::react::Size g_screenSize{};
}

namespace facebook::react {

Size ModalHostViewScreenSize() {
    return g_screenSize;
}

namespace webos {

void setModalHostViewScreenSize(Size size) {
    g_screenSize = size;
}

}  // namespace webos
}  // namespace facebook::react
