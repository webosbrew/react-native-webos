#include "WebOSView.h"

#include "FocusManager.h"

#include "WebOSDefaults.h"

#include "WebOSScrollView.h"

#include <glog/logging.h>

#include <QtCore/QtGlobal>

#include <QtQuick/QQuickWindow>
#include <QtCore/QMetaProperty>
#include <QtCore/QVariant>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGFlatColorMaterial>
#include <QtQuick/QSGTransformNode>

#include <react/renderer/components/view/TouchEventEmitter.h>
#include <chrono>
#include <react/renderer/graphics/ColorComponents.h>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <array>
#include <string>
#include <utility>

namespace facebook::react::webos {

namespace defaults = facebook::react::webos::defaults;

namespace {

// White, four pixels: a viewer three metres from the screen needs to see where the remote
// is pointing even when the app forgets to style its focused state.
constexpr qreal kFocusRingWidth = defaults::kFocusRingWidth;
const QColor kFocusRingColor = defaults::kFocusRing;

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

    const QPointF page = mirrorAwareScene(local);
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
    // The pointer moves the highlight, and it does so BEFORE the touch is delivered so
    // that the focus event an app sees arrives in the same order it would from the remote
    // (#23). Activation by pointer goes through the responder system and activation by OK
    // goes through FocusManager, and only the second used to know where the highlight was
    // - so a viewer who clicked three things with the Magic Remote and then pressed Down
    // moved from wherever the arrows had abandoned it. On LG hardware the pointing remote
    // is the flagship input, not a fallback.
    //
    // A HOVER deliberately does not do this, which is the question the issue recorded as
    // undecided. Four reasons, in order of weight:
    //
    //   1. Focus here fires onFocus/onBlur into the app and calls revealInAncestors, which
    //      SCROLLS every container between the view and the root. A pointer passing over a
    //      rail on its way somewhere else would scroll it under the viewer's hand. That is
    //      a visible misbehaviour, not a theoretical one.
    //   2. The Magic Remote's cursor auto-hides after a few seconds of stillness. With
    //      hover-focus, waving the remote while looking at something else drags the
    //      highlight and then abandons it wherever the cursor vanished - which is the very
    //      complaint this issue is about, re-created by the other input.
    //   3. Android TV, which this port follows for key dispatch and for the shadow model,
    //      moves focus on click rather than on hover. webOS' own shells do move a spotlight
    //      on hover, but Enact's spotlight is not React Native's focus and does not run an
    //      app's onFocus handlers.
    //   4. It is the reversible choice. Click-only can be extended to hover later; an app
    //      ecosystem written against hover-focus cannot have it taken away.
    //
    // There is a cost argument too: hover needs setAcceptHoverEvents on every view, which
    // makes Qt deliver an event to every item under the cursor on every mouse move, on a
    // television SoC.
    if (auto *focus = FocusManager::active()) {
        focus->pointerPressed(tag_);
    }

