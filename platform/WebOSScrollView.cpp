#include "WebOSScrollView.h"


#include <cmath>
#include <functional>
#include <limits>

#include <react/renderer/components/scrollview/ScrollViewEventEmitter.h>

#include "FocusManager.h"
#include "QtEventLoop.h"
#include "ReactHost.h"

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

    settle_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&settle_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        const QPointF at = value.toPointF();
        content_->setX(at.x());
        content_->setY(at.y());
        showIndicators();
        emitScrollEvent();
    });
    connect(&settle_, &QVariantAnimation::finished, this, [this] {
        // Forced: this is where the scroll actually ended, and a throttled event dropped
        // here leaves the app believing the list stopped somewhere it did not.
        emitScrollEvent(true);
        if (auto emitter =
                    std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter())) {
            emitter->onMomentumScrollEnd(currentScrollEvent());
        }
    });

    // Driving opacity from an animation rather than a timer step keeps the fade smooth
    // without this class owning a clock.
    indicatorFade_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&indicatorFade_, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
                indicatorOpacity_ = value.toReal();
                update();
            });
}

// How wide the indicator is, and how far from the edge it sits. A viewer is three metres
// away, so this is thicker than a desktop scrollbar and no thinner than a television's own.
constexpr qreal kIndicatorThickness = 6;
constexpr qreal kIndicatorMargin = 2;
constexpr qreal kIndicatorMinLength = 24;
// How long the indicators stay after scrolling stops, and how long they take to go.
constexpr int kIndicatorHoldMs = 900;
constexpr int kIndicatorFadeMs = 250;

void WebOSScrollView::applyScrollProps(const ScrollViewProps &props) {
    scrollEnabled_ = props.scrollEnabled;
    centerContent_ = props.centerContent;

    // React Native's default for both is true, and an indicator nobody can see is worse
    // than none - so `false` really does mean draw nothing.
    showsVerticalIndicator_ = props.showsVerticalScrollIndicator;
    showsHorizontalIndicator_ = props.showsHorizontalScrollIndicator;
    persistentIndicators_ = props.persistentScrollbar;

    // iOS's three styles, with iOS's meanings: the default is dark, and an app on a dark
    // background asks for `white`. Guessing from the background instead would be wrong
    // whenever the app knows better, which is the only time it says anything.
    switch (props.indicatorStyle) {
        case ScrollViewIndicatorStyle::White:
            indicatorColor_ = QColor(255, 255, 255, 150);
            break;
        case ScrollViewIndicatorStyle::Black:
        case ScrollViewIndicatorStyle::Default:
            indicatorColor_ = QColor(0, 0, 0, 150);
            break;
    }

    contentInset_ = QMarginsF(props.contentInset.left, props.contentInset.top,
                              props.contentInset.right, props.contentInset.bottom);
    indicatorInsets_ = QMarginsF(props.scrollIndicatorInsets.left,
                                 props.scrollIndicatorInsets.top,
                                 props.scrollIndicatorInsets.right,
                                 props.scrollIndicatorInsets.bottom);

    pagingEnabled_ = props.pagingEnabled;
    snapToInterval_ = props.snapToInterval;
    snapToOffsets_.clear();
    snapToOffsets_.reserve(props.snapToOffsets.size());
    for (const Float offset : props.snapToOffsets) {
        snapToOffsets_.push_back(static_cast<qreal>(offset));
    }
    std::sort(snapToOffsets_.begin(), snapToOffsets_.end());
    snapAlignment_ = props.snapToAlignment;
    snapToStart_ = props.snapToStart;
    snapToEnd_ = props.snapToEnd;
    decelerationRate_ = props.decelerationRate > 0 ? props.decelerationRate : 0.998;
    // react-native-tvos' two focus-scroll knobs, both on BaseScrollViewProps now that this
    // builds against the fork - so there is no prop plumbing to invent, only behaviour to
    // attach. scrollAnimationDuration and scrollAnimationEasing, which the notes for this
    // also named, do not exist in the fork at this version in C++ or in JavaScript.
    scrollAnimationEnabled_ = props.scrollAnimationEnabled;
    // 0 is the fork's default and means "unset" rather than "no padding at all": the
    // breathing room around a newly focused item is a property of the platform, and an app
    // that says nothing should keep getting this port's own. A dense grid can ask for less
    // by naming a small number; it cannot ask for none, which is a limit worth having on a
    // television where a control flush against the bezel reads as cut off.
    snapToItemPadding_ = props.snapToItemPadding > 0 ? props.snapToItemPadding : kRevealMargin;
    disableIntervalMomentum_ = props.disableIntervalMomentum;
    // directionalLockEnabled, which is about the drag and nothing else: a gesture that is
    // mostly vertical should not also nudge the content sideways, because a hand three
    // metres from the screen holding a remote does not draw a straight line. The axis is
    // chosen once per drag, from the travel that broke the slop, and held until release -
    // deciding it again on every move is what makes a locked scroll wobble between axes.
    directionalLock_ = props.directionalLockEnabled;

    // A throttle of zero means every event, which is also what React Native means by it.
    scrollEventThrottleMs_ = std::max(0, static_cast<int>(props.scrollEventThrottle));

    // The keyboard pair. Both arrive here on a webOS build for the same reason the rest of
    // the iOS-shaped props do: ScrollViewNativeComponent.js branches on Platform.OS ===
    // 'android' and this platform answers 'webos' (js/Platform.webos.js), so it takes the
    // else branch, whose validAttributes carry automaticallyAdjustKeyboardInsets and
    // keyboardDismissMode. Neither had anything to act on until #28 put the panel's
    // rectangle within reach of C++.
    const bool wantsKeyboard = props.automaticallyAdjustKeyboardInsets ||
                               props.keyboardDismissMode != ScrollViewKeyboardDismissMode::None;
    adjustKeyboardInsets_ = props.automaticallyAdjustKeyboardInsets;
    keyboardDismissMode_ = props.keyboardDismissMode;
    if (wantsKeyboard && !watchingKeyboard_) {
        watchingKeyboard_ = true;
        observeKeyboardPanel(this, [this] { keyboardPanelChanged(); });
    }
    // And nothing else here, deliberately, in either direction.
    //
    // keyboardInsets() is COMPUTED rather than stored, so a view mounted while the panel is
    // already up - a screen pushed from a form - has the right range and the right reveal
    // band from its first layout without this having to notice, and a view whose prop is
    // turned off gives the room back the same way.
    //
    // No reveal and no clamp. Both are what a keyboard TRANSITION does, and a prop update
    // is not one: it is any re-render of the app, and it arrives while a mounting
    // transaction is still in flight - contentSize() is measured from children that may not
    // have been laid out yet, so an offset clamped here can be clamped against a content
    // extent of nearly nothing and snap a restored scroll position to the top.

    // contentOffset, which React Native uses both to set a starting position and to drive
    // a controlled scroll view. Applied only when it changes, or every unrelated prop
    // update would drag the viewer back to where the app last said.
    const QPointF offset(props.contentOffset.x, props.contentOffset.y);
    if (offset != lastRequestedOffset_) {
        lastRequestedOffset_ = offset;
        content_->setX(std::clamp(-offset.x(), minOffsetX(), maxOffsetX()));
        content_->setY(std::clamp(-offset.y(), minOffsetY(), maxOffsetY()));
        showIndicators();
        emitScrollEvent();
    }

    // A persistent indicator has to appear without waiting for a scroll, which is the
    // whole point of asking for one. React Native only offers the prop on Android, so on
    // this platform it is always false - the indicators fade, as they do on iOS.
    if (persistentIndicators_) {
        indicatorFade_.stop();
        indicatorOpacity_ = 1;
    }

    // contentInset moves the content, it does not only widen the range: React Native starts
    // a list with a top inset already scrolled to -inset, so the first row sits below the
    // edge rather than under it. Only on the way in - once the viewer has scrolled, where
    // they are is theirs.
    if (!insetApplied_) {
        insetApplied_ = true;
        if (!qFuzzyIsNull(contentInset_.top()) || !qFuzzyIsNull(contentInset_.left())) {
            content_->setY(contentInset_.top());
            content_->setX(contentInset_.left());
        }
    }

    update();
}

