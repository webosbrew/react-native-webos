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
 * The scene-graph node this builds is a stable container with up to three children:
 *
 *     root
 *     ├── background   a rectangle, or a painted texture when the box has radii or borders
 *     ├── content      a subclass's own: glyphs for <Text>, pixels for <Image>
 *     └── focus ring   when the remote is pointing at this view
 *
 * The container is what makes that safe. An earlier version returned the background node
 * itself and had subclasses find their content by walking its children, which stops
 * meaning anything the moment two of them exist.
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
    // Focusable *and* on screen. A screen react-navigation keeps mounted underneath the
    // top of the stack is display: none, which QQuickItem answers as invisible - and focus
    // resting on a control nobody can see is a remote that appears to have stopped working.
    // isVisible() accounts for ancestors, so hiding a screen hides everything in it.
    bool isFocusable() const { return focusable_ && isVisible(); }
    void setFocused(bool focused);
    bool isFocused() const { return focused_; }

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

    // Subclasses put their content here rather than appending to the root directly, so
    // that it lands between the background and the focus ring whichever order they were
    // created in.
    void insertContentNode(QSGNode *root, QSGNode *content);

    // True when updatePaintNode was handed a null node and rebuilt the tree, which is the
    // scene graph's way of saying every node pointer held from last time is now dangling.
    bool nodeWasRebuilt() const { return nodeWasRebuilt_; }

private:
    // React Native's transform is a 4x4 matrix; QQuickItem offers scale, rotation and a
    // position. This takes the part of the matrix that maps onto those.
    void applyTransform(const ViewProps &props);
    void updateBackground(QSGNode *root);
    void updateFocusRing(QSGNode *root);
    // Radii or borders mean the background cannot be a plain rectangle node.
    bool needsPaintedBackground() const;
    QImage paintBackground() const;

    // Layout position and transform translation are added: Yoga decides where the box is
    // and the transform moves it from there, so keeping only the sum would lose the frame
    // the next layout has to be applied to.
    QPointF framePosition_;
    QPointF translation_;
    QColor backgroundColor_{Qt::transparent};
    BorderMetrics borderMetrics_{};
    bool backgroundDirty_{true};
    SharedViewEventEmitter eventEmitter_;
    bool focusable_{false};
    bool focused_{false};
    bool nodeWasRebuilt_{false};
    // Held rather than found by walking the root's children: which child is which depends
    // on the order they happened to be created in.
    QSGNode *backgroundNode_{nullptr};
    QSGNode *focusRing_{nullptr};
    bool backgroundIsPainted_{false};
};

}  // namespace facebook::react::webos
