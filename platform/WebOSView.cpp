#include "WebOSView.h"

#include "WebOSScrollView.h"

#include <QtCore/QtGlobal>

#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGRectangleNode>
#include <QtQuick/QSGSimpleTextureNode>

#include <react/renderer/components/view/TouchEventEmitter.h>
#include <chrono>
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

// The hole a border leaves: the rectangle inside it, with each corner's radius reduced by
// the border that runs along it. A corner whose radius is smaller than its border collapses
// to a right angle, which is what a browser draws too.
BorderRadii innerRadii(const BorderRadii &radii, const BorderWidths &widths) {
    auto shrink = [](float radius, float width) {
        return std::max(0.0f, radius - width);
    };
    BorderRadii inner{};
    inner.topLeft = {shrink(radii.topLeft.horizontal, widths.left),
                     shrink(radii.topLeft.vertical, widths.top)};
    inner.topRight = {shrink(radii.topRight.horizontal, widths.right),
                      shrink(radii.topRight.vertical, widths.top)};
    inner.bottomRight = {shrink(radii.bottomRight.horizontal, widths.right),
                         shrink(radii.bottomRight.vertical, widths.bottom)};
    inner.bottomLeft = {shrink(radii.bottomLeft.horizontal, widths.left),
                        shrink(radii.bottomLeft.vertical, widths.bottom)};
    return inner;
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
    // Whether this item is a pointer target is decided per view by applyProps, from
    // `pointerEvents`. Accepting unconditionally is what made a full-window overlay - the
    // development bundle mounts one over everything - swallow every press in the app.
    setAcceptedMouseButtons(Qt::LeftButton);
}