// centerContent only does anything when the content is smaller than the viewport, which is
// also the only time there is nothing to scroll - so it collapses the range to a single
// centred offset rather than widening it.
qreal WebOSScrollView::maxOffsetX() const {
    const qreal slack = width() - contentSize().width();
    if (centerContent_ && slack > 0) {
        return slack / 2;
    }
    return contentInset_.left();
}

qreal WebOSScrollView::maxOffsetY() const {
    const qreal slack = height() - contentSize().height();
    if (centerContent_ && slack > 0) {
        return slack / 2;
    }
    // The keyboard's inset widens the range exactly as contentInset does, which is what
    // makes room for the content to move out from under the panel. It is at the top here
    // only for an INVERTED list; see keyboardInsets().
    return contentInset_.top() + keyboardInsets().top();
}

qreal WebOSScrollView::minOffsetX() const {
    const qreal reach = width() - contentSize().width() - contentInset_.right();
    return std::min(reach, maxOffsetX());
}

qreal WebOSScrollView::minOffsetY() const {
    const qreal reach = height() - contentSize().height() - contentInset_.bottom() -
                        keyboardInsets().bottom();
    return std::min(reach, maxOffsetY());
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

// WHAT "THE KEYBOARD COVERS PART OF THIS SCROLL VIEW" HAS TO MEAN.
//
// The panel's rectangle is in WINDOW coordinates - it is where LG draws the thing, on a
// screen, over every window this app has - and a scroll view is somewhere in that window
// with a size and a position of its own. So the covered amount is the INTERSECTION of the
// two, not the panel's height: a list occupying the top half of the screen is not covered
// at all by a panel across the bottom third and must not be inset by 324 points on account
// of one; a list that reaches the bottom edge is covered by exactly the part of it that is
// below the panel's top edge, which is less than 324 whenever the list starts below y=0.
// Both cases are the ordinary ones in a real app, and using the panel's own height for
// either is how a form ends up scrolled to somewhere nobody asked for.
//
// Reported as an inset at the END of the item, because that is the end the panel is at -
// except in an INVERTED list, where the mirror puts the item's own top where the viewer
// sees the bottom, so the band the panel covers is the item's top in the coordinates
// everything else here works in. mirrorParity() is the same answer beginOrContinueDrag uses
// to decide which way a drag moves the content, and for the same underlying reason. The
// inverted branch is reasoned rather than measured - #28's device work was a form, not an
// inverted list - and it is written this way round because insetting the wrong end of an
// inverted list is worse than insetting neither: it would push the focused row further
// under the panel.
//
// Horizontal insets are never produced. LG's panel spans the full width of the screen
// (1920x324, measured on uh6100), so it is never beside a scroll view, only below it.
//
// Computed on demand rather than cached. The value depends on where this item is in the
// window, which changes with layout, with an ancestor scrolling, and with the view being
// hidden - and there is no one moment to recompute a cached copy at that catches all
// three. The work is a rectangle mapped up the item chain, next to a contentSize() that
// already walks every child on every call.
QMarginsF WebOSScrollView::keyboardInsets() const {
    if (!adjustKeyboardInsets_) {
        return {};
    }
    const QRectF panel = keyboardPanelRect();
    // No panel, or nothing on screen to be covered. isVisible() is the whole chain, which
    // is what matters: a list on a screen that has been navigated away from is not under
    // the keyboard however its own coordinates read.
    if (panel.isEmpty() || window() == nullptr || !isVisible() || width() <= 0 ||
        height() <= 0) {
        return {};
    }
    // Scene coordinates ARE window coordinates: a QQuickWindow's content item sits at the
    // origin and is the size of the window. Under a mirror this is Qt's own mapping rather
    // than the mirror-aware one - a mirror about an item's own centre maps that item's
    // rectangle onto itself, so a mirrored scroll view is in the right place either way,
    // and only a scroll view nested inside somebody else's mirror would be misplaced.
    const QRectF covered = mapRectToScene(QRectF(0, 0, width(), height())).intersected(panel);
    if (covered.isEmpty()) {
        return {};
    }
    const bool inverted = mirrorParity().y() < 0;
    return inverted ? QMarginsF(0, covered.height(), 0, 0)
                    : QMarginsF(0, 0, 0, covered.height());
}

WebOSView *WebOSScrollView::focusedDescendant() const {
    // Depth first, because focus is on a leaf: a <TextInput> inside a row inside the
    // content item. Bounded by the mounted subtree of one scroll view and walked once per
    // keyboard transition, which is a handful of times in a session.
    std::function<WebOSView *(QQuickItem *)> find = [&find](QQuickItem *item) -> WebOSView * {
        for (QQuickItem *child : item->childItems()) {
            if (auto *view = dynamic_cast<WebOSView *>(child)) {
                if (view->isFocused()) {
                    return view;
                }
            }
            if (WebOSView *found = find(child)) {
                return found;
            }
        }
        return nullptr;
    };
    return find(content_);
}

void WebOSScrollView::keyboardPanelChanged() {
    if (!adjustKeyboardInsets_) {
        return;
    }

    // The range moved under the content. On the way IN it grew, and nothing needs to
    // happen; on the way out it shrank by the height of the panel, and content that had
    // been scrolled up into that room is now past the end - a list left showing a strip of
    // blank space below its last row until the viewer scrolls it back themselves.
    const QPointF before(content_->x(), content_->y());
    const QPointF clamped(std::clamp(before.x(), minOffsetX(), maxOffsetX()),
                          std::clamp(before.y(), minOffsetY(), maxOffsetY()));
    if (clamped != before) {
        settle_.stop();
        content_->setX(clamped.x());
        content_->setY(clamped.y());
        showIndicators();
    }

    // AND THEN LIFT WHATEVER IS FOCUSED, which is the half that makes this feature worth
    // having. The inset alone only makes room; it does not use it.
    //
    // The panel is nearly always raised BY focusing a field, and the reveal that focusing
    // performs has already happened by the time the panel exists: FocusManager::focus()
    // tells the field it is focused and reveals it in the same breath, while LG's panel
    // appears later, when its input context gets round to publishing a rectangle. So the
    // reveal that placed that row was computed against a viewport with nothing across the
    // bottom of it. This is the second look, and it is the one that has the panel.
    //
    // revealRect scrolls the least amount that brings the rect into the band that
    // keyboardInsets() has just made smaller, and returns false when it is already there -
    // so a focused row well clear of the panel is not moved, and neither is a list with
    // nothing focused in it.
    if (WebOSView *focused = focusedDescendant()) {
        revealRect(focused->mapRectToItem(
                this, QRectF(0, 0, focused->width(), focused->height())));
    }

    // Forced, and unconditional. The inset an app reads off onScroll has changed even when
    // nothing moved - that is the whole point of reporting it - and this is not a scroll
    // that any throttle should be allowed to swallow, because there is no further event
    // coming to correct it.
    emitScrollEvent(true);
}

void WebOSScrollView::emitScrollEvent(bool force) const {
    auto emitter = std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter());
    if (!emitter) {
        return;
    }

    // scrollEventThrottle, in the sense React Native means: at most one event per that many
    // milliseconds. It exists because onScroll crosses to the JavaScript thread, and a list
    // that scrolls smoothly can generate one per frame. Never dropping the first event
    // matters - a list that has not reported its first offset never virtualises at all.
    if (scrollEventThrottleMs_ > 0 && !force) {
        if (sinceLastScrollEvent_.isValid() &&
            sinceLastScrollEvent_.elapsed() < scrollEventThrottleMs_) {
            return;
        }
        sinceLastScrollEvent_.restart();
    }

    emitter->onScroll(currentScrollEvent());
}

