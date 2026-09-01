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
 *
 * FOCUS. A modal is a containment boundary, and this class is not where that is decided:
 * FocusManager::coversScreen answers true for a WebOSModalView whatever rectangle it
 * happens to have, so a modal is always the frontmost screen and the arrow keys cannot
 * leave it. See #9, and the note there for why the geometry alone would not have been
 * enough - a modal declared inside a padded container is laid out in flow and covers
 * nothing.
 *
 * EVENTS. onShow and onRequestClose are emitted from here, which is what makes a dialog
 * closable with the remote's Back key. onDismiss is NOT, and that is upstream rather than
 * an omission: React Native's Modal.js routes onDismiss through ModalEventEmitter, which
 * it constructs only when Platform.OS === 'ios', and passes the native view an onDismiss
 * of its own that returns immediately off iOS (Modal.js:318-327). A native event would
 * have nowhere to go. Android is in exactly the same position, and RN's own type declares
 * the prop iOS-only.
 *
 * animationType is still read by nothing, and that is a decision rather than an oversight.
 * A slide wants to move the host view while it opens, and the only channel for that is
 * QQuickItem::y - which WebOSView::applyLayoutMetrics and applyProps both assign from
 * `framePosition_ + translation_` (WebOSView.cpp:187-188, 565-567), so any re-render
 * during the animation snaps the dialog to its final place. Doing it properly means a
 * transform channel a subclass can own, which is a rendering change; it is not part of
 * the focus cluster this file was opened for, and shipping half an enum - fade animated,
 * slide not - would be worse than shipping none. Filed as its own thing.
 */
#pragma once

#include "WebOSView.h"

#include <react/renderer/components/FBReactNativeSpec/Props.h>

namespace facebook::react::webos {

class WebOSModalView : public WebOSView {
public:
    explicit WebOSModalView(QQuickItem *parent = nullptr);

    void applyModalProps(const ModalHostViewProps &props);

    // Back was pressed and this is the innermost open modal. Emits onRequestClose and
    // returns true, which is what makes FocusManager::handleKey consume the key so that
    // it does not go on to BackHandler and pop the navigation stack out from under an
    // open dialog.
    //
    // False only when this is not really a modal host - no ModalHostViewEventEmitter, so
    // nothing to call. Whether the APP passed an onRequestClose cannot be seen from here:
    // Fabric carries event handlers in the emitter, not in the props, and ViewProps::events
    // covers the view events only. So an app that opens a <Modal> without an
    // onRequestClose gets a Back that closes nothing - which is still better than a Back
    // that pops the screen behind the dialog and leaves the dialog floating over the wrong
    // one. React Native warns about that omission in __DEV__ already.
    bool requestClose();

private:
    // Whether onShow has been emitted for this appearance. Not `visible` itself: the
    // props arrive again on every update, and re-emitting onShow on each of them would
    // fire an app's "the dialog opened" handler once per re-render.
    bool shown_{false};
};

}  // namespace facebook::react::webos