    lastTouchPoint_ = mirrorAwareLocal(event->localPos());
    pressScenePoint_ = mirrorAwareScene(lastTouchPoint_);
    draggingToScroll_ = false;
    touchActive_ = true;
    emitTouch(lastTouchPoint_, TouchPhase::Start);
    event->accept();
}

void WebOSView::mouseMoveEvent(QMouseEvent *event) {
    lastTouchPoint_ = mirrorAwareLocal(event->localPos());

    // Offer the gesture upwards before treating it as a touch. A scrolling ancestor takes
    // it once the pointer has travelled far enough, and taking it means grabbing the
    // mouse - which reaches this view as an ungrab, and so cancels the touch that was
    // begun on press. Nothing more is sent from here after that.
    if (!draggingToScroll_) {
        if (auto *scroll = scrollAncestor()) {
            if (scroll->offerDrag(pressScenePoint_, mirrorAwareScene(lastTouchPoint_))) {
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
    lastTouchPoint_ = mirrorAwareLocal(event->localPos());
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

    // WHICH WAY THIS VIEW READS, kept because nothing else will remember it.
    //
    // Yoga has already resolved `direction` down the whole tree (yoga/node/Node.cpp
    // resolveDirection), so this is RightToLeft for every view inside an rtl container
    // whether or not that container is itself a mounted item - and view flattening means
    // it frequently is not: a <View style={{direction:'rtl', flexDirection:'row'}}> forms
    // no stacking context, so its children arrive as SIBLINGS of everything else under the
    // root and there is no rtl ancestor left to ask. Storing the resolved value per view is
    // what makes the answer survive that. It is also the ONLY honest source of a reading
    // direction in this port today: ReactHost.cpp:2325 pins the surface's own
    // LayoutConstraints to LeftToRight, and no I18nManager module is registered, so
    // I18nManager.isRTL is a constant false in JavaScript (issue #41).
    //
    // Undefined is dropped rather than stored. Yoga's conversion produces only the two real
    // directions, so this guards the metrics that never went through Yoga at all - the
    // empty ones a view carries before it has been laid out - which mean "not laid out",
    // not "reads left to right".
    if (layoutMetrics.layoutDirection != LayoutDirection::Undefined) {
        layoutDirection_ = layoutMetrics.layoutDirection;
    }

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

// Moving or resizing an item makes Qt recompute its transform matrix from scratch, which
// throws away the mirror updatePaintNode multiplied into it - and Qt marks the item dirty
// for transform, not for content, so nothing would ask for the mirror back. update() adds
// the content flag, and updateDirtyNode recomputes the matrix before it calls
// updatePaintNode, so the mirror is written on top of the fresh matrix in the same pass.
//
// It matters most for what does not go through applyLayoutMetrics at all: a scrolling
// ancestor moves its content by setting a position directly, and an inverted list is
// exactly a mirror with a scroll view in it.
void WebOSView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickItem::geometryChanged(newGeometry, oldGeometry);
    if (mirrors()) {
        update();
    }
}

void WebOSView::applyProps(const ViewProps &props) {
    // Unset, not transparent: SharedColor is falsy when the app said nothing, which is
    // what lets a control supply its own look without overriding an app that deliberately
    // asked for transparent. See defaultBackgroundColor().
    const QColor color =
            props.backgroundColor ? toQColor(props.backgroundColor) : defaultBackgroundColor();
    BorderMetrics borders = props.resolveBorderMetrics(
            LayoutMetrics{.frame = {.origin = {}, .size = {static_cast<Float>(width()),
                                                           static_cast<Float>(height())}}});
    // Same rule for the corners, and only when every one of them is unset - an app that
    // rounds three corners and squares the fourth meant it.
    if (const float fallbackRadius = defaultBorderRadius();
        fallbackRadius > 0 && !anyBorderRadius(borders.borderRadii)) {
        borders.borderRadii.topLeft = {fallbackRadius, fallbackRadius};
        borders.borderRadii.topRight = {fallbackRadius, fallbackRadius};
        borders.borderRadii.bottomLeft = {fallbackRadius, fallbackRadius};
        borders.borderRadii.bottomRight = {fallbackRadius, fallbackRadius};
    }

    // Any of it changes the shape descendants are masked to: effectiveClip() takes the
    // PADDING box, so the widths matter as much as the radii.
    const bool metricsChanged = borders != borderMetrics_;

    if (color != backgroundColor_ || metricsChanged) {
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
    // filter: the colour transforms compose into one matrix. blur() and dropShadow() are
    // not colour transforms - dropShadow becomes an ordinary shadow below, and blur is
    // handled by <Image> through its own blur pass.
    if (props.filter != filters_) {
        filters_ = props.filter;
        colorFilter_ = ColorFilter(filters_);
        backgroundDirty_ = true;
        // Marked, not freed. applyProps is the GUI thread; a QSGTexture may only be
        // destroyed on the render thread with the context current, so the rebuild is left
        // to updateGradients. Deleting here is what issue #45 was, and deleting the
        // texture out from under a queued batch is separately issue #52.
        gradientRampsDirty_ = true;
        update();
    }

    std::vector<BoxShadow> shadows = props.boxShadow;

    // filter: dropShadow(x y blur color) is a shadow of the element's own shape, which is
    // what boxShadow already draws - so it is folded into the same list rather than given
    // a second implementation. The difference from boxShadow is that its third argument is
    // a standard deviation rather than a CSS blur radius, hence the doubling.
    for (const FilterFunction &filter : filters_) {
        if (filter.type != FilterType::DropShadow) {
            continue;
        }
        if (const auto *params = std::get_if<DropShadowParams>(&filter.parameters)) {
            BoxShadow shadow{};
            shadow.offsetX = params->offsetX;
            shadow.offsetY = params->offsetY;
            shadow.blurRadius = params->standardDeviation * 2;
            shadow.color = params->color;
            shadows.push_back(shadow);
        }
    }
    // elevation is Android's shadow, and it is what a TV app is actually styled against -
    // the sample that exposed this sets elevation AND the iOS quartet on the same view, and
    // Android draws the elevation while ignoring most of the quartet.
    //
    // Only the inputs are kept here. Turning them into shadows happens in shadowStates(),
    // because Android's light is fixed above the TOP OF THE SCREEN and the shadow it casts
    // therefore depends on how far down the screen the view sits - which is not known until
    // the view has been laid out.
    elevation_ = props.elevation;
    elevationShadowColor_ = props.shadowColor;

    // Not when elevation is set: Android draws the elevation and ignores the quartet, and
    // an app that sets both - which is every app styled for Android TV - means the Android
    // look. Without this the quartet fills the list and the elevation path below never runs.
    if (shadows.empty() && props.elevation <= 0 && props.shadowOpacity > 0 && props.shadowColor) {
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

    if (props.backgroundImage != backgroundImages_) {
        backgroundImages_ = props.backgroundImage;
        // The stops changed, so the ramps have to be rebuilt - by updateGradients, on the
        // render thread. See the filter branch above.
        gradientRampsDirty_ = true;
        update();
    }

    // hitSlop widens what counts as a press without touching the layout - the usual reason
    // a small control is hard to hit with a pointer, and on a television the pointer is a
    // Magic Remote wobbling at three metres.
    hitSlop_ = QMarginsF(props.hitSlop.left, props.hitSlop.top, props.hitSlop.right,
                         props.hitSlop.bottom);

    // outline draws outside the border box and takes no space in layout, which is exactly
    // what makes it useful for a focus indicator that must not move anything.
    const QColor outline = toQColor(props.outlineColor);
    const qreal newOutlineWidth = static_cast<qreal>(props.outlineWidth);
    const qreal newOutlineOffset = static_cast<qreal>(props.outlineOffset);
    if (outline != outlineColor_ || !qFuzzyCompare(outlineWidth_ + 1, newOutlineWidth + 1) ||
        !qFuzzyCompare(outlineOffset_ + 1, newOutlineOffset + 1) ||
        props.outlineStyle != outlineStyle_) {
        outlineColor_ = outline;
        outlineWidth_ = newOutlineWidth;
        outlineOffset_ = newOutlineOffset;
        outlineStyle_ = props.outlineStyle;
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
    const bool wasClipping = clipsToBounds_;
    clipsToBounds_ = props.getClipsContentToBounds();
    const bool rotated = !qFuzzyIsNull(rotation());
    setClip(wantsItemClip() && !anyBorderRadius(borderMetrics_.borderRadii) && !rotated);

    // Descendants cached this view's shape when they resolved effectiveClip(), so they have
    // to be asked again when it changes - when this view starts or stops clipping, and when
    // it goes on clipping but to a different shape. Usually a geometry change comes with it
    // and marks children dirty anyway, which is why this has never been visible; `overflow`
    // toggled on its own, or a radius animated at a fixed size, is where it would be.
    if (clipsToBounds_ != wasClipping || (clipsToBounds_ && metricsChanged)) {
        invalidateSubtreeClip();
    }

    // accessibilityViewIsModal: while this is mounted, focus stays inside it. On a
    // television that is the entirety of what modal means - there is no pointer to click
    // outside with, so a dialog that lets the remote wander behind it is simply broken.
    focusIsModal_ = props.accessibilityViewIsModal;

    // mixBlendMode and isolation. Both are inherited down the subtree rather than applied
    // only here, because CSS blends an element together with its descendants - see
    // effectiveBlendMode() and WebOSBlendMode.h.
    if (blendMode_ != props.mixBlendMode || isolates_ != (props.isolation == Isolation::Isolate)) {
        blendMode_ = props.mixBlendMode;
        isolates_ = props.isolation == Isolation::Isolate;
        // Descendants resolved their mode from this one and cached it in a material, so
        // they have to be asked again.
        invalidateSubtreeBlend();
    }

    setLayerEnabled(isolates_);

    // No accessibility bus to publish to: the television has a screen reader - the
    // audioGuidance system setting is on by default - but it reads the system UI and web
    // apps, and there is no AT-SPI and no Qt accessibility plugin on the set for a native
    // app to speak through. So a label is a debugging aid here, printed by focusLog, and
    // honesty about that is better than storing it and implying it is announced.
    accessibilityLabel_ = QString::fromStdString(props.accessibilityLabel);
    testId_ = QString::fromStdString(props.testId);
    // objectName is what external tooling and Qt's own dumps read, so a testID set by an
    // end-to-end test is visible from outside the process.
    setObjectName(testId_);

    // Whether the remote can land here.
    //
    // `focusable`, the same signal react-native-tvos uses, and NOT `accessible` as this
    // port used to. The old rule read well - accessible means "an element a user interacts
    // with", Pressable sets it, so any app was navigable - but it made every accessible
    // view a focus target, and that is a claim this platform is not entitled to make.
    //
    // It broke the moment an app brought its own focus engine. react-tv-space-navigation -
    // which Amazon's official TV sample is built on - wraps content in plain <View>s and
    // moves a highlight of its own in JavaScript. Those views are `accessible`, so we
    // focused them too: two rings on screen, ours moving and the app's frozen, Enter going
    // to whichever the native side believed in. The fix is not to arbitrate between two
    // focus engines but to stop being one uninvited.
    //
    // Nothing is lost for an ordinary app, because the fork already draws this line where
    // it belongs: Pressable and every Touchable set `focusable={focusable !== false &&
    // isTVSelectable !== false}`, so buttons remain focusable with no TV-specific JSX while
    // a bare <View> does not. An app that wants a plain view focusable says focusable.
    bool focusable = props.focusable;

    // A disabled control that still takes focus is worse than one that is skipped: the
    // remote lands on it, nothing happens, and the app reads as broken. Every example in
    // this repository sets accessibilityState, which is how the prop audit found this.
    if (props.accessibilityState && props.accessibilityState->disabled) {
        focusable = false;
    }

    // Hidden from assistive technology means hidden from the remote too - on a television
    // they are the same thing, because the remote IS the pointer.
    if (props.accessibilityElementsHidden ||
        props.importantForAccessibility == ImportantForAccessibility::NoHideDescendants ||
        props.importantForAccessibility == ImportantForAccessibility::No) {
        focusable = false;
    }

    // The role check this replaced is gone with the rule that needed it: a heading marked
    // `accessible` is no longer a focus candidate at all, so there is nothing to exclude.

    // Assigned rather than compared-and-notified: MountingManager already calls
    // FocusManager::viewUpdated after every applyToView, and that is what drops focus from
    // a control which has just become disabled while holding it.
    focusable_ = focusable;

    // react-native-tvos' TV props. They exist on ViewProps only because cmake/flags.cmake
    // defines TARGET_OS_TV, and they reach C++ at all only because js/BaseViewConfig.webos.js
    // names them - a static view config drops anything it does not list, silently.
    //
    // These are an OVERRIDE, not a replacement. Geometry decides where an arrow key goes
    // in every app that says nothing, which is the behaviour a television should have by
    // default; an app that knows better - a rail whose visual order is not its focus
    // order, a control that must hand off to a sibling the geometry would never pick -
    // names a tag and gets exactly that. See FocusManager::handleKey, which consults these
    // before it scores any rectangle.
    nextFocusUp_ = static_cast<Tag>(props.nextFocusUp.value_or(0));
    nextFocusDown_ = static_cast<Tag>(props.nextFocusDown.value_or(0));
    nextFocusLeft_ = static_cast<Tag>(props.nextFocusLeft.value_or(0));
    nextFocusRight_ = static_cast<Tag>(props.nextFocusRight.value_or(0));
    if (props.autoFocus && !autoFocus_) {
        autoFocusHonoured_ = false;
    }
    autoFocus_ = props.autoFocus;
    trapFocusUp_ = props.trapFocusUp;
    trapFocusDown_ = props.trapFocusDown;
    trapFocusLeft_ = props.trapFocusLeft;
    trapFocusRight_ = props.trapFocusRight;
    hasTVPreferredFocus_ = props.hasTVPreferredFocus;
}

Tag WebOSView::nextFocusFor(const std::string &arrowKey) const {
    if (arrowKey == "ArrowUp") return nextFocusUp_;
    if (arrowKey == "ArrowDown") return nextFocusDown_;
    if (arrowKey == "ArrowLeft") return nextFocusLeft_;
    if (arrowKey == "ArrowRight") return nextFocusRight_;
    return 0;
}

bool WebOSView::handleCommand(const std::string &name, const folly::dynamic &args) {
    if (name != "setDestinations") {
        return false;
    }
    // args is the argument list, so the array of tags is args[0]. Written defensively
    // because this comes from JavaScript: TVFocusGuideView maps refs through
    // tagForComponentOrHandle and filters the nulls, but a hand-written caller need not.
    destinations_.clear();
    if (args.isArray() && !args.empty() && args[0].isArray()) {
        for (const auto &entry : args[0]) {
            // isNumber rather than isInt: these arrive as JavaScript numbers, which folly
            // holds as doubles. Testing for an int silently accepted every command and
            // stored nothing from it - the destinations list stayed empty and the guide
            // view stayed unfocusable, which looks exactly like the feature not existing.
            if (entry.isNumber()) {
                destinations_.push_back(static_cast<Tag>(entry.asInt()));
            }
        }
    }
    return true;
}

bool WebOSView::trapsFocusFor(const std::string &arrowKey) const {
    // accessibilityViewIsModal, said in the vocabulary of the trap props rather than as a
    // path of its own. A modal IS a container that focus may not leave in any direction,
    // plus autoFocus so that focus arrives inside it when it appears - and saying it that
    // way means there is one containment mechanism to reason about and to get right,
    // instead of two that were written months apart and only agreed by accident.
    if (focusIsModal_) {
        return true;
    }
    if (arrowKey == "ArrowUp") return trapFocusUp_;
    if (arrowKey == "ArrowDown") return trapFocusDown_;
    if (arrowKey == "ArrowLeft") return trapFocusLeft_;
    if (arrowKey == "ArrowRight") return trapFocusRight_;
    return false;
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

    // The determinant of the 2x2 upper block is the signed area a unit square becomes under
    // this matrix, and its SIGN is the whole reason this is no longer two calls to
    // std::hypot. A rotation and a positive scale preserve orientation and leave it
    // positive; a mirror turns the plane over and makes it negative. std::hypot is a
    // magnitude and cannot see that, which is how `scaleY: -1` used to arrive here as a
    // scale of exactly 1 - an identity transform, so `<FlatList inverted>` rendered in
    // ordinary order with nothing in the log (#11). `scaleX: -1` fared no better: its
    // magnitude is 1 as well, and the sign that was left over came out of atan2(0, -1) as a
    // 180 degree rotation, which turns the content upside down instead of mirroring it.
    //
    // A reflection cannot be left for the rotation term to absorb, however much the
    // arithmetic looks like it might: rotations preserve handedness and reflections reverse
    // it, so no angle is equal to a mirror. It has to come out as a mirror about one axis,
    // and what remains after it does IS a rotation, which QQuickItem::rotation can hold.
    const qreal determinant = m[0] * m[5] - m[4] * m[1];

    // Factored as `scale * rotation * mirror`, with the mirror INNERMOST - applied to a
    // point before anything else. That is not a preference, it is where the mirror ends up:
    // it is applied to this item's scene graph transform node in updatePaintNode, which Qt
    // has already filled in with `translate(x, y) * origin * scale * rotation * -origin`,
    // and post-multiplying puts the mirror on the right of all of it. Factoring it the
    // other way round would give a rotation of the wrong sign for anything that both
    // mirrors and turns.
    //
    // Mirroring about x and mirroring about y differ by a half turn - diag(-1, 1) is
    // diag(1, -1) turned 180 degrees - so either axis can carry any reflection, and the
    // matrix that comes out is the same either way. The axis is chosen to leave the SMALLER
    // rotation behind, so that `scaleY: -1` reads as a vertical mirror and no rotation
    // rather than a horizontal mirror plus a half turn. Identical pixels; but a log line or
    // a debugger then shows something a person can recognise.
    qreal mirrorX = 1;
    qreal mirrorY = 1;
    if (determinant < 0) {
        (m[0] >= 0 ? mirrorY : mirrorX) = -1;
    }

    // With the mirror divided out on the right, the first column of what is left is
    // (mirrorX * m0, mirrorX * m1) - the second column is where the loss goes, and the
    // warning below is what looks at it. Both hypots are still magnitudes, deliberately:
    // the sign lives in the mirror now, so what is left for scale is the length of an axis.
    const qreal scaleX = std::hypot(m[0], m[1]);
    const qreal scaleY = std::hypot(m[4], m[5]);
    // A rotation about z is all that survives this decomposition; skew and any real 3-D
    // rotation would need a full matrix, which is a bigger change than a mirror.
    const qreal rotation = std::atan2(mirrorX * m[1], mirrorX * m[0]) * 180.0 / M_PI;

    translation_ = QPointF(m[12], m[13]);
    setX(framePosition_.x() + translation_.x());
    setY(framePosition_.y() + translation_.y());
    setScale(scaleX == 0 ? 1 : scaleX);
    setRotation(rotation);

    // React Native's default origin is the centre of the view, and QQuickItem has the same
    // default. Anything else is one of nine preset positions here, so a percentage origin
    // that is not 0%, 50% or 100% cannot be expressed.
    setTransformOrigin(QQuickItem::Center);

    if (mirrorX_ != mirrorX || mirrorY_ != mirrorY) {
        mirrorX_ = mirrorX;
        mirrorY_ = mirrorY;
        // The mirror is written into the transform node from updatePaintNode, and nothing
        // else would ask for one: setScale and setRotation mark the item dirty for
        // transform, not for content, and Qt recomputes that matrix without consulting this
        // item at all. See updatePaintNode and geometryChanged, which exist for the same
        // reason.
        update();
    }

    // What the decomposition cannot carry, said out loud.
    //
    // This used to compare the two axis magnitudes, and it was silent on the bug above for
    // the simple reason that a pure flip has magnitude 1 on both axes: the one diagnostic
    // aimed at this code could not see the one thing the code got wrong. Comparing signed
    // factors instead would only move the blind spot - it would fire on every mirror,
    // including the ones that now come out right.
    //
    // So it asks the question directly: rebuild the matrix from what was extracted and
    // compare it with the one that arrived. The first column always agrees, because the
    // rotation and the scale were read from it, so the whole of the loss lands in the
    // second - which the reconstruction puts at `mirror * scale * (-sin, cos)`, and that
    // reduces to the two lines below. Anything that is not a rotation, a mirror, a uniform
    // scale and a translation is caught here: a non-uniform scale, a skew, or the flattened
    // remains of a 3-D rotation. Nothing that IS one of those can trip it, which is the
    // property worth having.
    const qreal expectedM4 = -mirrorX * mirrorY * m[1];
    const qreal expectedM5 = mirrorX * mirrorY * m[0];
    const qreal tolerance = 1e-4 * std::max<qreal>(1.0, std::max(scaleX, scaleY));
    if (std::abs(m[4] - expectedM4) > tolerance || std::abs(m[5] - expectedM5) > tolerance) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            LOG(WARNING) << "[view] transform is not a rotation, mirror, uniform scale "
                            "and translation; the nearest one is drawn instead (the matrix "
                            "y axis is ["
                         << static_cast<double>(m[4]) << " " << static_cast<double>(m[5])
                         << "], the decomposition gives ["
                         << static_cast<double>(expectedM4) << " "
                         << static_cast<double>(expectedM5) << "])";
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
    // A blend mode is the third reason, alongside a radius and a border. The plain path is
    // a QSGGeometryNode with Qt's own QSGFlatColorMaterial, and that material has no idea
    // this port has a blend equation to set - so a square-cornered view with mixBlendMode
    // would draw perfectly normally and look like the prop had been ignored. The first run
    // of the blend example missed this only because every swatch in it had a corner radius.
    return anyBorderRadius(borderMetrics_.borderRadii) ||
           anyBorderWidth(borderMetrics_.borderWidths) ||
           effectiveBlendMode() != BlendMode::Normal;
}

DecorationState WebOSView::decorationState() const {
    DecorationState state;
    state.blend = effectiveBlendMode();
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

    // A colour filter on a solid colour is just a different colour, so it is applied here
    // rather than in the shader. That is what keeps the decoration shader inside its
    // uniform budget while still honouring `filter`.
    state.background = colorFilter_.apply(backgroundColor_);
    state.borderColors[0] = colorFilter_.apply(toQColor(borderMetrics_.borderColors.top));
    state.borderColors[1] = colorFilter_.apply(toQColor(borderMetrics_.borderColors.right));
    state.borderColors[2] = colorFilter_.apply(toQColor(borderMetrics_.borderColors.bottom));
    state.borderColors[3] = colorFilter_.apply(toQColor(borderMetrics_.borderColors.left));

    const bool uniformColor =
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.bottom &&
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.left &&
            borderMetrics_.borderColors.top == borderMetrics_.borderColors.right;
    state.uniformBorderColor = uniformColor;

    // borderStyle: dashed and dotted need to know how far around the outline a fragment
    // lies, which means measuring the perimeter here - the shader has no way to integrate
    // one. Per side in React Native, but a dash pattern that changed halfway round would
    // look like a mistake, so the first side that asks for one decides.
    const auto &styles = borderMetrics_.borderStyles;
    const BorderStyle style = styles.top != BorderStyle::Solid      ? styles.top
                              : styles.right != BorderStyle::Solid  ? styles.right
                              : styles.bottom != BorderStyle::Solid ? styles.bottom
                                                                    : styles.left;
    if (style != BorderStyle::Solid && anyBorderWidth(widths)) {
        state.dashed = true;
        const qreal thickness =
                std::max({widths.top, widths.right, widths.bottom, widths.left});

        auto clampH = [&](float value) { return std::min<qreal>(value, bounds.width() / 2); };
        auto clampV = [&](float value) { return std::min<qreal>(value, bounds.height() / 2); };
        const qreal tlH = clampH(radii.topLeft.horizontal);
        const qreal tlV = clampV(radii.topLeft.vertical);
        const qreal trH = clampH(radii.topRight.horizontal);
        const qreal trV = clampV(radii.topRight.vertical);
        const qreal brH = clampH(radii.bottomRight.horizontal);
        const qreal brV = clampV(radii.bottomRight.vertical);
        const qreal blH = clampH(radii.bottomLeft.horizontal);
        const qreal blV = clampV(radii.bottomLeft.vertical);

        // A quarter of Ramanujan's ellipse perimeter - accurate to a few parts in a
        // million, which is far better than the corner needs and cheaper than an integral.
        auto quarterArc = [](qreal a, qreal b) {
            if (a <= 0 && b <= 0) {
                return qreal(0);
            }
            const qreal h = ((a - b) * (a - b)) / ((a + b) * (a + b));
            const qreal full = M_PI * (a + b) * (1 + (3 * h) / (10 + std::sqrt(4 - 3 * h)));
            return full / 4;
        };

        const qreal top = std::max<qreal>(0, bounds.width() - tlH - trH);
        const qreal right = std::max<qreal>(0, bounds.height() - trV - brV);
        const qreal bottom = std::max<qreal>(0, bounds.width() - brH - blH);
        const qreal left = std::max<qreal>(0, bounds.height() - blV - tlV);
        const qreal segments[8] = {top,    quarterArc(trH, trV), right, quarterArc(brH, brV),
                                   bottom, quarterArc(blH, blV), left,  quarterArc(tlH, tlV)};
        qreal perimeter = 0;
        for (int i = 0; i < 8; ++i) {
            state.segments[i] = static_cast<float>(segments[i]);
            perimeter += segments[i];
        }
        state.perimeter = static_cast<float>(perimeter);

        // CSS proportions: a dash is about three times the border thickness with a gap of
        // two, and a dot is a square of one with a gap of one.
        qreal dash = style == BorderStyle::Dotted ? thickness : thickness * 3;
        qreal gap = style == BorderStyle::Dotted ? thickness : thickness * 2;

        // Rounded so a whole number of patterns fits the perimeter. Without this the last
        // dash before the seam is a different length from every other one, which is the
        // sort of detail that reads as a bug rather than as a style.
        if (perimeter > 0 && dash + gap > 0) {
            const qreal count = std::max<qreal>(1, std::round(perimeter / (dash + gap)));
            const qreal scale = perimeter / (count * (dash + gap));
            dash *= scale;
            gap *= scale;
        }
        state.dashLength = static_cast<float>(dash);
        state.gapLength = static_cast<float>(gap);
    }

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
// Qt asks this for hit testing, and the default is the item's own rectangle. hitSlop makes
// the answer larger without the layout knowing.
QSGGeometryNode *WebOSView::makeRectangleNode() {
    auto *node = new QSGGeometryNode();
    auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 4);
    geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
    node->setGeometry(geometry);
    node->setFlag(QSGNode::OwnsGeometry, true);
    auto *material = new QSGFlatColorMaterial();
    node->setMaterial(material);
    node->setFlag(QSGNode::OwnsMaterial, true);
    return node;
}

void WebOSView::setRectangleNode(QSGGeometryNode *node, const QRectF &rect,
                                 const QColor &colour) {
    auto *material = static_cast<QSGFlatColorMaterial *>(node->material());
    if (material->color() != colour) {
        material->setColor(colour);
        node->markDirty(QSGNode::DirtyMaterial);
    }
    auto *points = node->geometry()->vertexDataAsPoint2D();
    points[0].set(static_cast<float>(rect.left()), static_cast<float>(rect.top()));
    points[1].set(static_cast<float>(rect.right()), static_cast<float>(rect.top()));
    points[2].set(static_cast<float>(rect.left()), static_cast<float>(rect.bottom()));
    points[3].set(static_cast<float>(rect.right()), static_cast<float>(rect.bottom()));
    node->markDirty(QSGNode::DirtyGeometry);
}

// Is anything between this item and the root mirrored?
//
// Walked rather than cached because a mirror can appear or vanish on any re-render, and a
// cached flag would have to be invalidated for a whole subtree every time one did. The walk
// is a few pointer hops on a tree that is tens deep, it happens once per item per pointer
// event and not once per frame, and it stops at the first mirror it finds.
bool WebOSView::anyMirrorInChain() const {
    for (const QQuickItem *item = this; item != nullptr; item = item->parentItem()) {
        const auto *view = dynamic_cast<const WebOSView *>(item);
        if (view != nullptr && view->mirrors()) {
            return true;
        }
    }
    return false;
}

QPointF WebOSView::mirrorParity() const {
    QPointF parity(1, 1);
    for (const QQuickItem *item = this; item != nullptr; item = item->parentItem()) {
        const auto *view = dynamic_cast<const WebOSView *>(item);
        if (view != nullptr) {
            // Two mirrors on one axis cancel, which is not a curiosity: `inverted` puts one
            // on the list and another on every cell, and the cell's contents are the right
            // way up precisely because they do.
            parity = QPointF(parity.x() * view->mirrorX_, parity.y() * view->mirrorY_);
        }
    }
    return parity;
}

QTransform WebOSView::mirrorAwareItemToScene(const QQuickItem *item) {
    QTransform total;
    for (const QQuickItem *node = item; node != nullptr; node = node->parentItem()) {
        QTransform level;
        // The same composition QQuickItemPrivate::itemToParentTransform makes, in the same
        // order. QTransform applies the LAST call first, so this reads inside-out: a point
        // is turned and scaled about the origin, then moved to x, y. The QQuickTransform
        // list is not reproduced because this port never puts anything in it - it cannot,
        // the class is not exported by the Qt on a webOS 2 television.
        level.translate(node->x(), node->y());
        if (node->scale() != 1 || node->rotation() != 0) {
            const QPointF origin = node->transformOriginPoint();
            level.translate(origin.x(), origin.y());
            level.scale(node->scale(), node->scale());
            level.rotate(node->rotation());
            level.translate(-origin.x(), -origin.y());
        }
        // And then the mirror, innermost - applied to a point before any of the above,
        // which is exactly where post-multiplying it onto the transform node puts it.
        const auto *view = dynamic_cast<const WebOSView *>(node);
        if (view != nullptr && view->mirrors()) {
            level.translate(view->width() / 2, view->height() / 2);
            level.scale(view->mirrorX_, view->mirrorY_);
            level.translate(-view->width() / 2, -view->height() / 2);
        }
        // Item first, then its parent, then its parent's parent: QTransform multiplies for
        // row vectors, so `a * b` means a and then b.
        total = total * level;
    }
    return total;
}

// The inverse of mirrorAwareLocal: this item's coordinates back out to the scene.
//
// mapToScene would compose the chain Qt believes in, and a local point that has been
// corrected for the mirror Qt does not know about would come back out on the wrong side of
// it. The two have to agree, or a gesture recogniser comparing a page position against an
// offset one sees them drift, and a drag inside an inverted list scrolls backwards.
//
// Only under a mirror, though: everywhere else mapToScene is Qt's own answer, and
// preferring a reimplementation of it would be a way to be subtly wrong for free.
QPointF WebOSView::mirrorAwareScene(const QPointF &local) const {
    return anyMirrorInChain() ? mirrorAwareItemToScene(this).map(local) : mapToScene(local);
}

QPointF WebOSView::mirrorAwareLocal(const QPointF &qtLocal) const {
    if (!anyMirrorInChain()) {
        return qtLocal;
    }
    // mapToScene is Qt's own chain run forwards, so it undoes exactly the mapping that
    // produced this point - whatever that chain contained, and without assuming this code
    // can reproduce it. The scene position is the fact both sides agree on.
    const QPointF scene = mapToScene(qtLocal);
    bool invertible = false;
    const QTransform inverse = mirrorAwareItemToScene(this).inverted(&invertible);
    // A scale of zero makes the transform singular, and a view scaled to nothing has no
    // point that could be under a finger anyway. Qt's answer is as good as any there.
    return invertible ? inverse.map(scene) : qtLocal;
}

bool WebOSView::contains(const QPointF &point) const {
    // Qt mapped this point down a chain that does not know about mirrors, so under one it
    // names the place a viewer sees this item's reflection rather than the item. This is
    // what decides which view a press lands on, so it is where the mirror has to be undone.
    const QPointF local = mirrorAwareLocal(point);
    if (hitSlop_.isNull()) {
        return QQuickItem::contains(local);
    }
    return QRectF(-hitSlop_.left(), -hitSlop_.top(),
                  width() + hitSlop_.left() + hitSlop_.right(),
                  height() + hitSlop_.top() + hitSlop_.bottom())
            .contains(local);
}

void WebOSView::updateOutline(QSGNode *root) {
    // The focus ring IS an outline, so it is drawn as one - which is what makes it follow
    // the corner radius. It used to be four straight rectangles, because QSGRectangleNode
    // had no border in Qt 5.12's public API, and that left white marks poking out at the
    // corners of anything rounded. This port has had a rounded-rect material for a while;
    // the ring simply never moved onto it.
    //
    // An app that sets its own outline keeps it, because it asked. The focus LIFT in
    // shadowStates() marks the view either way, so focus is never invisible.
    const bool appOutline = outlineWidth_ > 0 && outlineColor_.alpha() > 0;
    const QColor colour = appOutline ? outlineColor_ : defaults::kFocusRing;
    const qreal ringWidth = appOutline ? outlineWidth_ : qreal(defaults::kFocusRingWidth);
    const qreal ringOffset = appOutline ? outlineOffset_ : qreal(0);
    const OutlineStyle ringStyle = appOutline ? outlineStyle_ : OutlineStyle::Solid;

    const bool wanted = (appOutline || focused_) && width() > 0 && height() > 0;
    if (!wanted) {
        if (outlineNode_ != nullptr) {
            root->removeChildNode(outlineNode_);
            delete outlineNode_;
            outlineNode_ = nullptr;
            outlineMaterial_ = nullptr;
        }
        return;
    }

    if (outlineNode_ == nullptr) {
        outlineNode_ = new QSGGeometryNode();
        auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4);
        geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        outlineNode_->setGeometry(geometry);
        outlineNode_->setFlag(QSGNode::OwnsGeometry, true);
        outlineMaterial_ = new WebOSDecorationMaterial();
        outlineNode_->setMaterial(outlineMaterial_);
        outlineNode_->setFlag(QSGNode::OwnsMaterial, true);
        // Appended: an outline is drawn over the content, which is what lets it mark a
        // focused control without the control having to leave room for it.
        root->appendChildNode(outlineNode_);
    }

    // CSS puts the outline outside the border box, offset by outline-offset, and its own
    // width grows outwards from there. The corner radius grows with the box so the outline
    // stays parallel to the edge it is tracing.
    const qreal grow = ringOffset + ringWidth;
    const QRectF box = boundingRect().adjusted(-grow, -grow, grow, grow);

    DecorationState state;
    state.width = static_cast<float>(box.width());
    state.height = static_cast<float>(box.height());
    const auto &radii = borderMetrics_.borderRadii;
    const float bump = static_cast<float>(grow);
    auto grownRadius = [bump](float r) { return r > 0 ? r + bump : 0.0f; };
    const float rh[4] = {grownRadius(radii.topLeft.horizontal),
                         grownRadius(radii.topRight.horizontal),
                         grownRadius(radii.bottomRight.horizontal),
                         grownRadius(radii.bottomLeft.horizontal)};
    const float rv[4] = {grownRadius(radii.topLeft.vertical),
                         grownRadius(radii.topRight.vertical),
                         grownRadius(radii.bottomRight.vertical),
                         grownRadius(radii.bottomLeft.vertical)};
    for (int i = 0; i < 4; ++i) {
        state.radiiH[i] = rh[i];
        state.radiiV[i] = rv[i];
        state.borderColors[i] = colour;
        const float inner = std::max(0.0f, rh[i] - static_cast<float>(ringWidth));
        state.innerRadiiH[i] = inner;
        state.innerRadiiV[i] = std::max(0.0f, rv[i] - static_cast<float>(ringWidth));
    }
    state.uniformBorderColor = true;

    // outlineStyle, through the same perimeter machinery the border uses - an outline is a
    // ring like any other, just a larger one.
    //
    // It does not currently arrive. outlineWidth and outlineColor reach C++ from the same
    // `style` object and outlineStyle does not, coming through as Solid whatever the app
    // sets; ReactNativeStyleAttributes lists it, BaseViewProps parses it on both the
    // convertRawProp and iterator-setter paths, no parse error is logged, and the string is
    // present in the bundle. Adding it to this platform's own view config changes nothing.
    // Kept because borderStyle - the same three values, the same machinery, the same shader
    // variant - does work, so this is one plumbing question away rather than unimplemented.
    if (ringStyle != OutlineStyle::Solid) {
        state.dashed = true;
        auto quarterArc = [](qreal a, qreal b) {
            if (a <= 0 && b <= 0) {
                return qreal(0);
            }
            const qreal h = ((a - b) * (a - b)) / ((a + b) * (a + b));
            return qreal(M_PI * (a + b) * (1 + (3 * h) / (10 + std::sqrt(4 - 3 * h)))) / 4;
        };
        const qreal top = std::max<qreal>(0, box.width() - rh[0] - rh[1]);
        const qreal right = std::max<qreal>(0, box.height() - rv[1] - rv[2]);
        const qreal bottomEdge = std::max<qreal>(0, box.width() - rh[2] - rh[3]);
        const qreal leftEdge = std::max<qreal>(0, box.height() - rv[3] - rv[0]);
        const qreal segments[8] = {top,        quarterArc(rh[1], rv[1]),
                                   right,      quarterArc(rh[2], rv[2]),
                                   bottomEdge, quarterArc(rh[3], rv[3]),
                                   leftEdge,   quarterArc(rh[0], rv[0])};
        qreal perimeter = 0;
        for (int i = 0; i < 8; ++i) {
            state.segments[i] = static_cast<float>(segments[i]);
            perimeter += segments[i];
        }
        state.perimeter = static_cast<float>(perimeter);
        qreal dash = ringStyle == OutlineStyle::Dotted ? ringWidth : ringWidth * 3;
        qreal gap = ringStyle == OutlineStyle::Dotted ? ringWidth : ringWidth * 2;
        if (perimeter > 0 && dash + gap > 0) {
            const qreal count = std::max<qreal>(1, std::round(perimeter / (dash + gap)));
            const qreal scale = perimeter / (count * (dash + gap));
            dash *= scale;
            gap *= scale;
        }
        state.dashLength = static_cast<float>(dash);
        state.gapLength = static_cast<float>(gap);
    }

    state.innerX = static_cast<float>(ringWidth);
    state.innerY = static_cast<float>(ringWidth);
    state.innerWidth = static_cast<float>(std::max(qreal(0), box.width() - 2 * ringWidth));
    state.innerHeight = static_cast<float>(std::max(qreal(0), box.height() - 2 * ringWidth));
    RoundedRect ancestor;
    state.clipped = effectiveClip(ancestor);
    if (state.clipped) {
        // The clip is in this view's coordinates and the outline shader works in the
        // outline box's, so it moves with the box.
        ancestor.x -= static_cast<float>(box.x());
        ancestor.y -= static_cast<float>(box.y());
        state.clip = ancestor;
    }
    if (state != outlineMaterial_->state()) {
        outlineMaterial_->setState(state);
        outlineNode_->markDirty(QSGNode::DirtyMaterial);
    }

    const QRectF quad = box.adjusted(-1, -1, 1, 1);
    auto *points = outlineNode_->geometry()->vertexDataAsTexturedPoint2D();
    const float l = static_cast<float>(quad.left());
    const float t = static_cast<float>(quad.top());
    const float r = static_cast<float>(quad.right());
    const float b = static_cast<float>(quad.bottom());
    const float ox = static_cast<float>(box.left());
    const float oy = static_cast<float>(box.top());
    points[0].set(l, t, l - ox, t - oy);
    points[1].set(r, t, r - ox, t - oy);
    points[2].set(l, b, l - ox, b - oy);
    points[3].set(r, b, r - ox, b - oy);
    outlineNode_->markDirty(QSGNode::DirtyGeometry);
}

void WebOSView::setLayerEnabled(bool enabled) {
    // isolation: isolate, which asks for the subtree to be composited on its own before it
    // reaches the page. Qt already does exactly that - QQuickItem's `layer` renders an item
    // and its children into an FBO and draws the result as a texture - and everything about
    // reaching it from C++ looks shut at first:
    //
    //   - QQuickItemLayer lives in a private header, so it cannot be named.
    //   - The `layer` property is declared with Q_PRIVATE_PROPERTY, so property("layer")
    //     is a real property on QQuickItem's metaobject...
    //   - ...but its type is never registered with the meta-type system. userType() is 0
    //     and QMetaProperty::read() gives up and hands back an invalid QVariant.
    //
    // QMetaObject::metacall is the way through, and it is public API. argv[0] is the raw
    // return slot the property getter writes into, with no QVariant in the middle, so the
    // unregistered type stops mattering. QQuickItemLayer derives from QObject first and
    // singly, so the pointer needs no adjustment, and from there `enabled` is an ordinary
    // bool property set by name.
    //
    // Everything here is resolved by NAME at run time - the property index comes from the
    // metaobject, not from a header - which is what makes this safe across the Qt versions
    // televisions ship, and is exactly what using QSGLayer directly would not be.
    if (!enabled && !layerWasEnabled_) {
        return;  // The common case: no layer was ever asked for, so none has to be made.
    }
    static const int index = QQuickItem::staticMetaObject.indexOfProperty("layer");
    if (index < 0) {
        return;
    }
    QObject *layerObject = nullptr;
    void *argv[] = {&layerObject, nullptr, nullptr};
    QMetaObject::metacall(this, QMetaObject::ReadProperty, index, argv);
    if (layerObject == nullptr) {
        return;
    }
    layerObject->setProperty("enabled", enabled);
    layerWasEnabled_ = enabled;
}

void WebOSView::invalidateSubtreeBlend() {
    // A view with a mode of its own, or one that isolates, ends the inheritance.
    invalidateFrom(this, [](const WebOSView *view) {
        return view->blendMode_ != BlendMode::Normal || view->isolates_;
    });
}

void WebOSView::invalidateSubtreeClip() {
    // A clipping view ends it: everything below resolves effectiveClip() to that view and
    // not to this one, so nothing below it changed. True even when the clipping view has
    // square corners, where effectiveClip() answers "no shader mask" - that answer came
    // from that view too.
    invalidateFrom(this, [](const WebOSView *view) { return view->clipsToBounds_; });
}

BlendMode WebOSView::effectiveBlendMode() const {
    if (blendMode_ != BlendMode::Normal) {
        return blendMode_;
    }
    // Nothing of its own, so take the nearest ancestor's - unless something in between
    // isolates, which is where an inherited mode stops.
    for (QQuickItem *ancestor = parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        const auto *view = dynamic_cast<const WebOSView *>(ancestor);
        if (view == nullptr) {
            continue;
        }
        if (view->blendMode_ != BlendMode::Normal) {
            return view->blendMode_;
        }
        if (view->isolates_) {
            break;
        }
    }
    return BlendMode::Normal;
}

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

namespace {

// CSS colour-stop resolution.
//
// A stop with no position of its own takes one: the first defaults to the start of the
// line, the last to the end, and a run in between is spread evenly across the gap. Then the
// list is forced to be non-decreasing, because CSS says a stop can never move behind the
// one before it - `red 60%, blue 40%` is a hard edge at 60%, not a reversal.
std::vector<std::pair<float, QColor>> resolveStops(const std::vector<ColorStop> &stops,
                                                   float lineLength) {
    std::vector<std::pair<float, QColor>> out;
    out.reserve(stops.size());
    std::vector<bool> known(stops.size(), false);
    for (size_t i = 0; i < stops.size(); ++i) {
        float position = 0;
        switch (stops[i].position.unit) {
            case UnitType::Percent:
                position = stops[i].position.value / 100.0f;
                known[i] = true;
                break;
            case UnitType::Point:
                position = lineLength > 0 ? stops[i].position.value / lineLength : 0;
                known[i] = true;
                break;
            case UnitType::Undefined:
                break;
        }
        out.emplace_back(position, toQColor(stops[i].color));
    }
    if (out.empty()) {
        return out;
    }
    if (!known.front()) {
        out.front().first = 0;
        known.front() = true;
    }
    if (!known.back()) {
        out.back().first = 1;
        known.back() = true;
    }
    for (size_t i = 1; i + 1 < out.size(); ++i) {
        if (known[i]) {
            continue;
        }
        size_t next = i;
        while (next < out.size() && !known[next]) {
            ++next;
        }
        const float from = out[i - 1].first;
        const float to = out[next].first;
        const size_t gap = next - i + 1;
        for (size_t k = i; k < next; ++k) {
            out[k].first = from + (to - from) * static_cast<float>(k - i + 1) /
                                          static_cast<float>(gap);
            known[k] = true;
        }
        i = next - 1;
    }
    for (size_t i = 1; i < out.size(); ++i) {
        out[i].first = std::max(out[i].first, out[i - 1].first);
    }
    return out;
}

// 256 entries, premultiplied - which is both what the scene graph wants and what CSS
// specifies for interpolating stops of differing alpha.
QImage buildRamp(const std::vector<std::pair<float, QColor>> &stops) {
    QImage ramp(256, 1, QImage::Format_ARGB32_Premultiplied);
    if (stops.empty()) {
        ramp.fill(Qt::transparent);
        return ramp;
    }
    auto premultiplied = [](const QColor &c) {
        const float a = static_cast<float>(c.alphaF());
        return std::array<float, 4>{static_cast<float>(c.redF()) * a,
                                    static_cast<float>(c.greenF()) * a,
                                    static_cast<float>(c.blueF()) * a, a};
    };
    size_t segment = 0;
    for (int x = 0; x < 256; ++x) {
        const float t = static_cast<float>(x) / 255.0f;
        while (segment + 1 < stops.size() && stops[segment + 1].first < t) {
            ++segment;
        }
        const auto &a = stops[segment];
        const auto &b = stops[std::min(segment + 1, stops.size() - 1)];
        const float span = b.first - a.first;
        const float k = span > 0 ? std::clamp((t - a.first) / span, 0.0f, 1.0f)
                                 : (t < a.first ? 0.0f : 1.0f);
        const auto ca = premultiplied(a.second);
        const auto cb = premultiplied(b.second);
        auto channel = [&](int i) {
            return static_cast<int>(std::lround((ca[i] + (cb[i] - ca[i]) * k) * 255.0f));
        };
        ramp.setPixel(x, 0, qRgba(channel(0), channel(1), channel(2), channel(3)));
    }
    return ramp;
}

// Where a CSS gradient line starts, and a direction already divided by its length.
//
// Zero degrees points to the top and the angle runs clockwise, so the direction in item
// coordinates - where y grows downward - is (sin, -cos). The line is as long as the box
// measured along it, which is what makes the first and last stop land exactly on the
// corners the gradient is meant to reach.
QVector4D linearGeometry(float degrees, const QSizeF &size, float &lineLength) {
    const float radians = degrees * static_cast<float>(M_PI) / 180.0f;
    const QVector2D direction(std::sin(radians), -std::cos(radians));
    lineLength = std::abs(static_cast<float>(size.width()) * direction.x()) +
                 std::abs(static_cast<float>(size.height()) * direction.y());
    if (lineLength <= 0) {
        lineLength = 1;
    }
    const QVector2D centre(static_cast<float>(size.width()) * 0.5f,
                           static_cast<float>(size.height()) * 0.5f);
    const QVector2D start = centre - direction * (lineLength * 0.5f);
    return QVector4D(start.x(), start.y(), direction.x() / lineLength,
                     direction.y() / lineLength);
}

// A corner keyword is an angle that depends on the box: the gradient line has to be
// perpendicular to the diagonal joining the two neighbouring corners, which puts it at
// atan2(width, height) from vertical.
float keywordAngle(GradientKeyword keyword, const QSizeF &size) {
    const float corner = std::atan2(static_cast<float>(size.width()),
                                    static_cast<float>(size.height())) *
                         180.0f / static_cast<float>(M_PI);
    switch (keyword) {
        case GradientKeyword::ToTopRight:
            return corner;
        case GradientKeyword::ToBottomRight:
            return 180.0f - corner;
        case GradientKeyword::ToBottomLeft:
            return 180.0f + corner;
        case GradientKeyword::ToTopLeft:
            return 360.0f - corner;
    }
    return 180.0f;
}

}  // namespace

// Android's shadow rig, in this platform's pixels.
//
// The framework fixes a spot light at (0, 0, 600dp) with an 800dp radius - above the TOP of
// the screen, not above the view - and adds a centred ambient shadow beneath it. Two things
// follow that a CSS box-shadow does not give you for free: the offset grows the further
// down the screen a view sits, and the blur is set by the light's geometry rather than by
// the elevation alone.
//
// The dp-to-pixel factor is the awkward part. A 1080p Android TV runs at density 2, so an
// app's `elevation: 15` is 30 pixels of shadow geometry there; this platform reports a
// PixelRatio of 1, so the same 15 would be 15 pixels here and every shadow would come out
// half size. The factor below is what keeps an app looking the same on both, and it is the
// density Android TV actually runs at rather than a number chosen to make a screenshot
// match.
namespace {
constexpr qreal kAndroidTvDensity = 2.0;   // 320dpi / 160
constexpr qreal kLightZ = 600.0 * kAndroidTvDensity;       // 600dp above the screen
constexpr qreal kLightRadius = 800.0 * kAndroidTvDensity;  // the light's own size
// Android's TV overlay, not its phone defaults: themes set ambientShadowAlpha 0.039 and
// spotShadowAlpha 0.19 on a handset and raise them to 0.15 and 0.3 on a television. Both
// are scaled by the same 1.73 here, so the 1:2 ratio Android uses is kept exactly: a
// separable Gaussian spreads the same alpha over more area than Android's tessellated
// shadow does, and comes out proportionally fainter. Measured, not guessed - at Android's
// own values the sides read 5 9 16 27 42 against its 15 23 33 45 66, and scaling both by
// 1.73 brings them to 8 15 27 46 72.
constexpr qreal kAmbientAlpha = 0.26;
constexpr qreal kSpotAlpha = 0.52;
}  // namespace

std::vector<ShadowState> WebOSView::shadowStates() const {
    std::vector<ShadowState> out;
    if ((shadows_.empty() && elevation_ <= 0 && !focused_) || width() <= 0 || height() <= 0) {
        return out;
    }

    // boxShadow and the iOS quartet win when present, exactly as they do on Android: a view
    // that sets both gets the explicit shadow, and elevation is the fallback.
    std::vector<BoxShadow> elevationShadows;
    if (shadows_.empty() && elevation_ > 0) {
        const qreal elevation = static_cast<qreal>(elevation_) * kAndroidTvDensity;
        // How far down the screen this view sits, which is the whole reason this is
        // computed here: the light is at the top, so a card near the bottom throws its
        // shadow much further than one near the top.
        const qreal centreY = mapToScene(QPointF(0, height() / 2)).y();
        // The physical offset: Android's light is at the screen's top, so this grows with
        // how far down the view sits. Both shadows use it - Android's ambient is nominally
        // centred, but its real ambient is far tighter than a Gaussian of this radius, and
        // leaving ours centred spills light above the view where Android has none.
        const qreal offsetY = elevation * centreY / kLightZ;

        auto components = elevationShadowColor_ ? colorComponentsFromColor(elevationShadowColor_)
                                                : ColorComponents{0, 0, 0, 1};

        // Ambient: centred, and small. It is what keeps an edge from looking cut out.
        BoxShadow ambient{};
        ambient.offsetX = 0;
        ambient.offsetY = static_cast<Float>(offsetY);
        ambient.blurRadius = static_cast<Float>(elevation);
        auto ambientColor = components;
        ambientColor.alpha *= static_cast<Float>(kAmbientAlpha);
        ambient.color = colorFromComponents(ambientColor);
        elevationShadows.push_back(ambient);

        // Spot: cast away from the light, so downward and by more the lower the view is.
        // The penumbra is the light's radius scaled by how far the view stands off the
        // surface - similar triangles, which is all the tessellator is doing too.
        BoxShadow spot{};
        spot.offsetX = 0;
        spot.offsetY = static_cast<Float>(offsetY);
        spot.blurRadius = static_cast<Float>(elevation * kLightRadius / kLightZ);
        auto spotColor = components;
        spotColor.alpha *= static_cast<Float>(kSpotAlpha);
        spot.color = colorFromComponents(spotColor);
        elevationShadows.push_back(spot);
    }
    const std::vector<BoxShadow> &shadows = elevationShadows.empty() ? shadows_ : elevationShadows;

    const QRectF bounds(0, 0, width(), height());
    const BorderRadii &radii = borderMetrics_.borderRadii;
    RoundedRect ancestor;
    const bool clipped = effectiveClip(ancestor);
    const BlendMode blend = effectiveBlendMode();

    out.reserve(shadows.size());
    for (const BoxShadow &shadow : shadows) {
        const QColor colour = toQColor(shadow.color);
        if (colour.alpha() == 0) {
            continue;
        }
        ShadowState state;
        state.blend = blend;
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

    // The focus lift, drawn as one more outer shadow so it reuses every bit of the node
    // bookkeeping below rather than growing its own. Last in the list, which puts it
    // nearest the background: a focused view with shadows of its own keeps them, and the
    // lift sits under all of them.
    //
    // Half of the platform's focus treatment, deliberately - see kFocusShadowBlur in
    // WebOSDefaults.h for why the other half, inverting the surface, is not done for an
    // arbitrary view.
    if (focused_) {
        ShadowState lift;
        lift.blend = blend;
        lift.sigma = defaults::kFocusShadowBlur * 0.5f;
        lift.color = defaults::kFocusShadowColor;
        lift.inset = false;
        lift.clipped = clipped;
        lift.clip = ancestor;
        lift.outline = roundedRectFrom(bounds, radii);
        lift.shape = roundedRectFrom(bounds.translated(0, defaults::kFocusShadowOffsetY), radii);
        if (!lift.shape.isEmpty()) {
            out.push_back(lift);
        }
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

void WebOSView::updateGradients(QSGNode *root) {
    const size_t count = (width() > 0 && height() > 0) ? backgroundImages_.size() : 0;

    if (count != gradientNodes_.size()) {
        for (QSGGeometryNode *node : gradientNodes_) {
            root->removeChildNode(node);
            delete node;
        }
        gradientNodes_.clear();
        gradientMaterials_.clear();
        // No ramps to free here: each belongs to the material the deleted node owned, and
        // went with it - on this thread, with the context current. See
        // WebOSGradientMaterial::setOwnedRamp.
        //
        // The outline is NOT touched here, and that is the whole of it: this branch used to
        // null outlineNode_ and outlineMaterial_ without removing or deleting the node, so
        // updateOutline saw a null pointer, appended a SECOND outline node, and the first
        // stayed a child of root with nothing pointing at it - one orphan per
        // gradient-count change, on every view that has an outline or the focus ring, each
        // one still drawing. The nulling looks like it was copied from the nodeWasRebuilt_
        // case at the top of updatePaintNode, where nulling alone is correct because the
        // whole tree is already gone. Here the tree is very much alive. The gradients and
        // the outline are independent children of the same root; rebuilding one has no
        // business forgetting the other. If a reason ever appears to drop it here, it must
        // do what updateOutline does - removeChildNode, then delete, then null.
        for (size_t i = 0; i < count; ++i) {
            auto *node = new QSGGeometryNode();
            auto *geometry = new QSGGeometry(shadowAttributes(), 4);
            geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
            node->setGeometry(geometry);
            node->setFlag(QSGNode::OwnsGeometry, true);
            auto *material = new WebOSGradientMaterial();
            node->setMaterial(material);
            node->setFlag(QSGNode::OwnsMaterial, true);
            gradientNodes_.push_back(node);
            gradientMaterials_.push_back(material);
            // Over the background colour and under everything else, which is where CSS
            // puts a background image.
            if (backgroundNode_ != nullptr) {
                root->insertChildNodeAfter(node, backgroundNode_);
            } else if (root->firstChild() != nullptr) {
                root->insertChildNodeBefore(node, root->firstChild());
            } else {
                root->appendChildNode(node);
            }
        }
    }
    if (count == 0) {
        return;
    }

    // The padding box, so a border draws over the gradient rather than being covered by it.
    const auto &widths = borderMetrics_.borderWidths;
    const QRectF padding = boundingRect().adjusted(widths.left, widths.top, -widths.right,
                                                   -widths.bottom);
    const RoundedRect shape =
            roundedRectFrom(padding, innerRadii(borderMetrics_.borderRadii, widths));
    RoundedRect ancestor;
    const bool clipped = effectiveClip(ancestor);
    const QSizeF size(width(), height());
    // Whether the ramps have to be recomputed, rather than whether they exist: a material
    // built a moment ago in the branch above has no ramp yet, and that is checked per
    // material below. Consumed here so that a mid-loop return cannot leave it set.
    const bool rampsStale = gradientRampsDirty_;
    gradientRampsDirty_ = false;

    for (size_t i = 0; i < count; ++i) {
        GradientState state;
        state.blend = effectiveBlendMode();
        state.shape = shape;
        state.clipped = clipped;
        state.clip = ancestor;

        const BackgroundImage &image = backgroundImages_[i];
        std::vector<ColorStop> stops;
        float lineLength = 1;

        if (const auto *linear = std::get_if<LinearGradient>(&image)) {
            stops = linear->colorStops;
            float degrees = 180.0f;  // CSS default: to bottom
            if (const auto *angle = std::get_if<Float>(&linear->direction)) {
                degrees = static_cast<float>(*angle);
            } else if (const auto *keyword =
                               std::get_if<GradientKeyword>(&linear->direction)) {
                degrees = keywordAngle(*keyword, size);
            }
            state.kind = GradientState::Kind::Linear;
            state.geometry = linearGeometry(degrees, size, lineLength);
        } else if (const auto *radial = std::get_if<RadialGradient>(&image)) {
            stops = radial->colorStops;
            state.kind = GradientState::Kind::Radial;

            const float w = static_cast<float>(size.width());
            const float h = static_cast<float>(size.height());
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            const auto &position = radial->position;
            if (position.left) {
                cx = position.left->resolve(w);
            } else if (position.right) {
                cx = w - position.right->resolve(w);
            }
            if (position.top) {
                cy = position.top->resolve(h);
            } else if (position.bottom) {
                cy = h - position.bottom->resolve(h);
            }

            // Distances from the centre to the nearest and furthest edge on each axis.
            const float nearX = std::min(cx, w - cx);
            const float nearY = std::min(cy, h - cy);
            const float farX = std::max(cx, w - cx);
            const float farY = std::max(cy, h - cy);
            const bool circle = radial->shape == RadialGradientShape::Circle;
            float rx = farX;
            float ry = farY;

            if (const auto *dimensions =
                        std::get_if<RadialGradientSize::Dimensions>(&radial->size.value)) {
                rx = dimensions->x.resolve(w);
                ry = dimensions->y.resolve(h);
            } else if (const auto *keyword = std::get_if<RadialGradientSize::SizeKeyword>(
                               &radial->size.value)) {
                // A corner ellipse keeps the aspect ratio of the matching side pair and is
                // then scaled until it passes through that corner - the CSS rule, and the
                // reason a corner gradient is not simply a side gradient made bigger.
                auto throughCorner = [&](float sideX, float sideY, float cornerX,
                                         float cornerY) {
                    if (circle) {
                        const float r = std::hypot(cornerX, cornerY);
                        rx = r;
                        ry = r;
                        return;
                    }
                    const float ratio = sideY > 0 ? sideX / sideY : 1.0f;
                    ry = std::hypot(cornerY, ratio > 0 ? cornerX / ratio : cornerX);
                    rx = ry * ratio;
                };
                switch (*keyword) {
                    case RadialGradientSize::SizeKeyword::ClosestSide:
                        rx = circle ? std::min(nearX, nearY) : nearX;
                        ry = circle ? std::min(nearX, nearY) : nearY;
                        break;
                    case RadialGradientSize::SizeKeyword::FarthestSide:
                        rx = circle ? std::max(farX, farY) : farX;
                        ry = circle ? std::max(farX, farY) : farY;
                        break;
                    case RadialGradientSize::SizeKeyword::ClosestCorner:
                        throughCorner(nearX, nearY, nearX, nearY);
                        break;
                    case RadialGradientSize::SizeKeyword::FarthestCorner:
                        throughCorner(farX, farY, farX, farY);
                        break;
                }
            }
            rx = std::max(rx, 0.01f);
            ry = std::max(ry, 0.01f);
            lineLength = std::max(rx, ry);
            state.geometry = QVector4D(cx, cy, rx, ry);
        }

        if (rampsStale || gradientMaterials_[i]->ramp() == nullptr) {
            // Filtering 256 ramp entries on the CPU costs nothing and saves five uniform
            // vectors in the gradient shader.
            auto resolved = resolveStops(stops, lineLength);
            for (auto &stop : resolved) {
                stop.second = colorFilter_.apply(stop.second);
            }
            gradientMaterials_[i]->setOwnedRamp(
                    window()->createTextureFromImage(buildRamp(resolved)));
        }

        QSGGeometryNode *node = gradientNodes_[i];
        auto *vertices = static_cast<ShadowVertex *>(node->geometry()->vertexData());
        const QRectF quad = boundingRect().adjusted(-1, -1, 1, 1);
        vertices[0].set(static_cast<float>(quad.left()), static_cast<float>(quad.top()));
        vertices[1].set(static_cast<float>(quad.right()), static_cast<float>(quad.top()));
        vertices[2].set(static_cast<float>(quad.left()), static_cast<float>(quad.bottom()));
        vertices[3].set(static_cast<float>(quad.right()), static_cast<float>(quad.bottom()));
        node->markDirty(QSGNode::DirtyGeometry);

        if (state != gradientMaterials_[i]->state()) {
            gradientMaterials_[i]->setState(state);
        }
        node->markDirty(QSGNode::DirtyMaterial);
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
                       (state.background.alpha() == 0 && !decorated);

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
            backgroundNode_ = makeRectangleNode();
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
        // Filtered here too: a colour filter on a solid colour is just a different colour,
        // so the fast path stays the fast path.
        setRectangleNode(static_cast<QSGGeometryNode *>(backgroundNode_), boundingRect(),
                         colorFilter_.apply(backgroundColor_));
    }
    backgroundDirty_ = false;
}


void WebOSView::insertContentNode(QSGNode *root, QSGNode *content) {
    // Before the outline if there is one, so it stays on top; otherwise last, which puts
    // it above the background. The outline is also the focus ring - see updateOutline -
    // so this is what keeps a focused control's ring above its own content.
    if (outlineNode_ != nullptr) {
        root->insertChildNodeBefore(content, outlineNode_);
    } else {
        root->appendChildNode(content);
    }
}

QSGNode *WebOSView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    // Runs on the render thread with the GUI thread blocked, which is the only moment it
    // is safe to touch both sides.

    // The mirror, which is the one part of a transform QQuickItem's scalars cannot hold.
    //
    // data->transformNode is this item's own QSGTransformNode - the one above its paint
    // node AND above every child item's node, so a mirror written here reflects the whole
    // subtree, which is what `transform: [{scaleY: -1}]` means. Qt filled its matrix in
    // earlier in the same pass, from x, y, scale and rotation; post-multiplying appends the
    // mirror on the inside of all of that, which is the order applyTransform factored for.
    //
    // A QQuickTransform on the item would be the obvious way to do this and would also fix
    // hit testing, which this does not - but QQuickTransform's constructor, destructor,
    // appendToItem and typeinfo are all absent from libQt5Quick on webOS 2.2.3, whose Qt is
    // 5.2.1, and that generation is inside the range this build claims. QSGTransformNode is
    // Qt 5.0 and exported everywhere. What it costs is that Qt's own input mapping cannot
    // see the mirror; WebOSView::contains and the mouse handlers put that back by hand.
    if (data != nullptr && data->transformNode != nullptr && mirrors()) {
        QMatrix4x4 matrix = data->transformNode->matrix();
        const auto centreX = static_cast<float>(width() / 2);
        const auto centreY = static_cast<float>(height() / 2);
        matrix.translate(centreX, centreY);
        matrix.scale(static_cast<float>(mirrorX_), static_cast<float>(mirrorY_));
        matrix.translate(-centreX, -centreY);
        data->transformNode->setMatrix(matrix);
    }

    nodeWasRebuilt_ = oldNode == nullptr;
    if (nodeWasRebuilt_) {
        gradientNodes_.clear();
        gradientMaterials_.clear();
        // The ramps went with the materials, which went with the node tree the scene graph
        // has already destroyed. Only the rebuild flag is ours to set.
        gradientRampsDirty_ = true;
        outlineNode_ = nullptr;
        outlineMaterial_ = nullptr;
        shadowNodes_.clear();
        shadowMaterials_.clear();
        backgroundNode_ = nullptr;
        // With the node goes the material it owned, so this must go too - it is read
        // below to decide whether the decoration changed.
        backgroundMaterial_ = nullptr;
        backgroundDirty_ = true;
    }

    auto *root = oldNode != nullptr ? oldNode : new QSGNode();
    // Background first, so that updateShadows has a node to insert itself in front of.
    // Both prepend, so doing it the other way round puts the background in front of its
    // own shadows.
    updateBackground(root);
    updateGradients(root);
    updateShadows(root);
    updateOutline(root);
    return root;
}

}  // namespace facebook::react::webos