ScrollEvent WebOSScrollView::currentScrollEvent() const {
    const QSizeF content = contentSize();
    ScrollEvent event{};
    // Negated: the content item is moved up to scroll down, but React Native reports a
    // content offset, which grows as the viewer moves further into the list.
    event.contentOffset = {static_cast<Float>(-content_->x()),
                           static_cast<Float>(-content_->y())};
    event.contentSize = {static_cast<Float>(content.width()),
                         static_cast<Float>(content.height())};
    event.containerSize = {static_cast<Float>(width()), static_cast<Float>(height())};
    // The inset the app asked for, reported back as iOS reports it. It is not decoration:
    // an app that offsets a header by the inset reads it from the event rather than
    // remembering what it set, and a zero here reads as "no inset" rather than "unknown".
    //
    // WITH the keyboard's inset added, for the same reason and on the same authority: iOS
    // reports the scroll view's actual contentInset, and under
    // automaticallyAdjustKeyboardInsets that is the one RCTScrollView has already widened
    // for the panel. Reporting only what the app asked for would tell it the content has
    // less room than it does, which is the number it would use to place anything of its own
    // above the keyboard.
    const QMarginsF keyboard = keyboardInsets();
    event.contentInset = {static_cast<Float>(contentInset_.left()),
                          static_cast<Float>(contentInset_.top() + keyboard.top()),
                          static_cast<Float>(contentInset_.right()),
                          static_cast<Float>(contentInset_.bottom() + keyboard.bottom())};
    event.zoomScale = 1;
    // timestamp is left at zero rather than filled with a clock of this platform's own.
    // React Native means the time the TOUCH occurred, in the same units the touch events
    // carry, and a scroll that comes from focus movement or from scrollTo has no touch
    // behind it at all. A number invented here would be a number an app could subtract
    // from a touch timestamp and get nonsense.
    return event;
}

