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

namespace facebook::react::webos {

class WebOSScrollView : public WebOSView {
public:
    explicit WebOSScrollView(QQuickItem *parent = nullptr);

    // Mounted children go here, not directly onto this item.
    QQuickItem *contentParent() override { return content_; }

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
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    bool beginOrContinueDrag(const QPointF &scenePoint);
    void endDrag();
    // Moves the content by a delta, clamped to the scrollable range. Returns what it
    // actually moved by, so a drag that hits the end stops tracking the pointer.
    QPointF scrollBy(const QPointF &delta);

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
};

}  // namespace facebook::react::webos