// One touch, at a point in this item's own coordinates.
//
// The three phases differ only in which lists the touch appears in, and React is strict
// about it: `touches` is what is still on the glass, so it is empty once this one has
// lifted and only `changedTouches` carries it. Repeating the down payload on the up event
// tells React a touch is still active when none is, and its own bookkeeping then says
// "Cannot find single active touch" and leaves the responder holding a touch that never
// ends.
void WebOSView::emitTouch(const QPointF &local, TouchPhase phase) {
    if (!eventEmitter_) {
        return;
    }

    const QPointF page = mapToScene(local);
    Touch touch{};
    touch.identifier = 0;
    touch.target = tag_;
    touch.offsetPoint = {static_cast<Float>(local.x()), static_cast<Float>(local.y())};
    touch.pagePoint = {static_cast<Float>(page.x()), static_cast<Float>(page.y())};
    touch.screenPoint = touch.pagePoint;
    // React's touch history is keyed on this, and two events sharing a timestamp of zero
    // are indistinguishable to anything measuring a tap's duration.
    touch.timestamp = static_cast<Float>(
            std::chrono::duration_cast<std::chrono::duration<double>>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
    // The one JavaScript actually receives. `timestamp` above is deprecated and in
    // seconds; BaseTouch serialises `timeStamp` instead, as a DOM high-resolution
    // timestamp in milliseconds. Leaving it default-constructed gave every touch the same
    // time, so PanResponder's dt was zero and its velocities came out as infinity - which
    // is why a swipeable card threw itself off the screen on the smallest drag.
    touch.timeStamp = HighResTimeStamp::now();

    TouchEvent event{};
    event.changedTouches = {touch};
    if (phase != TouchPhase::End && phase != TouchPhase::Cancel) {
        event.touches = {touch};
        event.targetTouches = {touch};
    }

    switch (phase) {
        case TouchPhase::Start: eventEmitter_->onTouchStart(event); break;
        case TouchPhase::Move: eventEmitter_->onTouchMove(event); break;
        case TouchPhase::End: eventEmitter_->onTouchEnd(event); break;
        case TouchPhase::Cancel: eventEmitter_->onTouchCancel(event); break;
    }
}

WebOSScrollView *WebOSView::scrollAncestor() const {
    for (QQuickItem *item = parentItem(); item != nullptr; item = item->parentItem()) {
        if (auto *scroll = dynamic_cast<WebOSScrollView *>(item)) {
            return scroll;
        }
    }
    return nullptr;
}

void WebOSView::mousePressEvent(QMouseEvent *event) {
    lastTouchPoint_ = event->localPos();
    pressScenePoint_ = mapToScene(lastTouchPoint_);
    draggingToScroll_ = false;
    touchActive_ = true;
    emitTouch(lastTouchPoint_, TouchPhase::Start);
    event->accept();
}

void WebOSView::mouseMoveEvent(QMouseEvent *event) {
    lastTouchPoint_ = event->localPos();

    // Offer the gesture upwards before treating it as a touch. A scrolling ancestor takes
    // it once the pointer has travelled far enough, and taking it means grabbing the
    // mouse - which reaches this view as an ungrab, and so cancels the touch that was
    // begun on press. Nothing more is sent from here after that.
    if (!draggingToScroll_) {
        if (auto *scroll = scrollAncestor()) {
            if (scroll->offerDrag(pressScenePoint_, mapToScene(lastTouchPoint_))) {
                draggingToScroll_ = true;
                event->accept();
                return;
            }
        }
    }

    emitTouch(lastTouchPoint_, TouchPhase::Move);
    event->accept();
}

void WebOSView::mouseReleaseEvent(QMouseEvent *event) {
    lastTouchPoint_ = event->localPos();
    // Cleared before emitting, so the ungrab that Qt sends straight afterwards knows the
    // touch is already finished.
    touchActive_ = false;
    emitTouch(lastTouchPoint_, TouchPhase::End);
    event->accept();
}

// Ungrab arrives without a position, so the last one seen is the honest answer.
//
// Only when a touch is still in flight. Qt drops the implicit grab after an ordinary
// release as well, and cancelling a touch that has already ended makes React count one
// more ending than it ever saw begin: "Ended a touch event which was not counted in
// `trackedTouchCount`".
void WebOSView::mouseUngrabEvent() {
    if (touchActive_) {
        touchActive_ = false;
        emitTouch(lastTouchPoint_, TouchPhase::Cancel);
    }
    QQuickItem::mouseUngrabEvent();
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

    // Padding and border, already resolved by Yoga. Children are laid out inside them
    // without anyone here doing anything - but a view that paints its own content, a text
    // input above all, has to inset that content itself or the text sits on the border.
    contentInsets_ = QMarginsF(layoutMetrics.contentInsets.left, layoutMetrics.contentInsets.top,
                               layoutMetrics.contentInsets.right,
                               layoutMetrics.contentInsets.bottom);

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

    // pointerEvents, which nothing here honoured. React Native uses a full-window view
    // with `box-none` to lay things over an app - the development bundle mounts one - and
    // treating that as an ordinary target meant it took every press in the window and the
    // views underneath, list rows included, never saw one.
    //
    //   auto      this view and its children are targets
    //   box-none  not this view, but its children are
    //   box-only  this view, but not its children
    //   none      neither
    //
    // Qt has no per-item "children only" flag, so the two that exclude children use
    // setEnabled, which excludes a whole subtree from input and is exactly that meaning.
    switch (props.pointerEvents) {
        case PointerEventsMode::Auto:
            setAcceptedMouseButtons(Qt::LeftButton);
            setEnabled(true);
            break;
        case PointerEventsMode::BoxNone:
            setAcceptedMouseButtons(Qt::NoButton);
            setEnabled(true);
            break;
        case PointerEventsMode::BoxOnly:
            setAcceptedMouseButtons(Qt::LeftButton);
            setEnabled(true);
            break;
        case PointerEventsMode::None:
            setAcceptedMouseButtons(Qt::NoButton);
            setEnabled(false);
            break;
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
        // Mixed borders: a ring, cut into four.
        //
        // The ring is the rounded outline minus the rounded hole inside it, so the radii
        // survive. Each side is then that ring intersected with a trapezium running from
        // two outer corners to the two inner ones, which both divides the ring where the
        // colours change and mitres the corners where they meet - the same construction a
        // browser uses.
        //
        // Rectangles per edge would be simpler and were what this did until RNTester's
        // ActivityIndicator example showed what it costs: that example draws a ring with
        // `borderTopColor: transparent` to make a spinner, and rectangles turned it into a
        // square with a gap in it.
        const QRectF inner = bounds.adjusted(widths.left, widths.top, -widths.right,
                                             -widths.bottom);
        QPainterPath ring = roundedPath(bounds, radii);
        if (inner.isValid()) {
            ring = ring.subtracted(roundedPath(inner, innerRadii(radii, widths)));
        }

        // Each side is the ring between two mitres. A mitre runs from a corner of the box
        // *through* the matching corner of the hole - that is the line along which two
        // colours meet - and the two mitres of one side are cut off where they cross, so
        // the four wedges tile the box exactly: no overlap, and nothing left over.
        //
        // Both halves of that matter, and each was wrong once. Stopping a wedge at the
        // hole's corner leaves the parts of the ring nearest the diagonals unpainted, which
        // on a circle is a ring with pieces missing. Letting it run past the crossing makes
        // the wedges overlap, and then the side drawn last simply covers the others.
        const QPointF centre = bounds.center();
        auto direction = [&centre](const QPointF &corner, const QPointF &towards) {
            QPointF d = towards - corner;
            if (qFuzzyIsNull(d.x()) && qFuzzyIsNull(d.y())) {
                // No border on either side of this corner, so there is no mitre to follow.
                d = centre - corner;
            }
            return d;
        };
        // Where two mitres cross. Parallel is possible only in degenerate geometry, and the
        // middle is the right answer there anyway.
        auto meeting = [&centre](const QPointF &a, const QPointF &da, const QPointF &b,
                                 const QPointF &db) {
            const qreal denominator = da.x() * db.y() - da.y() * db.x();
            if (qFuzzyIsNull(denominator)) {
                return centre;
            }
            const QPointF delta = b - a;
            const qreal t = (delta.x() * db.y() - delta.y() * db.x()) / denominator;
            return a + da * t;
        };

        const QPointF dTL = direction(bounds.topLeft(), inner.topLeft());
        const QPointF dTR = direction(bounds.topRight(), inner.topRight());
        const QPointF dBR = direction(bounds.bottomRight(), inner.bottomRight());
        const QPointF dBL = direction(bounds.bottomLeft(), inner.bottomLeft());

        const QPointF topApex = meeting(bounds.topLeft(), dTL, bounds.topRight(), dTR);
        const QPointF rightApex = meeting(bounds.topRight(), dTR, bounds.bottomRight(), dBR);
        const QPointF bottomApex =
                meeting(bounds.bottomRight(), dBR, bounds.bottomLeft(), dBL);
        const QPointF leftApex = meeting(bounds.bottomLeft(), dBL, bounds.topLeft(), dTL);

        struct Side {
            QPolygonF wedge;
            SharedColor color;
        };
        const Side sides[4] = {
                {QPolygonF({bounds.topLeft(), bounds.topRight(), topApex}),
                 borderMetrics_.borderColors.top},
                {QPolygonF({bounds.topRight(), bounds.bottomRight(), rightApex}),
                 borderMetrics_.borderColors.right},
                {QPolygonF({bounds.bottomRight(), bounds.bottomLeft(), bottomApex}),
                 borderMetrics_.borderColors.bottom},
                {QPolygonF({bounds.bottomLeft(), bounds.topLeft(), leftApex}),
                 borderMetrics_.borderColors.left}};

        for (const auto &side : sides) {
            const QColor color = toQColor(side.color);
            if (color.alpha() == 0) {
                continue;
            }
            // Grown by a hair about its own middle, so that neighbouring wedges overlap
            // instead of merely touching. Two antialiased fills that share an edge each
            // cover it partly and leave a faint line of background showing through - most
            // obvious where a side meets one of its own colour, which should be seamless.
            // The ring clips the growth outward, so the only thing it changes is the seam.
            QPolygonF grown = side.wedge;
            QPointF middle;
            for (const QPointF &point : grown) {
                middle += point;
            }
            middle /= grown.size();
            for (QPointF &point : grown) {
                const QPointF offset = point - middle;
                const qreal length = std::hypot(offset.x(), offset.y());
                if (!qFuzzyIsNull(length)) {
                    point += offset * (0.75 / length);
                }
            }

            QPainterPath wedge;
            wedge.addPolygon(grown);
            painter.fillPath(ring.intersected(wedge), color);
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
