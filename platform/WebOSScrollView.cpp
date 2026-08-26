#include "WebOSScrollView.h"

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

}  // namespace facebook::react::webos
