#include "WebOSView.h"

#include "WebOSScrollView.h"

#include <QtCore/QtGlobal>

#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGRectangleNode>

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

    // boxShadow is the CSS-style list. The iOS quartet - shadowColor, shadowOffset,
    // shadowOpacity, shadowRadius - is the older spelling of a single shadow, so it is
    // folded into the same list rather than given a second code path. React Native gives
    // boxShadow precedence when both are set, and so does this.
    //
    // `elevation` is not here because it is not in BaseViewProps: it lives in Android's
    // HostPlatformViewProps and never reaches a C++ renderer on any other platform. An app
    // that wants a shadow on a television writes boxShadow or the iOS props.
    std::vector<BoxShadow> shadows = props.boxShadow;
    if (shadows.empty() && props.shadowOpacity > 0 && props.shadowColor) {
        BoxShadow ios{};
        ios.offsetX = props.shadowOffset.width;
        ios.offsetY = props.shadowOffset.height;
        // CSS blurs over the radius; a standard deviation is half of it. iOS's
        // shadowRadius is already the standard deviation, so it is doubled here to arrive
        // at the same place after the halving below.
        ios.blurRadius = props.shadowRadius * 2;
        ios.spreadDistance = 0;
        auto components = colorComponentsFromColor(props.shadowColor);
        components.alpha *= static_cast<Float>(props.shadowOpacity);
        ios.color = colorFromComponents(components);
        shadows.push_back(ios);
    }
    if (shadows != shadows_) {
        shadows_ = std::move(shadows);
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

    // overflow: hidden - and now it respects the radius.
    //
    // Qt's own clip is a rectangle: QQuickItem::setClip takes no shape, so it squares off
    // any rounded corner, and on a rotated item it stops being an axis-aligned scissor and
    // takes Qt 5.12.3 down the stencil path - where it crashes inside
    // QSGBatchRenderer::Renderer::updateStencilClip, on hardware that has no stencil
    // buffer to begin with.
    //
    // So Qt's clip is used only where it is both correct and cheap: square corners, no
    // rotation, where it is a scissor rectangle and costs nothing. Everything else is
    // masked in the fragment shader instead, by descendants asking this view for its
    // shape. See effectiveClip() below.
    clipsToBounds_ = props.getClipsContentToBounds();
    const bool rotated = !qFuzzyIsNull(rotation());
    setClip(clipsToBounds_ && !anyBorderRadius(borderMetrics_.borderRadii) && !rotated);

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

bool WebOSView::needsDecorationMaterial() const {
    return anyBorderRadius(borderMetrics_.borderRadii) ||
           anyBorderWidth(borderMetrics_.borderWidths);
}

DecorationState WebOSView::decorationState() const {
    DecorationState state;
    state.clipped = effectiveClip(state.clip);
    state.width = static_cast<float>(width());
    state.height = static_cast<float>(height());

    const QRectF bounds(0, 0, width(), height());
    const auto &radii = borderMetrics_.borderRadii;
    const auto &widths = borderMetrics_.borderWidths;

    auto fill = [](float (&h)[4], float (&v)[4], const BorderRadii &r) {
        h[0] = r.topLeft.horizontal;     v[0] = r.topLeft.vertical;
        h[1] = r.topRight.horizontal;    v[1] = r.topRight.vertical;
        h[2] = r.bottomRight.horizontal; v[2] = r.bottomRight.vertical;
        h[3] = r.bottomLeft.horizontal;  v[3] = r.bottomLeft.vertical;
    };
    fill(state.radiiH, state.radiiV, radii);

    const QRectF inner = bounds.adjusted(widths.left, widths.top, -widths.right,
                                         -widths.bottom);
    state.innerX = static_cast<float>(inner.x());
    state.innerY = static_cast<float>(inner.y());
    state.innerWidth = static_cast<float>(std::max<qreal>(0, inner.width()));
    state.innerHeight = static_cast<float>(std::max<qreal>(0, inner.height()));
    fill(state.innerRadiiH, state.innerRadiiV, innerRadii(radii, widths));

    state.background = backgroundColor_;
    state.borderColors[0] = toQColor(borderMetrics_.borderColors.top);
    state.borderColors[1] = toQColor(borderMetrics_.borderColors.right);
    state.borderColors[2] = toQColor(borderMetrics_.borderColors.bottom);
    state.borderColors[3] = toQColor(borderMetrics_.borderColors.left);

    const bool uniformColor =
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.bottom &&
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.left &&
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.right;
    state.uniformBorderColor = uniformColor;

    // Where the mitres cross, which is what divides the ring into four wedges that tile it
    // exactly. Only meaningful when the sides differ, but cheap enough to always compute.
    //
    // A mitre runs from a corner of the box *through* the matching corner of the hole -
    // that is the line along which two colours meet - and two adjacent mitres are cut off
    // where they cross. Both halves of that matter, and each was wrong once in the painter
    // version this replaces: stopping a wedge at the hole's corner leaves the parts of the
    // ring nearest the diagonals unpainted, and letting it run past the crossing makes
    // wedges overlap so that whichever side drew last simply covered the others.
    const QPointF centre = bounds.center();
    auto direction = [&centre](const QPointF &corner, const QPointF &towards) {
        QPointF d = towards - corner;
        if (qFuzzyIsNull(d.x()) && qFuzzyIsNull(d.y())) {
            // No border on either side of this corner, so there is no mitre to follow.
            d = centre - corner;
        }
        return d;
    };
    // Parallel is possible only in degenerate geometry, and the middle is the right answer
    // there anyway.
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

    const QPointF apexes[4] = {
            meeting(bounds.topLeft(), dTL, bounds.topRight(), dTR),
            meeting(bounds.topRight(), dTR, bounds.bottomRight(), dBR),
            meeting(bounds.bottomRight(), dBR, bounds.bottomLeft(), dBL),
            meeting(bounds.bottomLeft(), dBL, bounds.topLeft(), dTL)};
    for (int i = 0; i < 4; ++i) {
        state.apex[i][0] = static_cast<float>(apexes[i].x());
        state.apex[i][1] = static_cast<float>(apexes[i].y());
    }
    return state;
}

// The nearest ancestor that clips to a rounded shape, expressed in this view's own
// coordinates.
//
// Only the nearest one: nesting two rounded clips is rare, and honouring both would mean
// either a second set of uniforms or intersecting two distance fields, neither of which has
// earned its cost yet. A rotated ancestor is approximated by the bounding box of its mapped
// rectangle, which is what mapRectFromItem gives; that is wrong for a rotated rounded clip
// and right for every other case.
bool WebOSView::effectiveClip(RoundedRect &out) const {
    for (QQuickItem *ancestor = parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        // dynamic_cast rather than qobject_cast: WebOSView has no Q_OBJECT of its own, so
        // it shares QQuickItem's metaobject and qobject_cast would match every item.
        const auto *view = dynamic_cast<const WebOSView *>(ancestor);
        if (view == nullptr || !view->clipsToBounds_) {
            continue;
        }
        if (!anyBorderRadius(view->borderMetrics_.borderRadii)) {
            // Square corners are already handled by Qt's scissor, and cost nothing there.
            return false;
        }
        // The padding box, not the border box: `overflow` clips inside the border, which
        // is what leaves a border on a clipping container visible instead of letting the
        // content paint over it. Same rule as CSS, and the same inner radii the border's
        // own inside edge uses, so the two line up exactly.
        const auto &widths = view->borderMetrics_.borderWidths;
        const QRectF padding = view->boundingRect().adjusted(widths.left, widths.top,
                                                             -widths.right, -widths.bottom);
        const QRectF local = mapRectFromItem(view, padding);
        out = roundedRectFrom(local, innerRadii(view->borderMetrics_.borderRadii, widths));
        return !out.isEmpty();
    }
    return false;
}

std::vector<ShadowState> WebOSView::shadowStates() const {
    std::vector<ShadowState> out;
    if (shadows_.empty() || width() <= 0 || height() <= 0) {
        return out;
    }

    const QRectF bounds(0, 0, width(), height());
    const BorderRadii &radii = borderMetrics_.borderRadii;
    RoundedRect ancestor;
    const bool clipped = effectiveClip(ancestor);

    out.reserve(shadows_.size());
    for (const BoxShadow &shadow : shadows_) {
        const QColor colour = toQColor(shadow.color);
        if (colour.alpha() == 0) {
            continue;
        }
        ShadowState state;
        // CSS blurs over the radius, and a Gaussian standard deviation is half of it.
        state.sigma = static_cast<float>(shadow.blurRadius) * 0.5f;
        state.color = colour;
        state.inset = shadow.inset;
        state.clipped = clipped;
        state.clip = ancestor;
        state.outline = roundedRectFrom(bounds, radii);

        // An outer shadow grows by the spread; an inset one shrinks by it, because it is
        // the hole that is being shrunk rather than the shape.
        const qreal grow = shadow.inset ? -shadow.spreadDistance : shadow.spreadDistance;
        const QRectF shape = bounds.translated(shadow.offsetX, shadow.offsetY)
                                     .adjusted(-grow, -grow, grow, grow);
        // The corner radius follows the spread: a shape grown by n has corners n larger,
        // which is what keeps a spread shadow parallel to the edge it came from.
        BorderRadii grown = radii;
        auto adjust = [grow](CornerRadii corner) {
            return CornerRadii{std::max(0.0f, corner.horizontal + static_cast<float>(grow)),
                               std::max(0.0f, corner.vertical + static_cast<float>(grow))};
        };
        grown.topLeft = adjust(radii.topLeft);
        grown.topRight = adjust(radii.topRight);
        grown.bottomRight = adjust(radii.bottomRight);
        grown.bottomLeft = adjust(radii.bottomLeft);
        state.shape = roundedRectFrom(shape, grown);
        if (state.shape.isEmpty()) {
            continue;
        }
        out.push_back(state);
    }
    return out;
}

void WebOSView::updateShadows(QSGNode *root) {
    const std::vector<ShadowState> states = shadowStates();

    // The node count only changes when the style does, so this rebuilds rather than
    // trying to reconcile: a view with shadows at all is uncommon, and one whose number of
    // shadows changes is rarer still.
    if (states.size() != shadowNodes_.size()) {
        for (QSGGeometryNode *node : shadowNodes_) {
            root->removeChildNode(node);
            delete node;
        }
        shadowNodes_.clear();
        shadowMaterials_.clear();
        for (size_t i = 0; i < states.size(); ++i) {
            auto *node = new QSGGeometryNode();
            auto *geometry = new QSGGeometry(shadowAttributes(), 4);
            geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            node->setGeometry(geometry);
            node->setFlag(QSGNode::OwnsGeometry, true);
            auto *material = new WebOSShadowMaterial();
            node->setMaterial(material);
            node->setFlag(QSGNode::OwnsMaterial, true);
            shadowNodes_.push_back(node);
            shadowMaterials_.push_back(material);
            // An outer shadow goes behind the background; an inset one goes in front of
            // it, or it would be hidden by the very surface it is supposed to be inside.
            // CSS paints an inset shadow above the background and below the border, and
            // this draws both in one node, so an inset shadow sits over the border too.
            if (states[i].inset) {
                if (backgroundNode_ != nullptr) {
                    root->insertChildNodeAfter(node, backgroundNode_);
                } else if (root->firstChild() != nullptr) {
                    root->insertChildNodeBefore(node, root->firstChild());
                } else {
                    root->appendChildNode(node);
                }
            } else {
                QSGNode *before =
                        backgroundNode_ != nullptr ? backgroundNode_ : root->firstChild();
                if (before != nullptr) {
                    root->insertChildNodeBefore(node, before);
                } else {
                    root->appendChildNode(node);
                }
            }
        }
    }

    for (size_t i = 0; i < states.size(); ++i) {
        const ShadowState &state = states[i];
        QSGGeometryNode *node = shadowNodes_[i];

        // The quad has to cover where the blur reaches, which is about three standard
        // deviations past the shape. An inset shadow never leaves the view, so its quad is
        // just the view.
        QRectF quad(state.shape.x, state.shape.y, state.shape.width, state.shape.height);
        if (state.inset) {
            quad = boundingRect();
        } else {
            const qreal reach = state.sigma * 3 + 2;
            quad = quad.adjusted(-reach, -reach, reach, reach);
        }
        auto *vertices = static_cast<ShadowVertex *>(node->geometry()->vertexData());
        vertices[0].set(static_cast<float>(quad.left()), static_cast<float>(quad.top()));
        vertices[1].set(static_cast<float>(quad.right()), static_cast<float>(quad.top()));
        vertices[2].set(static_cast<float>(quad.left()), static_cast<float>(quad.bottom()));
        vertices[3].set(static_cast<float>(quad.right()), static_cast<float>(quad.bottom()));
        node->markDirty(QSGNode::DirtyGeometry);

        if (state != shadowMaterials_[i]->state()) {
            shadowMaterials_[i]->setState(state);
            node->markDirty(QSGNode::DirtyMaterial);
        }
    }
}

void WebOSView::updateBackground(QSGNode *root) {
    // The state is computed first because whether this needs the material at all depends
    // on part of it: a plain colour with square corners would otherwise be a rectangle
    // node, which has nowhere to put a mask, so a view inside a rounded clipping ancestor
    // has to go through the material even when it has no decoration of its own.
    const DecorationState state = decorationState();
    const bool decorated = needsDecorationMaterial() || state.clipped;
    const bool empty = width() <= 0 || height() <= 0 ||
                       (backgroundColor_.alpha() == 0 && !decorated);

    // A change of kind means a different node class, so the old one goes.
    if (backgroundNode_ != nullptr && (decorated != backgroundIsDecorated_ || empty)) {
        root->removeChildNode(backgroundNode_);
        delete backgroundNode_;
        backgroundNode_ = nullptr;
        backgroundMaterial_ = nullptr;
    }
    if (empty) {
        return;
    }

    if (backgroundNode_ == nullptr) {
        if (decorated) {
            auto *node = new QSGGeometryNode();
            auto *geometry =
                    new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4);
            geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            node->setGeometry(geometry);
            node->setFlag(QSGNode::OwnsGeometry, true);
            backgroundMaterial_ = new WebOSDecorationMaterial();
            node->setMaterial(backgroundMaterial_);
            node->setFlag(QSGNode::OwnsMaterial, true);
            backgroundNode_ = node;
        } else {
            // A plain colour with square corners is a rectangle node, which the renderer
            // batches with every other rectangle in the scene. There is no reason to run a
            // distance field over it.
            backgroundNode_ = window()->createRectangleNode();
        }
        backgroundIsDecorated_ = decorated;
        backgroundDirty_ = true;
        // Prepended, so the background is behind whatever a subclass drew.
        if (root->firstChild() != nullptr) {
            root->insertChildNodeBefore(backgroundNode_, root->firstChild());
        } else {
            root->appendChildNode(backgroundNode_);
        }
    }

    if (decorated) {
        auto *node = static_cast<QSGGeometryNode *>(backgroundNode_);

        // A pixel of slack all round. The shape is inside the item's rectangle and its edge
        // is antialiased over about a pixel, so a quad cut exactly to the bounds would clip
        // the outer half of that fringe and leave the corners looking bitten.
        const QRectF quad = boundingRect().adjusted(-1, -1, 1, 1);
        // Position and local position are the same numbers here, but they must be two
        // attributes: the renderer rewrites positions when it merges batches, and the
        // distance field needs the ones it did not touch.
        auto *points = node->geometry()->vertexDataAsTexturedPoint2D();
        const float l = static_cast<float>(quad.left());
        const float t = static_cast<float>(quad.top());
        const float r = static_cast<float>(quad.right());
        const float b = static_cast<float>(quad.bottom());
        points[0].set(l, t, l, t);
        points[1].set(r, t, r, t);
        points[2].set(l, b, l, b);
        points[3].set(r, b, r, b);
        node->markDirty(QSGNode::DirtyGeometry);

        if (backgroundDirty_ || state != backgroundMaterial_->state()) {
            backgroundMaterial_->setState(state);
            node->markDirty(QSGNode::DirtyMaterial);
        }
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
        shadowNodes_.clear();
        shadowMaterials_.clear();
        backgroundNode_ = nullptr;
        // With the node goes the material it owned, so this must go too - it is read
        // below to decide whether the decoration changed.
        backgroundMaterial_ = nullptr;
        focusRing_ = nullptr;
        backgroundDirty_ = true;
    }

    auto *root = oldNode != nullptr ? oldNode : new QSGNode();
    // Background first, so that updateShadows has a node to insert itself in front of.
    // Both prepend, so doing it the other way round puts the background in front of its
    // own shadows.
    updateBackground(root);
    updateShadows(root);
    updateFocusRing(root);
    return root;
}

}  // namespace facebook::react::webos
