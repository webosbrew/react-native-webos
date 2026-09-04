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

#include "WebOSDecorationMaterial.h"
#include "WebOSColorFilter.h"
#include "WebOSGradientMaterial.h"
#include "WebOSShadowMaterial.h"

#include <QtCore/QMarginsF>
#include <QtGui/QTransform>

#include <memory>
#include <vector>
#include <QtGui/QMouseEvent>
#include <QtQuick/QQuickItem>
#include <QtQuick/QSGGeometryNode>

#include <folly/dynamic.h>
#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/LayoutMetrics.h>

#include "WebOSBlendMode.h"

namespace facebook::react::webos {

class WebOSView : public QQuickItem {
public:
    explicit WebOSView(QQuickItem *parent = nullptr);

    // The two halves of a ShadowView: where it goes, and what it looks like.
    void applyLayoutMetrics(const LayoutMetrics &layoutMetrics);
    void applyProps(const ViewProps &props);

    // True when this view mirrors either axis, which is the one part of a transform that
    // QQuickItem's own scalars cannot hold. Public because a sibling view asks it while
    // walking the item tree - see mirrorAwareItemToScene.
    bool mirrors() const { return mirrorX_ != 1 || mirrorY_ != 1; }

    // -1 on an axis mirrored an odd number of times between the scene and this view's own
    // coordinates, 1 otherwise. A movement measured on the glass points the other way
    // inside a mirror, and anything that turns one into the other has to say so: a drag in
    // an inverted list would otherwise scroll away from the finger.
    QPointF mirrorParity() const;

    // How the view talks back to JavaScript - onFocus, onBlur, touches. Held rather than
    // looked up, because a mutation carries it and nothing else does.
    void setEventEmitter(SharedViewEventEmitter eventEmitter);
    const SharedViewEventEmitter &eventEmitter() const { return eventEmitter_; }

    // Which shadow view this is. A touch has to name its target, and until pointer input
    // existed nothing here needed to know - the focus manager kept the mapping instead.
    // Padding and border together, as Yoga resolved them. Anything painting its own
    // content should stay inside this rather than inside the frame.
    const QMarginsF &contentInsets() const { return contentInsets_; }

    // Which way this view READS, as Yoga resolved it rather than as the app wrote it.
    // `direction` inherits, so the children of a `direction: 'rtl'` row each carry
    // RightToLeft without any of them having said a word, and only the resolved value
    // knows that. Read by FocusManager to decide which end of a row initial focus starts
    // at (#34); nothing about painting or hit-testing consults it, because directional
    // movement on a television is geometric - Left goes left whatever the writing
    // direction - and only READING ORDER has a side that depends on the language.
    LayoutDirection layoutDirection() const { return layoutDirection_; }


    void setTag(Tag tag) { tag_ = tag; }
    Tag tag() const { return tag_; }

    // Where mounted children are parented. Normally the view itself; a scroll view
    // overrides this so that its children land in something it can move.
    virtual QQuickItem *contentParent() { return this; }

    // Focusable when the app marked it accessible; see FocusManager.h for why that is the
    // prop this platform reads.
    // Focusable *and* on screen. A screen react-navigation keeps mounted underneath the
    // top of the stack is display: none, which QQuickItem answers as invisible - and focus
    // resting on a control nobody can see is a remote that appears to have stopped working.
    // isVisible() accounts for ancestors, so hiding a screen hides everything in it.
    // Destinations make a view focusable whatever its focusable prop says, and that is the
    // component's own logic rather than an invention here: TVFocusGuideView.js sets
    // isTVSelectable from `destinationsProp || autoFocus`. A guide view is an empty region
    // that focus must be able to REACH, so that reaching it can be turned into going
    // somewhere else - see FocusManager::focus.
    bool isFocusable() const {
        return (focusable_ || !destinations_.empty()) && isVisible();
    }
    bool focusIsModal() const { return focusIsModal_; }

