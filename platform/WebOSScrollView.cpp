#include "WebOSScrollView.h"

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

bool WebOSScrollView::revealRect(const QRectF &rect) {
    // The content item's own size is not set by Fabric, so the scrollable extent is
    // measured from where its children actually reach.
    qreal contentBottom = 0;
    qreal contentRight = 0;
    for (const QQuickItem *child : content_->childItems()) {
        contentBottom = std::max(contentBottom, child->y() + child->height());
        contentRight = std::max(contentRight, child->x() + child->width());
    }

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
    return true;
}

}  // namespace facebook::react::webos
