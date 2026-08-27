#include "WebOSScrollView.h"

#include <cmath>

#include <react/renderer/components/scrollview/ScrollViewEventEmitter.h>

#include <algorithm>

namespace facebook::react::webos {

namespace {

// A little breathing room around the focused item, so it never sits flush against the
// edge of the viewport. Three metres away, flush reads as cut off.
constexpr qreal kRevealMargin = 24;

}  // namespace

WebOSScrollView::WebOSScrollView(QQuickItem *parent)
    : WebOSView(parent), content_(new QQuickItem(this)) {
    // Without this the press goes straight to whatever is under the pointer and this never
    // hears about the drag that follows - which is why dragging did nothing at all.
    // Anything outside the scroll view's own rectangle is not drawn - without this the
    // content simply overflows and paints across whatever is beside it.
    setClip(true);
}

QSizeF WebOSScrollView::contentSize() const {
    // Fabric does not size the content item - it only parents children into it - so the
    // scrollable extent is measured from where those children actually reach.
    qreal bottom = 0;
    qreal right = 0;
    for (const QQuickItem *child : content_->childItems()) {
        bottom = std::max(bottom, child->y() + child->height());
        right = std::max(right, child->x() + child->width());
    }
    return QSizeF(right, bottom);
}

void WebOSScrollView::emitScrollEvent() const {
    auto emitter = std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter());
    if (!emitter) {
        return;
    }

    const QSizeF content = contentSize();
    ScrollEvent event{};
    // Negated: the content item is moved up to scroll down, but React Native reports a
    // content offset, which grows as the viewer moves further into the list.
    event.contentOffset = {static_cast<Float>(-content_->x()),
                           static_cast<Float>(-content_->y())};
    event.contentSize = {static_cast<Float>(content.width()),
                         static_cast<Float>(content.height())};
    event.containerSize = {static_cast<Float>(width()), static_cast<Float>(height())};
    event.zoomScale = 1;

    emitter->onScroll(event);
}

bool WebOSScrollView::revealRect(const QRectF &rect) {
    const QSizeF content = contentSize();
    const qreal contentBottom = content.height();
    const qreal contentRight = content.width();

    const qreal offsetY = content_->y();
    const qreal offsetX = content_->x();
    qreal newOffsetY = offsetY;
    qreal newOffsetX = offsetX;

    // rect is in this item's coordinates, so it already includes the current offset.
    if (rect.top() < kRevealMargin) {
        newOffsetY = offsetY - rect.top() + kRevealMargin;
    } else if (rect.bottom() > height() - kRevealMargin) {
        newOffsetY = offsetY - (rect.bottom() - height() + kRevealMargin);
    }
    if (rect.left() < kRevealMargin) {
        newOffsetX = offsetX - rect.left() + kRevealMargin;
    } else if (rect.right() > width() - kRevealMargin) {
        newOffsetX = offsetX - (rect.right() - width() + kRevealMargin);
    }

    // Never past the ends: offsets run from 0 down to -(content - viewport).
    newOffsetY = std::clamp(newOffsetY, std::min<qreal>(0, height() - contentBottom + offsetY), qreal(0));
    newOffsetX = std::clamp(newOffsetX, std::min<qreal>(0, width() - contentRight + offsetX), qreal(0));

    if (qFuzzyCompare(newOffsetY, offsetY) && qFuzzyCompare(newOffsetX, offsetX)) {
        return false;
    }
    content_->setY(newOffsetY);
    content_->setX(newOffsetX);
    emitScrollEvent();
    return true;
}


// How far a pointer must travel before this becomes a scroll rather than a press. Below
// it the child keeps the gesture, so tapping a row still works; above it the scroll view
// takes over and the child's touch is cancelled by losing the grab.
constexpr qreal kDragSlop = 10;

QPointF WebOSScrollView::scrollBy(const QPointF &delta) {
    const QSizeF content = contentSize();
    const qreal minY = std::min<qreal>(0, height() - content.height());
    const qreal minX = std::min<qreal>(0, width() - content.width());

    const QPointF before(content_->x(), content_->y());
    const qreal newX = std::clamp(before.x() + delta.x(), minX, qreal(0));
    const qreal newY = std::clamp(before.y() + delta.y(), minY, qreal(0));
    if (qFuzzyCompare(newX, before.x()) && qFuzzyCompare(newY, before.y())) {
        return {};
    }
    content_->setX(newX);
    content_->setY(newY);
    emitScrollEvent();
    return QPointF(newX - before.x(), newY - before.y());
}

bool WebOSScrollView::offerDrag(const QPointF &startScenePoint, const QPointF &scenePoint) {
    if (!dragging_) {
        dragStartScenePoint_ = startScenePoint;
        dragLastScenePoint_ = scenePoint;
        pressed_ = true;
    }
    return beginOrContinueDrag(scenePoint);
}

bool WebOSScrollView::beginOrContinueDrag(const QPointF &scenePoint) {
    if (!dragging_) {
        const QPointF travelled = scenePoint - dragStartScenePoint_;
        if (std::hypot(travelled.x(), travelled.y()) < kDragSlop) {
            return false;
        }
        dragging_ = true;
        // Taking the grab is what tells the child its touch is over: Qt sends it
        // mouseUngrabEvent, and WebOSView turns that into a touchCancel, so React stops
        // treating the press as live rather than firing it when the finger lifts.
        grabMouse();
    }
    const QPointF moved = scrollBy(scenePoint - dragLastScenePoint_);
    // Only the distance actually scrolled is consumed, so a drag that reaches the end of
    // the content does not accumulate an offset it will have to give back.
    dragLastScenePoint_ += moved;
    return true;
}

void WebOSScrollView::endDrag() {
    if (dragging_) {
        dragging_ = false;
        ungrabMouse();
    }
    pressed_ = false;
}

// The same gesture, when the press landed on the scroll view itself rather than on a child.
void WebOSScrollView::mousePressEvent(QMouseEvent *event) {
    pressed_ = true;
    dragging_ = false;
    dragStartScenePoint_ = mapToScene(event->localPos());
    dragLastScenePoint_ = dragStartScenePoint_;
    WebOSView::mousePressEvent(event);
}

void WebOSScrollView::mouseMoveEvent(QMouseEvent *event) {
    if (pressed_ && beginOrContinueDrag(mapToScene(event->localPos()))) {
        event->accept();
        return;
    }
    WebOSView::mouseMoveEvent(event);
}

void WebOSScrollView::mouseReleaseEvent(QMouseEvent *event) {
    const bool wasDragging = dragging_;
    endDrag();
    if (wasDragging) {
        event->accept();
        return;
    }
    WebOSView::mouseReleaseEvent(event);
}

}  // namespace facebook::react::webos