    // react-native-tvos' explicit focus graph, asked for by the arrow key KeyInput names
    // ("ArrowUp" and the rest). nextFocusFor returns a native view TAG - the same thing
    // android:nextFocusUp holds, not a direction or a coordinate - and 0 for "not set",
    // which is what lets geometry stay in charge unless an app says otherwise.
    Tag nextFocusFor(const std::string &arrowKey) const;
    // trapFocus* on this view. It is a statement a CONTAINER makes about itself - "the
    // remote does not leave me sideways" - so FocusManager asks it of every ancestor of
    // whatever holds focus, not only of the focused view, which is usually a button that
    // knows nothing about the row it sits in.
    bool trapsFocusFor(const std::string &arrowKey) const;
    // Where focus should start when a screen has just appeared and nothing holds it.
    bool hasTVPreferredFocus() const { return hasTVPreferredFocus_; }

    // autoFocus - "when I appear, put focus on the first focusable thing inside me".
    //
    // Distinct from hasTVPreferredFocus, which names a CONTROL that should be preferred if
    // focus has to be placed at all. autoFocus is a CONTAINER taking focus whether or not
    // something else already holds it, which is why it is once-only: a dialog that grabs
    // focus when it opens must not grab it back every time the app re-renders behind it.
    // A modal asks for focus for the same reason and on the same terms - see focusIsModal.
    bool wantsAutoFocus() const {
        return (autoFocus_ || focusIsModal_) && !autoFocusHonoured_;
    }
    void markAutoFocusHonoured() { autoFocusHonoured_ = true; }

    // A view command from JavaScript - Commands.setDestinations(ref, tags) and its like.
    // Returns false for a name this view does not implement, which MountingManager reports
    // rather than swallows: a command nobody handles is a feature that silently does
    // nothing, and that is precisely how `destinations` looked before this existed.
    virtual bool handleCommand(const std::string &name, const folly::dynamic &args);

    // TVFocusGuideView's destinations: where focus should be sent when it reaches this
    // view. Set by command rather than by prop - the JS component resolves refs to tags in
    // an effect and calls setDestinations - which is why the whole command path had to
    // exist before this could work at all.
    const std::vector<Tag> &focusDestinations() const { return destinations_; }
    const QString &accessibilityLabel() const { return accessibilityLabel_; }
    const QString &testId() const { return testId_; }

    // Offered a key before the focus manager acts on it. Returning true keeps the key: a
    // text field uses this to move its caret, and lets go at the ends so that the next
    // press leaves the field. Every other view declines.
    //
    // Enter goes through here too. The focus manager treats Enter as "activate what is
    // focused", which is right for a button and wrong for a text field - a multiline box
    // wants a newline and a single-line one wants to submit, and neither can happen if the
    // key is consumed before the field sees it.
    virtual bool handleFocusKey(const std::string &) { return false; }
    // VIRTUAL, and it has to be. WebOSTextInputView overrides this to raise and dismiss
    // LG's on-screen keyboard; while it was non-virtual that override was a SHADOW, and
    // which one ran depended on the static type of the pointer the caller happened to hold.
    // FocusManager::focus() worked because it dynamic_casts to WebOSTextInputView first;
    // FocusManager::releaseFocus() does not, so a blur went to the base and the keyboard
    // stayed up - `ref.blur()` on a focused field could not dismiss it, and neither could
    // Keyboard.dismiss(). Virtual removes the whole class of bug rather than adding a third
    // cast at the next call site that forgets.
    virtual void setFocused(bool focused);
    bool isFocused() const { return focused_; }

protected:
    // Qt asks this whether a point is inside; hitSlop is what makes the answer bigger than
    // the item.
    bool contains(const QPointF &point) const override;

    // The nearest rounded clipping ancestor, in this view's coordinates. False when there
    // is none, or when the only clipping ancestor has square corners and Qt's own scissor
    // already handles it. Subclasses need it to mask their own content.
    bool effectiveClip(RoundedRect &out) const;

protected:
    // Whether Qt's own scissor clip should be turned on for this item. Normally that is
    // exactly `overflow: hidden`, but a subclass whose content cannot exceed its bounds in
    // the first place has nothing to gain from it and something to lose - see
    // WebOSTextView, whose glyphs are painted into an item-sized image and whose shadow is
    // deliberately drawn outside them.
    virtual bool wantsItemClip() const { return clipsToBounds_; }

public:

    // What this control looks like when the app has said nothing.
    //
    // A plain <View> is transparent and square, which is right - it is a box, not a
    // control. A <TextInput> is not: on iOS and Android an unstyled one is a visible,
    // sized, usable field because the OS supplies one, and here nobody does. So each view
    // that IS a control answers for itself, and the answer is read at the point the prop
    // would have been read - never written back into the props object, because
    // RN_WEBOS_PROPS tells "the app set this" from "we defaulted it" by diffing against a
    // default-constructed ViewProps, and baking ours in would make the audit report this
    // port's own choices as app intent.
    virtual QColor defaultBackgroundColor() const { return QColor(Qt::transparent); }
    virtual float defaultBorderRadius() const { return 0.0f; }

    // The blend mode this view's own drawing composites with: its own mixBlendMode, or the
    // nearest ancestor's, since CSS blends an element's whole subtree and not just the
    // element. The walk stops at `isolation: isolate`, which is the containing half of what
    // isolation means and the half a renderer without layers can honour. Normal when
    // nothing above asked for anything, which is almost always.
    BlendMode effectiveBlendMode() const;

    // Ask every descendant that inherits this view's blend mode, or its clip shape, to
    // rebuild. Each stops where its own inheritance stops.
    //
    // Both are needed because both are resolved by walking UP - effectiveBlendMode() and
    // effectiveClip() - and then cached in a descendant's material. A descendant has no way
    // to learn that the ancestor it resolved against has changed, so it has to be told.
    void invalidateSubtreeBlend();
    void invalidateSubtreeClip();

    // Turn QQuickItem's own layer on or off, which is what isolation: isolate needs: the
    // subtree rendered to a texture first, so that blending inside it sees the group and
    // not the page. Reached through the metaobject rather than the private header it is
    // declared in - see the definition.
    void setLayerEnabled(bool enabled);

    // The walk both use. `endsInheritance` is asked about each descendant view and answers
    // whether to go no deeper: that view resolves the inherited value to itself, so nothing
    // below it changed.
    //
    // Descends through items that are NOT React views rather than stopping at them -
    // WebOSScrollView parents its children to a plain QQuickItem, so stopping would skip
    // the entire contents of every scroll view.
    template <typename EndsInheritance>
    static void invalidateFrom(QQuickItem *parent, EndsInheritance endsInheritance) {
        for (QQuickItem *child : parent->childItems()) {
            auto *view = dynamic_cast<WebOSView *>(child);
            if (view == nullptr) {
                invalidateFrom(child, endsInheritance);
                continue;
            }
            view->update();
            if (!endsInheritance(view)) {
                invalidateFrom(child, endsInheritance);
            }
        }
    }
    const BorderMetrics &borderMetrics() const { return borderMetrics_; }
    // The composed CSS colour filter for this view. Solid colours and gradient ramps are
    // filtered on the CPU; textures carry it into the shader.
    const ColorFilter &colorFilter() const { return colorFilter_; }

    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

    // Only to keep the mirror alive: Qt recomputes an item's transform matrix when it
    // moves or is resized, which silently discards the mirror updatePaintNode wrote into
    // it - and it does not ask the item to repaint while doing so. See updatePaintNode.
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;

    // Pointer input, as touches.
    //
    // A television has a pointer - LG's Magic Remote is one, and it is how a great many
    // people actually drive these sets - and a development desktop obviously does. React
    // Native's responder system has no separate mouse concept, so the honest mapping is
    // the one it already understands: press, move and release become touchStart, touchMove
    // and touchEnd on this view.
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

    // A grab can be taken away - by a Flickable deciding the drag is a scroll, or by the
    // window losing the pointer. React has to hear that the touch ended or the responder
    // is left holding one that never does, and the control stays stuck down.
    void mouseUngrabEvent() override;

    // Subclasses put their content here rather than appending to the root directly, so
    // that it lands between the background and the focus ring whichever order they were
    // created in.
    void insertContentNode(QSGNode *root, QSGNode *content);

    // True when updatePaintNode was handed a null node and rebuilt the tree, which is the
    // scene graph's way of saying every node pointer held from last time is now dangling.
    bool nodeWasRebuilt() const { return nodeWasRebuilt_; }

