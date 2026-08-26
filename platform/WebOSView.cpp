#include "WebOSView.h"

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGRectangleNode>
#include <QtQuick/QSGSimpleTextureNode>

#include <react/renderer/graphics/ColorComponents.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace facebook::react::webos {

namespace {

// White, four pixels: a viewer three metres from the screen needs to see where the remote
// is pointing even when the app forgets to style its focused state.
constexpr qreal kFocusRingWidth = 4;
const QColor kFocusRingColor = QColor(QStringLiteral("#ffffff"));

QColor toQColor(const SharedColor &color) {
    if (!color) {
        return Qt::transparent;
    }
    const auto components = colorComponentsFromColor(color);
    return QColor::fromRgbF(components.red, components.green, components.blue,
                            components.alpha);
}

bool anyBorderWidth(const BorderWidths &widths) {
    return widths.top > 0 || widths.bottom > 0 || widths.left > 0 || widths.right > 0;
}

bool anyBorderRadius(const BorderRadii &radii) {
    return radii.topLeft.horizontal > 0 || radii.topRight.horizontal > 0 ||
           radii.bottomLeft.horizontal > 0 || radii.bottomRight.horizontal > 0 ||
           radii.topLeft.vertical > 0 || radii.topRight.vertical > 0 ||
           radii.bottomLeft.vertical > 0 || radii.bottomRight.vertical > 0;
}

// React Native's radii are elliptical - a horizontal and a vertical radius per corner -
// and QPainterPath draws exactly that, so no approximation is needed.
QPainterPath roundedPath(const QRectF &rect, const BorderRadii &radii) {
    QPainterPath path;
    const qreal maxH = rect.width() / 2;
    const qreal maxV = rect.height() / 2;
    auto clampH = [&](float value) { return std::min<qreal>(value, maxH); };
    auto clampV = [&](float value) { return std::min<qreal>(value, maxV); };

    const qreal tlH = clampH(radii.topLeft.horizontal);
    const qreal tlV = clampV(radii.topLeft.vertical);
    const qreal trH = clampH(radii.topRight.horizontal);
    const qreal trV = clampV(radii.topRight.vertical);
    const qreal brH = clampH(radii.bottomRight.horizontal);
    const qreal brV = clampV(radii.bottomRight.vertical);
    const qreal blH = clampH(radii.bottomLeft.horizontal);
    const qreal blV = clampV(radii.bottomLeft.vertical);

    path.moveTo(rect.left() + tlH, rect.top());
    path.lineTo(rect.right() - trH, rect.top());
    path.arcTo(QRectF(rect.right() - 2 * trH, rect.top(), 2 * trH, 2 * trV), 90, -90);
    path.lineTo(rect.right(), rect.bottom() - brV);
    path.arcTo(QRectF(rect.right() - 2 * brH, rect.bottom() - 2 * brV, 2 * brH, 2 * brV), 0, -90);
    path.lineTo(rect.left() + blH, rect.bottom());
    path.arcTo(QRectF(rect.left(), rect.bottom() - 2 * blV, 2 * blH, 2 * blV), 270, -90);
    path.lineTo(rect.left(), rect.top() + tlV);
    path.arcTo(QRectF(rect.left(), rect.top(), 2 * tlH, 2 * tlV), 180, -90);
    path.closeSubpath();
    return path;
}

}  // namespace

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
    framePosition_ = QPointF(frame.origin.x, frame.origin.y);
    setX(framePosition_.x() + translation_.x());
    setY(framePosition_.y() + translation_.y());
    setWidth(frame.size.width);
    setHeight(frame.size.height);
    setVisible(layoutMetrics.displayType != DisplayType::None);

    // Border widths are resolved against the layout - a percentage needs to know the size -
    // so the metrics have to be recomputed whenever the frame changes.
    backgroundDirty_ = true;
    update();
}

void WebOSView::applyProps(const ViewProps &props) {
    const QColor color = toQColor(props.backgroundColor);
    const BorderMetrics borders = props.resolveBorderMetrics(
            LayoutMetrics{.frame = {.origin = {}, .size = {static_cast<Float>(width()),
                                                           static_cast<Float>(height())}}});

    if (color != backgroundColor_ || borders != borderMetrics_) {
        backgroundColor_ = color;
        borderMetrics_ = borders;
        backgroundDirty_ = true;
        update();
    }

    setOpacity(props.opacity);
    applyTransform(props);

    // overflow: hidden, and only that.
    //
    // A border radius does *not* imply clipping here, though it should: a child painting
    // over a rounded corner squares it off again. Two reasons. Qt clips items to a
    // rectangle - QQuickItem::setClip takes no shape - so the corners would not be
    // rounded anyway; and clipping a rotated item takes Qt 5.12.3 down the stencil path,
    // where it crashes inside QSGBatchRenderer::Renderer::updateStencilClip. Asking for
    // clipping only when the app asked for it keeps that path rare and the failure
    // reachable only by a combination an app chose.
    setClip(props.getClipsContentToBounds());

    // `accessible` is React Native's cross-platform "this is an element a user interacts
    // with", and <Pressable> sets it by default - so an ordinary React Native app becomes
    // navigable by remote without a single webOS-specific prop.
    focusable_ = props.accessible;
}