void WebOSScrollView::showIndicators() {
    if (persistentIndicators_) {
        indicatorFade_.stop();
        indicatorOpacity_ = 1;
        update();
        return;
    }
    indicatorFade_.stop();
    indicatorOpacity_ = 1;
    update();
    // Held at full strength, then faded - the same shape as every other platform's
    // scrollbar, and the reason is the same: an indicator that vanishes the instant a drag
    // ends reads as a glitch.
    indicatorFade_.setStartValue(1.0);
    indicatorFade_.setEndValue(0.0);
    indicatorFade_.setDuration(kIndicatorFadeMs);
    SingleShot::call(kIndicatorHoldMs, this, [this] {
        if (!persistentIndicators_ && indicatorOpacity_ > 0) {
            indicatorFade_.start();
        }
    });
}

QSGNode *WebOSScrollView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    QSGNode *root = WebOSView::updatePaintNode(oldNode, data);
    if (nodeWasRebuilt()) {
        indicatorRoot_ = nullptr;
        verticalIndicator_ = nullptr;
        horizontalIndicator_ = nullptr;
        verticalIndicatorMaterial_ = nullptr;
        horizontalIndicatorMaterial_ = nullptr;
    }
    updateIndicators(root);
    return root;
}

void WebOSScrollView::updateIndicators(QSGNode *root) {
    const QSizeF content = contentSize();
    // Nothing to indicate when everything already fits, and drawing it anyway is how a
    // short list ends up with a full-height thumb that cannot move.
    const bool wantsVertical = showsVerticalIndicator_ && content.height() > height();
    const bool wantsHorizontal = showsHorizontalIndicator_ && content.width() > width();
    const bool visible = indicatorOpacity_ > 0.01 && (wantsVertical || wantsHorizontal);

    if (!visible) {
        if (indicatorRoot_ != nullptr) {
            root->removeChildNode(indicatorRoot_);
            delete indicatorRoot_;
            indicatorRoot_ = nullptr;
            verticalIndicator_ = nullptr;
            horizontalIndicator_ = nullptr;
            verticalIndicatorMaterial_ = nullptr;
            horizontalIndicatorMaterial_ = nullptr;
        }
        return;
    }

    if (indicatorRoot_ == nullptr) {
        indicatorRoot_ = new QSGNode();
        // Appended, so the indicators are over the content rather than under it.
        root->appendChildNode(indicatorRoot_);
    }

    auto ensure = [this](QSGGeometryNode *&node, WebOSDecorationMaterial *&material) {
        if (node != nullptr) {
            return;
        }
        node = new QSGGeometryNode();
        auto *geometry = new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4);
        geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        node->setGeometry(geometry);
        node->setFlag(QSGNode::OwnsGeometry, true);
        material = new WebOSDecorationMaterial();
        node->setMaterial(material);
        node->setFlag(QSGNode::OwnsMaterial, true);
        indicatorRoot_->appendChildNode(node);
    };

    // The thumb is drawn by the same distance-field material every rounded box uses, so it
    // gets the same antialiased ends for free. Its local coordinates are shifted to the
    // thumb's own origin, which is what lets one shader draw a shape anywhere in the item.
    auto place = [this](QSGGeometryNode *node, WebOSDecorationMaterial *material,
                        const QRectF &thumb) {
        DecorationState state;
        state.width = static_cast<float>(thumb.width());
        state.height = static_cast<float>(thumb.height());
        const float radius = static_cast<float>(std::min(thumb.width(), thumb.height()) / 2);
        for (int i = 0; i < 4; ++i) {
            state.radiiH[i] = radius;
            state.radiiV[i] = radius;
        }
        state.innerWidth = state.width;
        state.innerHeight = state.height;
        for (int i = 0; i < 4; ++i) {
            state.innerRadiiH[i] = radius;
            state.innerRadiiV[i] = radius;
        }
        // fromRgbF rather than setAlphaF: the latter is missing on webOS 1.2, and there is
        // no reason to add a symbol to that list for an alpha multiply.
        const QColor colour =
                QColor::fromRgbF(indicatorColor_.redF(), indicatorColor_.greenF(),
                                 indicatorColor_.blueF(),
                                 indicatorColor_.alphaF() * indicatorOpacity_);
        state.background = colour;
        if (state != material->state()) {
            material->setState(state);
            node->markDirty(QSGNode::DirtyMaterial);
        }

        const QRectF quad = thumb.adjusted(-1, -1, 1, 1);
        auto *points = node->geometry()->vertexDataAsTexturedPoint2D();
        const float l = static_cast<float>(quad.left());
        const float t = static_cast<float>(quad.top());
        const float r = static_cast<float>(quad.right());
        const float b = static_cast<float>(quad.bottom());
        const float ox = static_cast<float>(thumb.left());
        const float oy = static_cast<float>(thumb.top());
        points[0].set(l, t, l - ox, t - oy);
        points[1].set(r, t, r - ox, t - oy);
        points[2].set(l, b, l - ox, b - oy);
        points[3].set(r, b, r - ox, b - oy);
        node->markDirty(QSGNode::DirtyGeometry);
    };

    // Thumb length is the visible fraction of the content, and its position is how far
    // through the scrollable range the offset has travelled - the standard construction,
    // with a floor so a very long list still has something to see.
    if (wantsVertical) {
        ensure(verticalIndicator_, verticalIndicatorMaterial_);
        const qreal trackTop = indicatorInsets_.top() + kIndicatorMargin;
        const qreal trackBottom = height() - indicatorInsets_.bottom() - kIndicatorMargin;
        const qreal track = std::max<qreal>(0, trackBottom - trackTop);
        const qreal length =
                std::max(kIndicatorMinLength, track * (height() / content.height()));
        const qreal range = maxOffsetY() - minOffsetY();
        const qreal progress =
                range > 0 ? std::clamp((maxOffsetY() - content_->y()) / range, qreal(0), qreal(1))
                          : qreal(0);
        const qreal y = trackTop + (track - length) * progress;
        place(verticalIndicator_, verticalIndicatorMaterial_,
              QRectF(width() - indicatorInsets_.right() - kIndicatorMargin -
                             kIndicatorThickness,
                     y, kIndicatorThickness, length));
    } else if (verticalIndicator_ != nullptr) {
        indicatorRoot_->removeChildNode(verticalIndicator_);
        delete verticalIndicator_;
        verticalIndicator_ = nullptr;
        verticalIndicatorMaterial_ = nullptr;
    }

    if (wantsHorizontal) {
        ensure(horizontalIndicator_, horizontalIndicatorMaterial_);
        const qreal trackLeft = indicatorInsets_.left() + kIndicatorMargin;
        const qreal trackRight = width() - indicatorInsets_.right() - kIndicatorMargin;
        const qreal track = std::max<qreal>(0, trackRight - trackLeft);
        const qreal length =
                std::max(kIndicatorMinLength, track * (width() / content.width()));
        const qreal range = maxOffsetX() - minOffsetX();
        const qreal progress =
                range > 0 ? std::clamp((maxOffsetX() - content_->x()) / range, qreal(0), qreal(1))
                          : qreal(0);
        const qreal x = trackLeft + (track - length) * progress;
        place(horizontalIndicator_, horizontalIndicatorMaterial_,
              QRectF(x,
                     height() - indicatorInsets_.bottom() - kIndicatorMargin -
                             kIndicatorThickness,
                     length, kIndicatorThickness));
    } else if (horizontalIndicator_ != nullptr) {
        indicatorRoot_->removeChildNode(horizontalIndicator_);
        delete horizontalIndicator_;
        horizontalIndicator_ = nullptr;
        horizontalIndicatorMaterial_ = nullptr;
    }
}

