/*
 * A mounted React Native view, as a QQuickItem.
 *
 * Fabric hands a platform a tree of shadow views and a list of mutations; this is what one
 * of those views becomes on webOS. There is no QML engine involved and no QML file to
 * load: Qt Quick's item tree and scene graph are C++ APIs, and `Rectangle` is only a QML
 * name for what `updatePaintNode` does below. That matters here because every TV already
 * has Qt - LSM, the surface manager, is itself a Qt Quick compositor - so the renderer
 * costs nothing to ship, while Skia would add 15 MB to a 12-14 MB package.
 *
 * Deliberately not a Q_OBJECT: this class has no signals, slots or properties, so moc has
 * nothing to generate. Avoiding it also avoids the question of whether the NDK's moc (5.15)
 * writes a meta-object revision the TV's Qt (5.12.3 on webOS 6.5) can still read.
 */
#pragma once

#include <QtQuick/QQuickItem>

#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/LayoutMetrics.h>

namespace facebook::react::webos {

class WebOSView : public QQuickItem {
public:
    explicit WebOSView(QQuickItem *parent = nullptr);

    // The two halves of a ShadowView: where it goes, and what it looks like.
    void applyLayoutMetrics(const LayoutMetrics &layoutMetrics);
    void applyProps(const ViewProps &props);

    // How the view talks back to JavaScript - onFocus, onBlur, touches. Held rather than
    // looked up, because a mutation carries it and nothing else does.
    void setEventEmitter(SharedViewEventEmitter eventEmitter);
    const SharedViewEventEmitter &eventEmitter() const { return eventEmitter_; }

    // Where mounted children are parented. Normally the view itself; a scroll view
    // overrides this so that its children land in something it can move.
    virtual QQuickItem *contentParent() { return this; }

    // Focusable when the app marked it accessible; see FocusManager.h for why that is the
    // prop this platform reads.
    bool isFocusable() const { return focusable_; }
    void setFocused(bool focused);
    bool isFocused() const { return focused_; }

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    QColor backgroundColor_{Qt::transparent};
    bool backgroundDirty_{true};
    SharedViewEventEmitter eventEmitter_;
    bool focusable_{false};
    bool focused_{false};
    // Held rather than found by walking the node's children: a subclass adds children of
    // its own, and "the first child" stops meaning anything. Reset whenever the scene
    // graph hands back a null oldNode, which is how it says the tree was discarded.
    QSGNode *focusRing_{nullptr};
};

}  // namespace facebook::react::webos
