/*
 * A mounted <Modal>.
 *
 * React Native expects the platform to give a modal a surface of its own - a window on
 * Android, a view controller on Apple. A television has one surface and nothing to put a
 * second one in, so a modal here is a view over the app: laid out at the screen size by
 * ModalHostViewShadowNode, raised above its siblings, and painted opaque unless the app
 * asked for `transparent`.
 *
 * Opaque is the part that has to be done here rather than left to the app. `transparent`
 * defaults to false, and React Native's own <Modal> draws no background of its own on any
 * platform - it relies on the window underneath it being opaque. Without that, everything
 * behind a modal stays visible through it.
 */
#pragma once

#include "WebOSView.h"

#include <react/renderer/components/FBReactNativeSpec/Props.h>

namespace facebook::react::webos {

class WebOSModalView : public WebOSView {
public:
    explicit WebOSModalView(QQuickItem *parent = nullptr);

    void applyModalProps(const ModalHostViewProps &props);
};

}  // namespace facebook::react::webos