bool WebOSScrollView::handleCommand(const std::string &name, const folly::dynamic &args) {
    // A number from JavaScript is a double in folly, always - asNumber rather than asInt,
    // and a scroll offset is fractional far more often than a tag ever is.
    auto number = [&args](size_t index, qreal fallback) {
        return args.isArray() && args.size() > index && args[index].isNumber()
                       ? static_cast<qreal>(args[index].asDouble())
                       : fallback;
    };
    auto boolean = [&args](size_t index, bool fallback) {
        return args.isArray() && args.size() > index && args[index].isBool()
                       ? args[index].asBool()
                       : fallback;
    };
    // React Native's offsets are POSITIVE distances scrolled; the content item is moved by
    // the negative of that, which is the same sign convention revealRect works in.
    auto go = [this](qreal x, qreal y, bool animated) {
        const QPointF target(std::clamp(-x, minOffsetX(), maxOffsetX()),
                             std::clamp(-y, minOffsetY(), maxOffsetY()));
        if (animated) {
            animateTo(target);
            return;
        }
        settle_.stop();
        content_->setX(target.x());
        content_->setY(target.y());
        showIndicators();
        emitScrollEvent(true);
    };

    if (name == "scrollTo") {
        go(number(0, 0), number(1, 0), boolean(2, true));
        return true;
    }
    if (name == "scrollToEnd") {
        // The far end in whichever direction this scrolls. Both are clamped anyway, so
        // asking for the end of both axes is right for a view that scrolls in one.
        go(-minOffsetX(), -minOffsetY(), boolean(0, true));
        return true;
    }
    if (name == "flashScrollIndicators") {
        showIndicators();
        return true;
    }
    // zoomToRect is iOS pinch-zoom, which a remote has no gesture for.
    return WebOSView::handleCommand(name, args);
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
    const qreal margin = snapToItemPadding_;
    // The visible band is shorter than the item whenever LG's keyboard is over part of it.
    // Revealing into the whole item would put the focused row exactly where the panel is,
    // which is the bug automaticallyAdjustKeyboardInsets exists to prevent - and it is the
    // path that matters most, because the row that raises the keyboard is the row that
    // needs to stay visible. Zero unless the app asked for it; see keyboardInsets().
    const QMarginsF keyboard = keyboardInsets();
    if (rect.top() < keyboard.top() + margin) {
        newOffsetY = offsetY - rect.top() + keyboard.top() + margin;
    } else if (rect.bottom() > height() - keyboard.bottom() - margin) {
        newOffsetY = offsetY - (rect.bottom() - height() + keyboard.bottom() + margin);
    }
    if (rect.left() < margin) {
        newOffsetX = offsetX - rect.left() + margin;
    } else if (rect.right() > width() - margin) {
        newOffsetX = offsetX - (rect.right() - width() + margin);
    }

    // Never past the ends. contentInset widens the range at both ends, which is how React
    // Native lets content start below the top edge and finish above the bottom one.
    (void)contentBottom;
    (void)contentRight;
    newOffsetY = std::clamp(newOffsetY, minOffsetY(), maxOffsetY());
    newOffsetX = std::clamp(newOffsetX, minOffsetX(), maxOffsetX());

    if (qFuzzyCompare(newOffsetY, offsetY) && qFuzzyCompare(newOffsetX, offsetX)) {
        return false;
    }
    // Animated, which is what scrollAnimationEnabled being true by default asks for and
    // what every other television platform does - a rail that jumps under a moving
    // highlight loses the viewer's place. This was an unconditional jump before the prop
    // existed to say otherwise, so an app that wants the old behaviour back now has a way
    // to ask: scrollAnimationEnabled={false}.
    //
    // animateTo emits the scroll events and updates the indicators as it goes, so the
    // immediate path below is the one that has to do it by hand.
    if (scrollAnimationEnabled_) {
        animateTo(QPointF(newOffsetX, newOffsetY));
        return true;
    }
    content_->setY(newOffsetY);
    content_->setX(newOffsetX);
    showIndicators();
    emitScrollEvent();
    return true;
}


