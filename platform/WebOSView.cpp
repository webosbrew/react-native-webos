#include "WebOSView.h"

#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGRectangleNode>

#include <react/renderer/graphics/ColorComponents.h>

namespace facebook::react::webos {

WebOSView::WebOSView(QQuickItem *parent) : QQuickItem(parent) {
    // Without this the scene graph never asks for a node, and the item is invisible no
    // matter what updatePaintNode would have returned.
    setFlag(ItemHasContents, true);
}

void WebOSView::applyLayoutMetrics(const LayoutMetrics &layoutMetrics) {
    // Fabric has already run Yoga: these are absolute frames within the parent, which is
    // exactly what QQuickItem's x/y/width/height mean. No Qt layout is involved, and none
    // should be - two layout systems disagreeing is worse than either alone.
    const auto &frame = layoutMetrics.frame;
    setX(frame.origin.x);
    setY(frame.origin.y);
    setWidth(frame.size.width);
    setHeight(frame.size.height);
    setVisible(layoutMetrics.displayType != DisplayType::None);
}

void WebOSView::applyProps(const ViewProps &props) {
    // colorComponentsFromColor is the cross-platform accessor; the platform-specific ones
    // in HostPlatformColor.h are Android and Apple only.
    QColor color = Qt::transparent;
    if (props.backgroundColor) {
        const auto components = colorComponentsFromColor(props.backgroundColor);
        color = QColor::fromRgbF(components.red, components.green, components.blue,
                                 components.alpha);
    }
    if (color != backgroundColor_) {
        backgroundColor_ = color;
        backgroundDirty_ = true;
        update();
    }

    setOpacity(props.opacity);

    // `accessible` is React Native's cross-platform "this is an element a user interacts
    // with", and <Pressable> sets it by default - so an ordinary React Native app becomes
    // navigable by remote without a single webOS-specific prop.
    focusable_ = props.accessible;
}

void WebOSView::setEventEmitter(SharedViewEventEmitter eventEmitter) {
    eventEmitter_ = std::move(eventEmitter);
}

void WebOSView::setFocused(bool focused) {
    if (focused_ == focused) {
        return;
    }
    focused_ = focused;
    // The focus ring is drawn by the platform, not the app: a viewer three metres from the
    // screen needs to see where they are even when the app forgets to style it.
    update();
}

QSGNode *WebOSView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData * /*data*/) {
    // Runs on the render thread with the GUI thread blocked, which is the only moment it
    // is safe to touch both sides.
    if (oldNode == nullptr) {
        focusRing_ = nullptr;
    }
    auto *node = static_cast<QSGRectangleNode *>(oldNode);
    if (node == nullptr) {
        // createRectangleNode() rather than a QSGSimpleRectNode: the window builds one
        // from whichever scene-graph backend it is running, instead of assuming OpenGL.
        node = window()->createRectangleNode();
    }
    node->setRect(boundingRect());
    if (backgroundDirty_) {
        node->setColor(backgroundColor_);
        backgroundDirty_ = false;
    }

    // The focus ring: four thin rectangles rather than a stroked outline, because
    // QSGRectangleNode has no border in Qt 5.12's public API.
    if (focused_ && focusRing_ == nullptr) {
        focusRing_ = new QSGNode();
        for (int edge = 0; edge < 4; ++edge) {
            focusRing_->appendChildNode(window()->createRectangleNode());
        }
        node->appendChildNode(focusRing_);
    } else if (!focused_ && focusRing_ != nullptr) {
        node->removeChildNode(focusRing_);
        delete focusRing_;
        focusRing_ = nullptr;
    }
    if (focusRing_ != nullptr) {
        constexpr qreal kRingWidth = 4;
        const QRectF bounds = boundingRect();
        const QRectF edges[4] = {
                {bounds.left(), bounds.top(), bounds.width(), kRingWidth},
                {bounds.left(), bounds.bottom() - kRingWidth, bounds.width(), kRingWidth},
                {bounds.left(), bounds.top(), kRingWidth, bounds.height()},
                {bounds.right() - kRingWidth, bounds.top(), kRingWidth, bounds.height()}};
        QSGNode *child = focusRing_->firstChild();
        for (const auto &edge : edges) {
            auto *rectangle = static_cast<QSGRectangleNode *>(child);
            rectangle->setRect(edge);
            rectangle->setColor(QColor(QStringLiteral("#ffffff")));
            child = child->nextSibling();
        }
    }

    return node;
}

}  // namespace facebook::react::webos
