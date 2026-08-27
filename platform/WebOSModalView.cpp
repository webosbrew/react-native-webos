#include "WebOSModalView.h"

#include <QtQuick/QQuickItem>

namespace facebook::react::webos {

namespace {
// Above every sibling, without needing to know how many there are. Fabric mounts a modal
// as an ordinary child of whatever contains it, so z is what puts it in front.
constexpr qreal kModalZ = 1000;
}  // namespace

WebOSModalView::WebOSModalView(QQuickItem *parent) : WebOSView(parent) {
    setZ(kModalZ);
}

void WebOSModalView::applyModalProps(const ModalHostViewProps &props) {
    setVisible(props.visible);
    // No background is painted here on purpose. React Native's Modal.js already puts one
    // on the container it renders inside this host - `backgroundColor: 'white'` in
    // styles.container, overridden to transparent when `transparent` is set and to
    // `backdropColor` when that is - and its own comment says the default lives there.
    // Painting one natively would put a second, differently coloured surface underneath
    // and quietly beat an app that set backdropColor.
    //
    // What was actually wrong was that this component had no descriptor at all: it mounted
    // as an ordinary inline view, so the container inside it was laid out at nothing and
    // its white never covered anything.
}

}  // namespace facebook::react::webos