// How far a pointer must travel before this becomes a scroll rather than a press. Below
// it the child keeps the gesture, so tapping a row still works; above it the scroll view
// takes over and the child's touch is cancelled by losing the grab.
constexpr qreal kDragSlop = 10;

// How velocity is measured, and why over a window rather than between the last two moves.
//
// Two consecutive pointer positions can be a millisecond apart, and dividing a two-pixel
// step by one millisecond gives a number that swings wildly from move to move - the last
// such number before the finger lifts would decide the whole fling. So the distance is
// accumulated until at least a frame has gone by, and the resulting samples are smoothed:
// what an app wants from `velocity` is where the list is heading, not how the pointer
// jittered in its final millisecond.
constexpr int kVelocitySampleMs = 16;
// A pointer that has not moved for this long has stopped, whatever it was doing before.
// Without this, a viewer who drags, holds still for a second and then lets go gets the
// velocity of the movement that ended a second ago - and an app predicting a fling from it
// predicts one that never comes.
constexpr int kVelocityStaleMs = 100;
// How much of the newest sample goes into the running figure. High enough that a deliberate
// flick at the end of a slow drag is reported as a flick.
constexpr qreal kVelocitySmoothing = 0.7;

QPointF WebOSScrollView::scrollBy(const QPointF &delta) {
    const QPointF before(content_->x(), content_->y());
    const qreal newX = std::clamp(before.x() + delta.x(), minOffsetX(), maxOffsetX());
    const qreal newY = std::clamp(before.y() + delta.y(), minOffsetY(), maxOffsetY());
    if (qFuzzyCompare(newX, before.x()) && qFuzzyCompare(newY, before.y())) {
        return {};
    }
    content_->setX(newX);
    content_->setY(newY);
    emitScrollEvent();
    return QPointF(newX - before.x(), newY - before.y());
}

bool WebOSScrollView::offerDrag(const QPointF &startScenePoint, const QPointF &scenePoint) {
    // scrollEnabled turns off dragging, not scrolling: revealRect still runs, because it is
    // what keeps the focused control on screen. A remote that cannot reach the thing it is
    // pointing at is a worse outcome than a list the viewer cannot drag, and every other
    // platform draws the line in the same place - accessibility scrolling survives
    // scrollEnabled={false}.
    if (!scrollEnabled_) {
        return false;
    }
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
        // The axis, if the app asked for one, is whichever way the pointer has travelled
        // furthest by the time the slop broke. That is the only moment the question has a
        // good answer: before it there is not enough travel to tell, and after it the
        // viewer has already committed to a direction.
        dragAxis_ = DragAxis::Free;
        if (directionalLock_) {
            dragAxis_ = std::abs(travelled.x()) >= std::abs(travelled.y())
                                ? DragAxis::Horizontal
                                : DragAxis::Vertical;
        }
        dragVelocity_ = QPointF();
        dragMovedSinceSample_ = QPointF();
        sinceDragSample_.start();
        // Taking the grab is what tells the child its touch is over: Qt sends it
        // mouseUngrabEvent, and WebOSView turns that into a touchCancel, so React stops
        // treating the press as live rather than firing it when the finger lifts.
        grabMouse();
        // Here and not at the press. A press that never travels is a tap, and taps happen
        // constantly on a list of buttons - reporting one as the start of a drag would
        // have every app that hides its header while scrolling flicker on every click.
        // The drag has begun when the grab is taken, which is also the moment the child
        // below stops being the one the gesture belongs to.
        emitScrollBeginDrag();
        // keyboardDismissMode, at the one moment it means anything: the drag has begun.
        dismissKeyboardForDrag();
    }
    // The drag is measured on the glass and spent in the content, and a mirror anywhere
    // between the two reverses that axis - so an inverted list, which is a mirror with a
    // scroll view in it, would scroll away from the finger. Parity is its own inverse, so
    // the same multiplication carries the distance actually scrolled back out to the scene.
    const QPointF parity = mirrorParity();
    QPointF onGlass = scenePoint - dragLastScenePoint_;
    // directionalLockEnabled. Zeroing the movement on the locked-out axis rather than
    // clamping it means the pointer can wander off it and come back without the content
    // having gone anywhere - and because the consumed distance below is what actually
    // moved, nothing accumulates a sideways debt to be repaid later.
    if (dragAxis_ == DragAxis::Horizontal) {
        onGlass.setY(0);
    } else if (dragAxis_ == DragAxis::Vertical) {
        onGlass.setX(0);
    }
    const QPointF moved = scrollBy(QPointF(onGlass.x() * parity.x(), onGlass.y() * parity.y()));
    // Only the distance actually scrolled is consumed, so a drag that reaches the end of
    // the content does not accumulate an offset it will have to give back.
    dragLastScenePoint_ += QPointF(moved.x() * parity.x(), moved.y() * parity.y());

    // A velocity sample, measured on the content rather than on the glass: a drag that has
    // hit the end of the list moves the pointer and not the content, and it is the content
    // whose speed the fling continues.
    dragMovedSinceSample_ += moved;
    if (sinceDragSample_.isValid() && sinceDragSample_.elapsed() >= kVelocitySampleMs) {
        const qreal ms = static_cast<qreal>(sinceDragSample_.elapsed());
        // Negated for the same reason contentOffset is: the content item moves up as the
        // offset grows, and it is the offset an app is predicting.
        const QPointF sample(-dragMovedSinceSample_.x() / ms, -dragMovedSinceSample_.y() / ms);
        dragVelocity_ = sample * kVelocitySmoothing + dragVelocity_ * (1 - kVelocitySmoothing);
        dragMovedSinceSample_ = QPointF();
        sinceDragSample_.restart();
    }
    return true;
}