void WebOSView::applyTransform(const ViewProps &props) {
    // `props.transform.matrix` is *not* the answer: Fabric leaves the transform as a list
    // of unresolved operations, because `translateX: '50%'` cannot become a number until
    // the view has a size. resolveTransform is what turns them into a matrix, and calling
    // it is the platform's job - the same shape as resolveBorderMetrics.
    const auto resolved = props.resolveTransform(
            LayoutMetrics{.frame = {.origin = {}, .size = {static_cast<Float>(width()),
                                                           static_cast<Float>(height())}}});

    // Column-major, the same order OpenGL and CSS use:
    //   [0] [4] [8]  [12]      m0 m4 are the x axis, m1 m5 the y axis,
    //   [1] [5] [9]  [13]      m12 m13 the translation.
    //   [2] [6] [10] [14]
    //   [3] [7] [11] [15]
    const auto &m = resolved.matrix;

    const qreal scaleX = std::hypot(m[0], m[1]);
    const qreal scaleY = std::hypot(m[4], m[5]);
    // A rotation about z is all that survives this decomposition; skew and any real 3-D
    // rotation would need QQuickTransform, which Qt keeps in its private headers.
    const qreal rotation = std::atan2(m[1], m[0]) * 180.0 / M_PI;

    translation_ = QPointF(m[12], m[13]);
    setX(framePosition_.x() + translation_.x());
    setY(framePosition_.y() + translation_.y());
    setScale(scaleX == 0 ? 1 : scaleX);
    setRotation(rotation);

    // React Native's default origin is the centre of the view, and QQuickItem has the same
    // default. Anything else is one of nine preset positions here, so a percentage origin
    // that is not 0%, 50% or 100% cannot be expressed.
    setTransformOrigin(QQuickItem::Center);

    // Uniform scaling only: QQuickItem has one scale factor. An app scaling x and y
    // differently gets the x factor, which is wrong but visible - the alternative is
    // ignoring the transform entirely.
    if (!qFuzzyCompare(scaleX == 0 ? 1 : scaleX, scaleY == 0 ? 1 : scaleY)) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            fprintf(stderr, "[view] non-uniform scale is not supported; using the x factor\n");
        }
    }
}

void WebOSView::setEventEmitter(SharedViewEventEmitter eventEmitter) {
    eventEmitter_ = std::move(eventEmitter);
}

void WebOSView::setFocused(bool focused) {
    if (focused_ == focused) {
        return;
    }
    focused_ = focused;
    update();
}

bool WebOSView::needsPaintedBackground() const {
    return anyBorderRadius(borderMetrics_.borderRadii) ||
           anyBorderWidth(borderMetrics_.borderWidths);
}