    // Where the press being handled landed, in this item's own coordinates and with any
    // mirror in the chain already undone.
    //
    // For the subclass that has to know WHERE inside itself a press happened rather than
    // only that one did - the text field hit-testing a caret. It reads what
    // mousePressEvent stored, so it is meaningful only after the base implementation has
    // run; mapping event->localPos() a second time in the subclass would be a second
    // answer to a question that has one, and under a mirror the two answers differ.
    const QPointF &lastTouchPoint() const { return lastTouchPoint_; }

private:
    // Phase is one of the three below; the difference between them is which lists a touch
    // appears in, which React's own bookkeeping is strict about.
    enum class TouchPhase { Start, Move, End, Cancel };
    void emitTouch(const QPointF &local, TouchPhase phase);

    // The nearest scrolling ancestor, if any. A drag belongs to it rather than to this
    // view once the pointer has travelled far enough to be a scroll.
    class WebOSScrollView *scrollAncestor() const;

    // React Native's transform is a 4x4 matrix; QQuickItem offers scale, rotation and a
    // position. This takes the part of the matrix that maps onto those, and a mirror -
    // which is the part that maps onto none of them. See applyTransform.
    void applyTransform(const ViewProps &props);

    // Scene coordinates to this item's, with the mirrors put back.
    //
    // Qt composes the transform it uses for hit testing out of x, y, scale, rotation and
    // the QQuickTransform list (QQuickItemPrivate::itemToParentTransform), and a mirror is
    // in none of those - it is applied to the scene graph node, which input never consults.
    // So a point Qt has mapped into a mirrored subtree is on the wrong side of the mirror,
    // and contains() would answer for the row a viewer can see in the mirror rather than the
    // one under their finger. These undo Qt's answer and redo it.
    //
    // Free when nothing is mirrored, which is nearly always: anyMirrorInChain walks parents
    // until it finds one, and the whole of the rest is skipped when it does not.
    bool anyMirrorInChain() const;
    QPointF mirrorAwareLocal(const QPointF &qtLocal) const;
    // And back out again, for the page coordinates React is told about and for the scene
    // positions a drag is measured in.
    QPointF mirrorAwareScene(const QPointF &local) const;
    // The item-to-scene transform Qt would compute, with each mirrored item's mirror
    // multiplied back in on the inside - the same place updatePaintNode puts it.
    static QTransform mirrorAwareItemToScene(const QQuickItem *item);
    void updateBackground(QSGNode *root);
    // One node per shadow, behind the background for outer shadows and in front of it for
    // inset ones. Rebuilt when the list changes; the shapes are recomputed every pass
    // because they depend on the size.
    void updateShadows(QSGNode *root);
    // The CSS outline: a ring outside the border box that takes no space in layout.
    void updateOutline(QSGNode *root);

    // A plain filled rectangle, built by hand.
    //
    // QQuickWindow::createRectangleNode() would do it in one line and is the obvious
    // choice - but it arrived in Qt 5.8, and it was the ONLY Qt Quick symbol this port
    // needed that webOS 3.4.0 through 4.10.0 do not export. Four releases of reach for one
    // convenience function is a bad trade, so this builds the same thing from
    // QSGGeometryNode and QSGFlatColorMaterial, both of which are Qt 5.0.
    static QSGGeometryNode *makeRectangleNode();
    static void setRectangleNode(QSGGeometryNode *node, const QRectF &rect,
                                 const QColor &colour);
    std::vector<ShadowState> shadowStates() const;
    // backgroundImage: one node per gradient, between the background and the content.
    void updateGradients(QSGNode *root);
    // Radii or borders mean the background cannot be a plain rectangle node, and goes
    // through the distance-field material instead.
    bool needsDecorationMaterial() const;
    DecorationState decorationState() const;
    // The nearest rounded clipping ancestor, in this view's coordinates. False when there
    // is none, or when the only clipping ancestor has square corners and Qt's own scissor
    // already handles it.