// keyboardDismissMode, and what it can honestly mean here.
//
// THE TRIGGER EXISTS ON THIS PLATFORM, which is the thing worth saying first, because "a
// television has no drag" is the obvious reason to think this prop is meaningless and it is
// not true of this class. A television has a pointer - LG's Magic Remote - and a
// development desktop has a mouse; the drag those produce is the one the whole first half
// of this file implements, and `on-drag` names exactly the moment above where it begins.
//
// THE ACTION IS BLURRING THE FIELD, because on this platform that is the only thing that
// lowers LG's panel - FocusManager.cpp says so where it lowers it during an unmount, and
// Keyboard.dismiss() reaches the same place from JavaScript by blurring whatever
// TextInputState believes is focused. That is not a workaround for the absence of a
// hide-the-keyboard call; it is what dismissing means on iOS too, where dismissal is
// resignFirstResponder and carries an onBlur with it. releaseFocus emits that onBlur, so an
// app hears the same thing it would hear anywhere else.
//
// NOT DONE IN JAVASCRIPT, and it cannot be: ScrollView.js dismisses on drag from
// _handleScrollBeginDrag only under `Platform.OS === 'android'` (ScrollView.js:1306-1311),
// and this platform answers 'webos'. On iOS UIScrollView does it natively. So this is the
// native half of a prop whose JavaScript half deliberately does nothing here.
//
// `interactive` is answered as `on-drag` rather than ignored or faked. Its extra promise is
// that the panel FOLLOWS the finger and that dragging back up cancels the dismissal, and
// that is not a thing this app can do: another process draws the panel, this one is told
// where it is after it has moved (see ReactHost::watchKeyboard) and has no way to move it a
// pixel at a time. Dismissing at the start of the drag is the half of `interactive` that
// this platform can perform, and it is what Android does with the same prop.
//
// WHAT IS NOT KNOWN, stated because a reader deserves it: nobody has yet watched a pointer
// drag reach this app while the panel is up. What IS measured is that the ARROWS do not -
// they drive the panel, an arrow press highlights a key on the keyboard rather than moving
// app focus - so if the pointer is captured the same way, this is dead code rather than
// wrong code, and an app that sets the prop is no worse off than it was. The gate below is
// what makes that safe: nothing happens unless a panel is actually up, so a drag can never
// clear focus in an app that merely set the prop and never opened a keyboard.
void WebOSScrollView::dismissKeyboardForDrag() {
    if (keyboardDismissMode_ == ScrollViewKeyboardDismissMode::None) {
        return;
    }
    // A panel that is not up cannot be dismissed, and this is the guard that keeps the
    // whole behaviour from touching focus in every other case.
    if (keyboardPanelRect().isEmpty()) {
        return;
    }
    FocusManager *focus = FocusManager::active();
    if (focus == nullptr) {
        return;
    }
    // Whatever holds focus, not whatever is inside this list. The keyboard is one panel
    // over the whole screen, the field that raised it may be in a sibling of this scroll
    // view, and iOS dismisses the keyboard rather than the keyboard of this view - there is
    // only the one. releaseFocus does nothing when that tag is not the focused one, so a
    // stale tag cannot take focus away from somewhere else.
    focus->releaseFocus(focus->focusedTag());
}

QPointF WebOSScrollView::dragVelocity() const {
    // Nothing has been sampled, or nothing has moved for long enough that whatever was
    // sampled describes a gesture that is already over. Either way the honest answer is
    // that the content was not moving when the finger left.
    if (!sinceDragSample_.isValid() || sinceDragSample_.elapsed() > kVelocityStaleMs) {
        return {};
    }
    return dragVelocity_;
}

void WebOSScrollView::emitScrollBeginDrag() const {
    if (auto emitter =
                std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter())) {
        emitter->onScrollBeginDrag(currentScrollEvent());
    }
}

void WebOSScrollView::emitScrollEndDrag(const QPointF &settleTo) const {
    auto emitter = std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter());
    if (!emitter) {
        return;
    }
    // The one event React Native gives a payload of its own rather than a plain ScrollEvent,
    // because the two extra fields are what an app uses to get ahead of the fling: where it
    // is about to stop, and how fast it is going there.
    ScrollEndDragEvent event{currentScrollEvent()};
    // Where the release is about to settle - the snap point, when something asked for one,
    // and where it already is when nothing did. This platform knows it exactly, because it
    // is not simulating friction: settleTarget() has already decided, and animateTo is
    // about to be told the same number.
    event.targetContentOffset = {static_cast<Float>(-settleTo.x()),
                                 static_cast<Float>(-settleTo.y())};
    const QPointF velocity = dragVelocity();
    event.velocity = {static_cast<Float>(velocity.x()), static_cast<Float>(velocity.y())};
    emitter->onScrollEndDrag(event);
}

