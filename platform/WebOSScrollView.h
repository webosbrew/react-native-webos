/*
 * A mounted <ScrollView>.
 *
 * Scrolling is mainly a consequence of focus: the viewer moves the highlight and the
 * container scrolls only as far as it must to keep the focused thing on screen. Every TV
 * interface works this way, and it is why this class has no velocity, no deceleration and
 * no bounce.
 *
 * It can also be dragged, because a television does have a pointer - LG's Magic Remote -
 * and a development desktop has a mouse. A drag only takes over once it has travelled far
 * enough to be a drag rather than a press, and taking over grabs the mouse, which cancels
 * whatever touch the child underneath had begun. That is the same bargain a native scroll
 * container strikes on every other platform.
 *
 * Fabric parents a scroll view's children to the scroll view itself. Qt has no scrolling
 * item in its public API, so the children go into a content item that this moves, and the
 * scroll view clips - which is what `contentParent()` is for.
 */
#pragma once

#include "WebOSView.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QVariantAnimation>

#include <react/renderer/components/scrollview/ScrollViewProps.h>

namespace facebook::react::webos {

class WebOSScrollView : public WebOSView {
public:
    explicit WebOSScrollView(QQuickItem *parent = nullptr);

    // Mounted children go here, not directly onto this item.
    QQuickItem *contentParent() override { return content_; }

    // ScrollViewProps never reached this class at all - MountingManager applied ViewProps
    // and stopped there, so every scroll-specific prop was silently dropped.
    void applyScrollProps(const ScrollViewProps &props);

    // Scrolls the least amount that brings `rect` - in this item's coordinates - fully
    // into view. Returns true if anything moved.
    bool revealRect(const QRectF &rect);

public:
    // Offered a drag by the view that was pressed.
    //
    // Qt has a mechanism for this - setFiltersChildMouseEvents and a child event filter,
    // which is how Flickable does it - and it was never called here: 380 mouse events
    // reached the window and 12 reached views, and the filter saw none of them. Rather
    // than keep guessing at why, the gesture is offered upwards by the item that actually
    // gets the press, which is a path this platform has evidence for.
    //
    // Returns true once it has taken the gesture, at which point it holds the mouse grab
    // and the caller should stop treating the drag as its own.
    bool offerDrag(const QPointF &startScenePoint, const QPointF &scenePoint);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    bool beginOrContinueDrag(const QPointF &scenePoint);
    void endDrag();
    // Moves the content by a delta, clamped to the scrollable range. Returns what it
    // actually moved by, so a drag that hits the end stops tracking the pointer.
    QPointF scrollBy(const QPointF &delta);

    // The scrollable range, which contentInset widens: React Native lets content start
    // below the top edge and end above the bottom one.
    qreal minOffsetX() const;
    qreal minOffsetY() const;
    qreal maxOffsetX() const;
    qreal maxOffsetY() const;

    // Draws the two indicators, and keeps them fading.
    void updateIndicators(QSGNode *root);
    void showIndicators();

    QPointF dragLastScenePoint_;
    QPointF dragStartScenePoint_;
    bool dragging_{false};
    bool pressed_{false};

public:

    // Where the content currently sits, and how big it is. React Native's virtualisation -
    // <FlatList> deciding which rows exist - is driven entirely by these numbers arriving
    // as onScroll, so a platform that scrolls without reporting it renders a list that
    // never fills in.
    void emitScrollEvent() const;

private:
    QSizeF contentSize() const;

    QQuickItem *content_;

    bool scrollEnabled_{true};
    bool showsVerticalIndicator_{true};
    bool showsHorizontalIndicator_{true};
    bool persistentIndicators_{false};
    bool centerContent_{false};
    bool insetApplied_{false};
    QPointF lastRequestedOffset_{-1, -1};
    QColor indicatorColor_{0, 0, 0, 128};
    QMarginsF contentInset_;
    QMarginsF indicatorInsets_;
    // Milliseconds React Native asked for between onScroll events. Zero means every one.
    int scrollEventThrottleMs_{0};
    mutable QElapsedTimer sinceLastScrollEvent_;

    QSGNode *indicatorRoot_{nullptr};
    QSGGeometryNode *verticalIndicator_{nullptr};
    QSGGeometryNode *horizontalIndicator_{nullptr};
    WebOSDecorationMaterial *verticalIndicatorMaterial_{nullptr};
    WebOSDecorationMaterial *horizontalIndicatorMaterial_{nullptr};
    // 1 while scrolling, fading to 0 a moment after it stops - unless the app asked for
    // them to stay.
    qreal indicatorOpacity_{0};
    QVariantAnimation indicatorFade_;
};

}  // namespace facebook::react::webos