    // Layout position and transform translation are added: Yoga decides where the box is
    // and the transform moves it from there, so keeping only the sum would lose the frame
    // the next layout has to be applied to.
    QPointF framePosition_;
    QPointF translation_;
    // The reflection half of the transform: -1 mirrors that axis about the centre of the
    // view, 1 leaves it alone. Nothing else belongs here - a magnitude goes to scale.
    // QQuickItem has one unsigned scale factor and an angle, and neither can express a
    // reflection, so this one is applied to the item's scene graph transform node instead.
    qreal mirrorX_{1};
    qreal mirrorY_{1};
    QColor backgroundColor_{Qt::transparent};
    BorderMetrics borderMetrics_{};
    bool backgroundDirty_{true};
    SharedViewEventEmitter eventEmitter_;
    Tag tag_{};
    QMarginsF contentInsets_;
    // Left-to-right until a layout says otherwise, which is also what the root is pinned to
    // (ReactHost.cpp:2325) - so this defaults to the same answer the surface would give.
    LayoutDirection layoutDirection_{LayoutDirection::LeftToRight};
    // hitSlop widens the area that counts as a press without changing the layout, which is
    // how a small control stays easy to hit.
    QMarginsF hitSlop_;
    QColor outlineColor_;
    qreal outlineWidth_{0};
    qreal outlineOffset_{0};
    OutlineStyle outlineStyle_{OutlineStyle::Solid};
    QSGGeometryNode *outlineNode_{nullptr};
    WebOSDecorationMaterial *outlineMaterial_{nullptr};
    QPointF lastTouchPoint_;
    // Whether a touch is in flight. Qt releases the implicit grab after an ordinary
    // release too, so ungrab alone is not evidence that anything needs cancelling.
    bool touchActive_{false};
    QPointF pressScenePoint_;
    bool draggingToScroll_{false};
    bool clipsToBounds_{false};
    BlendMode blendMode_{BlendMode::Normal};
    bool isolates_{false};
    // Whether a layer was ever turned on, so that the overwhelmingly common case - an app
    // that never asks to isolate - does not touch the metaobject at all.
    bool layerWasEnabled_{false};
    // accessibilityViewIsModal: focus must not leave this subtree while it is mounted -
    // which on a television is the whole of what "modal" means, since focus is the pointer.
    bool focusIsModal_{false};
    // Debugging aids rather than behaviour: this television has a screen reader but no bus
    // to publish an accessibility tree to, so these are what -p focusLog=1 prints.
    QString accessibilityLabel_;
    QString testId_;
    bool focusable_{false};
    // 0 is "not set": Fabric tags start at 1, so no real view can be mistaken for absent.
    Tag nextFocusUp_{};
    Tag nextFocusDown_{};
    Tag nextFocusLeft_{};
    Tag nextFocusRight_{};
    bool trapFocusUp_{false};
    bool trapFocusDown_{false};
    bool trapFocusLeft_{false};
    bool trapFocusRight_{false};
    bool hasTVPreferredFocus_{false};
    bool autoFocus_{false};
    std::vector<Tag> destinations_;
    // Reset when the prop goes from off to on, so that a container which is re-shown by
    // toggling autoFocus asks again - and not when it merely re-renders.
    bool autoFocusHonoured_{false};
    bool focused_{false};
    bool nodeWasRebuilt_{false};
    // Held rather than found by walking the root's children: which child is which depends
    // on the order they happened to be created in.
    std::vector<FilterFunction> filters_;
    ColorFilter colorFilter_{{}};
    std::vector<BoxShadow> shadows_;
    // elevation is not turned into shadows here but in shadowStates(), because Android's
    // shadow depends on WHERE THE VIEW IS: its light sits above the top of the screen, so
    // the offset grows with distance down the screen. That position is only settled at
    // paint time.
    Float elevation_{};
    SharedColor elevationShadowColor_;
    std::vector<BackgroundImage> backgroundImages_;
    std::vector<QSGGeometryNode *> gradientNodes_;
    std::vector<WebOSGradientMaterial *> gradientMaterials_;
    // The ramps themselves are NOT here - they belong to the materials, which belong to
    // the nodes, which the scene graph destroys on the render thread with the context
    // current. See WebOSGradientMaterial::setOwnedRamp for what owning them here cost.
    // This is only the "they need recomputing" flag, set from applyProps on the GUI thread
    // and consumed by updateGradients on the render thread with the GUI thread blocked -
    // the same arrangement as backgroundDirty_.
    bool gradientRampsDirty_{true};
    std::vector<QSGGeometryNode *> shadowNodes_;
    std::vector<WebOSShadowMaterial *> shadowMaterials_;
    QSGNode *backgroundNode_{nullptr};
    // Owned by backgroundNode_ when it is a decoration node; null when the background is a
    // plain rectangle.
    class WebOSDecorationMaterial *backgroundMaterial_{nullptr};
    bool backgroundIsDecorated_{false};
};

}  // namespace facebook::react::webos