// Where a scroll should come to rest.
//
// Three ways to ask, in React Native's own order of precedence: an explicit list of
// offsets, a repeating interval, or a page the size of the viewport. All three are
// expressed as content offsets, so the arithmetic is the same once the candidate list
// exists - and all three respect snapToStart and snapToEnd, which decide whether the ends
// of the content are themselves valid resting places.
QPointF WebOSScrollView::settleTarget() const {
    const bool horizontal = contentSize().width() > width();
    const qreal current = horizontal ? -content_->x() : -content_->y();
    const qreal viewport = horizontal ? width() : height();
    const qreal extent = horizontal ? contentSize().width() : contentSize().height();
    const qreal furthest = std::max<qreal>(0, extent - viewport);

    // snapToAlignment moves the point being matched from the leading edge of the viewport
    // to its centre or trailing edge, which is what makes a centred carousel centre.
    qreal bias = 0;
    switch (snapAlignment_) {
        case ScrollViewSnapToAlignment::Center: bias = viewport / 2; break;
        case ScrollViewSnapToAlignment::End: bias = viewport; break;
        case ScrollViewSnapToAlignment::Start: break;
    }

    std::vector<qreal> candidates;
    if (!snapToOffsets_.empty()) {
        for (const qreal offset : snapToOffsets_) {
            candidates.push_back(offset - bias);
        }
    } else {
        const qreal step = snapToInterval_ > 0 ? snapToInterval_
                                               : (pagingEnabled_ ? viewport : 0);
        if (step <= 0) {
            // Nothing asked for a resting place, so the resting place is where it is. The
            // content POSITION, not the offset - animateTo takes a position, and returning
            // the negated offset here mirrored every unsnapped scroll about zero.
            return QPointF(content_->x(), content_->y());
        }
        for (qreal at = 0; at <= furthest + step; at += step) {
            candidates.push_back(at - bias);
        }
    }
    if (candidates.empty()) {
        return QPointF(content_->x(), content_->y());
    }

    // snapToStart/snapToEnd false means the very beginning or the very end is not somewhere
    // the scroll may settle - the content keeps going past it to the next real snap point.
    qreal best = candidates.front();
    qreal bestDistance = std::numeric_limits<qreal>::max();
    for (qreal candidate : candidates) {
        const qreal clamped = std::clamp(candidate, qreal(0), furthest);
        if (!snapToStart_ && qFuzzyIsNull(clamped)) {
            continue;
        }
        if (!snapToEnd_ && qFuzzyCompare(clamped + 1, furthest + 1)) {
            continue;
        }
        const qreal distance = std::abs(clamped - current);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = clamped;
        }
    }
    best = std::clamp(best, qreal(0), furthest);
    return horizontal ? QPointF(-best, content_->y()) : QPointF(content_->x(), -best);
}

void WebOSScrollView::animateTo(const QPointF &offset) {
    const QPointF from(content_->x(), content_->y());
    if ((offset - from).manhattanLength() < 0.5) {
        return;
    }

    // decelerationRate as React Native means it: 0.998 is "normal", 0.99 is "fast", and a
    // faster rate settles sooner. The mapping is chosen so that the two named values give
    // durations a viewer would recognise rather than being literally exponential.
    const int duration = static_cast<int>(std::clamp(
            120.0 + (decelerationRate_ - 0.99) * 30000.0, 120.0, 420.0));

    auto emitter = std::dynamic_pointer_cast<const ScrollViewEventEmitter>(eventEmitter());
    if (emitter) {
        // Built from where the content is, which is `from` - nothing has moved yet.
        emitter->onMomentumScrollBegin(currentScrollEvent());
    }

    settle_.stop();
    settle_.setStartValue(from);
    settle_.setEndValue(offset);
    settle_.setDuration(duration);
    settle_.start();
}

void WebOSScrollView::endDrag() {
    if (dragging_) {
        dragging_ = false;
        ungrabMouse();
        emitScrollEvent(true);
        // disableIntervalMomentum has nothing to disable here. It exists to stop momentum
        // carrying a scroll past the snap point next to where the finger left; this settles
        // to the NEAREST point by construction, so the behaviour it asks for is what
        // already happens. Read, and satisfied rather than ignored.
        const QPointF target = settleTarget();
        // Before animateTo, which is what emits onMomentumScrollBegin. React Native's order
        // is beginDrag, scroll*, endDrag, momentumBegin, scroll*, momentumEnd, and an app
        // that resumes a carousel on endDrag and pauses it again on momentumBegin gets the
        // two the wrong way round if this comes after.
        //
        // Unconditional, unlike the momentum pair: a drag that ends where it started still
        // ended, and animateTo declines to animate a distance under half a pixel. Balance
        // is the whole value of these two events - an app that hid its header on beginDrag
        // and never hears an endDrag never shows it again.
        emitScrollEndDrag(target);
        animateTo(target);
        // Last, not first. ungrabMouse() above re-enters this function through
        // mouseUngrabEvent, and a sampler cleared on the way in would have made every
        // reported velocity zero - the gesture would be measured and then forgotten one
        // line before anyone asked.
        dragAxis_ = DragAxis::Free;
        dragMovedSinceSample_ = QPointF();
        sinceDragSample_.invalidate();
    }
    pressed_ = false;
}

// The same gesture, when the press landed on the scroll view itself rather than on a child.
void WebOSScrollView::mousePressEvent(QMouseEvent *event) {
    // A press while a drag is still open means its release never arrived - the pointer was
    // taken away between the two. Closing it here rather than clearing dragging_ silently
    // is what keeps the pair balanced in that case; endDrag does nothing when there is no
    // drag, which is every ordinary press.
    endDrag();
    settle_.stop();  // a new touch takes over from whatever the last one was settling into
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

// A drag that is interrupted rather than released.
//
// Qt takes the grab away when the item is hidden or disabled, when something else grabs -
// a modal opening over the list - and when the window itself loses the pointer. None of
// those produce a release, so without this the drag would stay open forever: dragging_
// would still be true, the next press would find a gesture already in progress, and an app
// that heard onScrollBeginDrag would never hear the end of it.
//
// This is where the momentum pair is deliberately NOT followed. Momentum is bounded by an
// animation, and stopping an animation early - which mousePressEvent does on every press -
// emits no `finished`, so a momentumBegin can go unanswered. That is defensible for
// momentum, where the interruption is itself a new gesture the app is about to hear about;
// it is not defensible for a drag, where the app is holding state until it is told the
// viewer let go.
//
// endDrag settles as it would after a release. A page half-scrolled when a dialog opened
// over it should still come to rest on a page boundary - the viewer will be looking at it
// again the moment the dialog closes.
void WebOSScrollView::mouseUngrabEvent() {
    // ungrabMouse() inside endDrag re-enters here; dragging_ is cleared before that call,
    // so the second pass falls straight through.
    endDrag();
    WebOSView::mouseUngrabEvent();
}

}  // namespace facebook::react::webos
