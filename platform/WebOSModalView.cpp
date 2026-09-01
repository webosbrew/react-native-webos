#include "WebOSModalView.h"

#include <QtCore/QtGlobal>
#include <QtQuick/QQuickItem>

#include <react/renderer/components/FBReactNativeSpec/EventEmitters.h>

namespace facebook::react::webos {

namespace {
// Above every sibling, without needing to know how many there are. Fabric mounts a modal
// as an ordinary child of whatever contains it, so z is what puts it in front.
//
// It is also what makes the focus rule correct for a modal declared in the MIDDLE of a
// screen's children: FocusManager::paintedBehind compares siblings by z first, exactly as
// Qt paints them, so a dialog written before half the page still counts as being in front
// of all of it.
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

    // onShow, once per appearance.
    //
    // Modal.js renders the host only while `visible` is true off iOS (_shouldShowModal,
    // Modal.js:276-283), so in practice this fires on the Create - but it is written
    // against the prop rather than against the mount, because that is what the event
    // means and because an app rendering RCTModalHostView directly may well keep it
    // mounted and toggle the prop.
    //
    // The visible->false edge deliberately emits NOTHING. onDismiss is the event that
    // would belong there, and it cannot reach the app: see the note at the top of this
    // file. Emitting it anyway would be dead code that reads like a working feature.
    if (props.visible && !shown_) {
        shown_ = true;
        if (const auto &emitter = eventEmitter()) {
            if (const auto *modal =
                        dynamic_cast<const ModalHostViewEventEmitter *>(emitter.get())) {
                modal->onShow({});
            }
        }
    } else if (!props.visible) {
        shown_ = false;
    }
}

bool WebOSModalView::requestClose() {
    const auto &emitter = eventEmitter();
    if (!emitter) {
        return false;
    }
    // The cast is the whole test. ModalHostViewEventEmitter is what Fabric hands a
    // <Modal>; anything else mounted as this class has no onRequestClose to call, and
    // must not be allowed to eat the key.
    const auto *modal = dynamic_cast<const ModalHostViewEventEmitter *>(emitter.get());
    if (modal == nullptr) {
        return false;
    }
    modal->onRequestClose({});
    return true;
}

}  // namespace facebook::react::webos