QImage WebOSView::paintBackground() const {
    QImage image(static_cast<int>(width()), static_cast<int>(height()),
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF bounds(0, 0, width(), height());
    const auto &radii = borderMetrics_.borderRadii;
    const auto &widths = borderMetrics_.borderWidths;

    if (backgroundColor_.alpha() > 0) {
        painter.fillPath(roundedPath(bounds, radii), backgroundColor_);
    }

    // Each edge separately, because React Native allows a different colour and width per
    // side. The common case - one colour, one width - draws as a single stroked path so
    // that the corners are mitred rather than four rectangles overlapping.
    const QColor top = toQColor(borderMetrics_.borderColors.top);
    const bool uniformColor = borderMetrics_.borderColors.top == borderMetrics_.borderColors.bottom &&
                              borderMetrics_.borderColors.top == borderMetrics_.borderColors.left &&
                              borderMetrics_.borderColors.top == borderMetrics_.borderColors.right;
    const bool uniformWidth = widths.top == widths.bottom && widths.top == widths.left &&
                              widths.top == widths.right;

    if (uniformColor && uniformWidth) {
        if (widths.top > 0 && top.alpha() > 0) {
            const qreal inset = widths.top / 2;
            painter.setPen(QPen(top, widths.top));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(roundedPath(bounds.adjusted(inset, inset, -inset, -inset), radii));
        }
    } else {
        // Mixed borders: rectangles per edge. Corners of differing colours meet square
        // rather than mitred, which is what the web does for a solid border anyway.
        struct Edge {
            QRectF rect;
            SharedColor color;
        };
        const Edge edges[4] = {
                // Known limitation, found by RNTester's ActivityIndicator example: these
                // are axis-aligned rectangles, so a border with per-side colours or widths
                // loses its radius. A ring with a transparent top - which is how a spinner
                // is drawn - comes out square. Doing it properly means four arc wedges cut
                // from the rounded path rather than four rectangles.
                {{0, 0, bounds.width(), widths.top}, borderMetrics_.borderColors.top},
                {{0, bounds.height() - widths.bottom, bounds.width(), widths.bottom},
                 borderMetrics_.borderColors.bottom},
                {{0, 0, widths.left, bounds.height()}, borderMetrics_.borderColors.left},
                {{bounds.width() - widths.right, 0, widths.right, bounds.height()},
                 borderMetrics_.borderColors.right}};
        for (const auto &edge : edges) {
            const QColor color = toQColor(edge.color);
            if (edge.rect.width() > 0 && edge.rect.height() > 0 && color.alpha() > 0) {
                painter.fillRect(edge.rect, color);
            }
        }
    }

    return image;
}

void WebOSView::updateBackground(QSGNode *root) {
    const bool painted = needsPaintedBackground();
    const bool empty = width() <= 0 || height() <= 0 ||
                       (backgroundColor_.alpha() == 0 && !painted);

    // A change of kind means a different node class, so the old one goes.
    if (backgroundNode_ != nullptr && (painted != backgroundIsPainted_ || empty)) {
        root->removeChildNode(backgroundNode_);
        delete backgroundNode_;
        backgroundNode_ = nullptr;
    }
    if (empty) {
        return;
    }

    if (backgroundNode_ == nullptr) {
        // Prepended, so the background is behind whatever a subclass drew.
        backgroundNode_ = painted ? static_cast<QSGNode *>(new QSGSimpleTextureNode())
                                  : static_cast<QSGNode *>(window()->createRectangleNode());
        if (painted) {
            static_cast<QSGSimpleTextureNode *>(backgroundNode_)->setOwnsTexture(true);
        }
        backgroundIsPainted_ = painted;
        backgroundDirty_ = true;
        if (root->firstChild() != nullptr) {
            root->insertChildNodeBefore(backgroundNode_, root->firstChild());
        } else {
            root->appendChildNode(backgroundNode_);
        }
    }

    if (painted) {
        auto *node = static_cast<QSGSimpleTextureNode *>(backgroundNode_);
        if (backgroundDirty_) {
            node->setTexture(window()->createTextureFromImage(paintBackground()));
        }
        node->setRect(boundingRect());
    } else {
        auto *node = static_cast<QSGRectangleNode *>(backgroundNode_);
        node->setRect(boundingRect());
        node->setColor(backgroundColor_);
    }
    backgroundDirty_ = false;
}

void WebOSView::updateFocusRing(QSGNode *root) {
    if (focused_ && focusRing_ == nullptr) {
        // Four thin rectangles rather than a stroked outline, because QSGRectangleNode has
        // no border in Qt 5.12's public API.
        focusRing_ = new QSGNode();
        for (int edge = 0; edge < 4; ++edge) {
            focusRing_->appendChildNode(window()->createRectangleNode());
        }
        root->appendChildNode(focusRing_);
    } else if (!focused_ && focusRing_ != nullptr) {
        root->removeChildNode(focusRing_);
        delete focusRing_;
        focusRing_ = nullptr;
    }
    if (focusRing_ == nullptr) {
        return;
    }

    const QRectF bounds = boundingRect();
    const QRectF edges[4] = {
            {bounds.left(), bounds.top(), bounds.width(), kFocusRingWidth},
            {bounds.left(), bounds.bottom() - kFocusRingWidth, bounds.width(), kFocusRingWidth},
            {bounds.left(), bounds.top(), kFocusRingWidth, bounds.height()},
            {bounds.right() - kFocusRingWidth, bounds.top(), kFocusRingWidth, bounds.height()}};
    QSGNode *child = focusRing_->firstChild();
    for (const auto &edge : edges) {
        auto *rectangle = static_cast<QSGRectangleNode *>(child);
        rectangle->setRect(edge);
        rectangle->setColor(kFocusRingColor);
        child = child->nextSibling();
    }
}

void WebOSView::insertContentNode(QSGNode *root, QSGNode *content) {
    // Before the focus ring if there is one, so the ring stays on top; otherwise last,
    // which puts it above the background.
    if (focusRing_ != nullptr) {
        root->insertChildNodeBefore(content, focusRing_);
    } else {
        root->appendChildNode(content);
    }
}

QSGNode *WebOSView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData * /*data*/) {
    // Runs on the render thread with the GUI thread blocked, which is the only moment it
    // is safe to touch both sides.
    nodeWasRebuilt_ = oldNode == nullptr;
    if (nodeWasRebuilt_) {
        backgroundNode_ = nullptr;
        focusRing_ = nullptr;
        backgroundDirty_ = true;
    }

    auto *root = oldNode != nullptr ? oldNode : new QSGNode();
    updateBackground(root);
    updateFocusRing(root);
    return root;
}

}  // namespace facebook::react::webos
