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
}

QSGNode *WebOSView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData * /*data*/) {
    // Runs on the render thread with the GUI thread blocked, which is the only moment it
    // is safe to touch both sides.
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
    return node;
}

}  // namespace facebook::react::webos
