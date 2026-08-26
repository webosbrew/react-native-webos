/*
 * A mounted <ScrollView>.
 *
 * Nothing here is dragged. A television has no touch screen, so scrolling is not a gesture
 * but a consequence of focus: the viewer moves the highlight, and the container scrolls
 * only as far as it must to keep the focused thing on screen. Every TV interface works
 * this way, and it is why this class has no velocity, no deceleration and no bounce.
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
