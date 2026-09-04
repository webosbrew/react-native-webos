/*
 * A mounted <ScrollView>.
 *
 * Scrolling is mainly a consequence of focus: the viewer moves the highlight and the
 * container scrolls only as far as it must to keep the focused thing on screen. Every TV
 * interface works this way, and it is still what most of this file is about.
 *
 * It now has momentum, and it still has no bounce. A drag tracks the pointer one-to-one
 * while it lasts; at release the velocity that drag was already measuring is projected
 * forward through `decelerationRate` - React Native's own retention factor, 0.998 for
 * `normal` and 0.99 for `fast` - and the content coasts to where that projection lands,
 * clamped to the ends of the content. Clamped rather than overshot: an end that gives and
 * springs back is a second behaviour with its own physics, and nothing here has one.
 * `pagingEnabled` and the `snapTo*` props then round that projection to a boundary, so a
 * flick chooses the page it is HEADING for rather than the one it left - see settleTarget,
 * which is where the two rules meet. All of it runs through one QVariantAnimation: this
 * class integrates nothing per frame, it computes where the coast ends and how long the
 * same decay would take to get there, and hands both to a curve.
 *
 * It can be dragged, because a television does have a pointer - LG's Magic Remote - and a
 * development desktop has a mouse. A drag only takes over once it has travelled far
 * enough to be a drag rather than a press, and taking over grabs the mouse, which cancels
 * whatever touch the child underneath had begun. That is the same bargain a native scroll
 * container strikes on every other platform.
 *
 * It can be wheeled, because both of those pointers have a wheel on them as well. A notch
 * moves the content directly rather than launching a flick - a detent is a distance the
 * viewer asked for, not a throw - and what happens when the wheel stops turning is a
 * settle, so a paging carousel comes to rest on a page whichever input pushed it there.
 * See wheelEvent, which also says what is not known about the Magic Remote's wheel.
 *
 * It gets out of the way of the on-screen keyboard, which is `automaticallyAdjustKeyboardInsets`
 * and is the same problem <KeyboardAvoidingView> was given an answer to in #28: LG draws its
 * panel across the bottom of the screen, over this app's window, and a row low in a list is
 * underneath it the moment focusing that row is what raised it. The panel's rectangle now
 * reaches C++ (keyboardPanelRect(), platform/ReactHost.h), and what this class does with it
 * is in keyboardInsets() below.
 *
 * Fabric parents a scroll view's children to the scroll view itself. Qt has no scrolling
 * item in its public API, so the children go into a content item that this moves, and the
 * scroll view clips - which is what `contentParent()` is for.
 */
#pragma once

#include "WebOSView.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QTimer>

#include <vector>
#include <QtCore/QVariantAnimation>
#include <QtGui/QWheelEvent>

#include <react/renderer/components/scrollview/ScrollEvent.h>
#include <react/renderer/components/scrollview/ScrollViewProps.h>

namespace facebook::react::webos {

class WebOSScrollView : public WebOSView {
public:
    explicit WebOSScrollView(QQuickItem *parent = nullptr);

    // Mounted children go here, not directly onto this item.
    QQuickItem *contentParent() override { return content_; }

    // ScrollViewProps never reached this class at all - MountingManager applied ViewProps
    // and stopped there, so every scroll-specific prop was silently dropped.
    void applyScrollProps(const ScrollViewProps &props);

    // Scrolls the least amount that brings `rect` - in this item's coordinates - fully
    // into view. Returns true if anything moved.
    bool revealRect(const QRectF &rect);

    // scrollTo, scrollToEnd and flashScrollIndicators - ScrollView's imperative API, and
    // through it every FlatList method an app uses to move a list: scrollToOffset,
    // scrollToIndex, scrollToEnd. They are commands, and nothing carried a command to a view
    // on this platform until recently, so all of them did nothing at all and said nothing.
    bool handleCommand(const std::string &name, const folly::dynamic &args) override;

public:
    // Offered a drag by the view that was pressed.
    //
    // Qt has a mechanism for this - setFiltersChildMouseEvents and a child event filter,
    // which is how Flickable does it - and it was never called here: 380 mouse events
    // reached the window and 12 reached views, and the filter saw none of them. Rather
    // than keep guessing at why, the gesture is offered upwards by the item that actually
    // gets the press, which is a path this platform has evidence for.
    //
    // Returns true once it has taken the gesture, at which point it holds the mouse grab
    // and the caller should stop treating the drag as its own.
    bool offerDrag(const QPointF &startScenePoint, const QPointF &scenePoint);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    // The wheel that both of this platform's pointers carry. Nothing had ever overridden
    // this, so QQuickItem's own wheelEvent ignored it, it propagated up to the window and
    // died there - a scroll view under the cursor did not move a pixel.
    void wheelEvent(QWheelEvent *event) override;
    // A grab can be taken away as well as given up - by a modal opening over the list, by
    // the item being hidden, by the window losing the pointer. Qt says so here and nowhere
    // else, and a drag that ends this way must still report that it ended.
    void mouseUngrabEvent() override;

private:
    bool beginOrContinueDrag(const QPointF &scenePoint);
    void endDrag();

    // The two ends of a drag, which React Native names onScrollBeginDrag and
    // onScrollEndDrag. They are the only signal an app has for "the viewer has hold of it"
    // as opposed to "it is coasting" - onScroll alone cannot tell those apart, and an app
    // that pauses a carousel, hides a header or holds off a fetch while the list is being
    // dragged has nothing else to listen to.
    void emitScrollBeginDrag() const;
    // `settleTo` is the content POSITION the release is about to animate to, in the same
    // units content_->x()/y() are in; it becomes targetContentOffset, negated.
    void emitScrollEndDrag(const QPointF &settleTo) const;

    // Everything a ScrollEvent says about where the content is right now. Four call sites
    // built some subset of this by hand and the momentum pair filled in contentOffset
    // alone, so an app reading contentSize off onMomentumScrollEnd got a zero.
    ScrollEvent currentScrollEvent() const;

    // How fast the content was moving when the finger left, in points per millisecond and
    // in the direction the content offset grows. See the definition for why it is measured
    // over a window rather than from the last pair of points.
    QPointF dragVelocity() const;
    // How far the release velocity would carry the content if nothing stopped it, as a
    // DELTA in content position - the same units scrollBy takes. Zero when the gesture
    // ended too slowly to be a flick at all, which is what keeps a deliberate stop from
    // creeping onwards after the finger has gone.
    QPointF flickProjection() const;
    // Where the content should come to rest, given that it is heading for `projected` -
    // which is a content POSITION, already clamped to the scrollable range by the caller.
    // Returns `projected` untouched when nothing asks it to settle anywhere in particular,
    // so a caller with nothing to project (the wheel, a drag with no speed left in it)
    // passes the current position and gets today's answer.
    QPointF settleTarget(const QPointF &projected) const;
    // Animates to an offset, reporting it as momentum so that a list virtualising on
    // onMomentumScrollEnd behaves the way it does on other platforms. A duration of -1
    // means the one decelerationRate implies for a settle; a flick names its own, because
    // the distance it covers is not the distance a snap covers.
    void animateTo(const QPointF &offset, int durationMs = -1);
    // How long a coast of `travelled` points should take when the decay was aiming for
    // `asked`. See the definition: it is the same exponential, solved for time.
    int flickDuration(qreal asked, qreal travelled) const;
    // The wheel stopped turning. Settles onto a snap point if one was asked for, and
    // delivers the last offset of the gesture whether or not it did.
    void settleAfterWheel();
    // Moves the content by a delta, clamped to the scrollable range. Returns what it
    // actually moved by, so a drag that hits the end stops tracking the pointer.
    QPointF scrollBy(const QPointF &delta);

    // The scrollable range, which contentInset widens: React Native lets content start
    // below the top edge and end above the bottom one.
    qreal minOffsetX() const;
    qreal minOffsetY() const;
    qreal maxOffsetX() const;
    qreal maxOffsetY() const;

    // automaticallyAdjustKeyboardInsets: how much of THIS scroll view LG's on-screen
    // keyboard is covering, expressed as an inset at whichever end of it the panel is over.
    // Only one of the two is ever non-zero, and both are zero unless the app asked for this
    // and the panel really does overlap this view. See the definition for what the overlap
    // means when the panel's rectangle is in window coordinates.
    QMarginsF keyboardInsets() const;
    // The panel appeared, moved or went away. Re-clamps the offset into the range the new
    // inset gives, and lifts whatever is focused in here out from under it.
    void keyboardPanelChanged();
    // The focused view inside this one, if focus is in here at all. Found by walking rather
    // than asked of the focus manager, because what is wanted is the focused view *in this
    // subtree* - focus elsewhere on the screen is not this list's business.
    WebOSView *focusedDescendant() const;
    // keyboardDismissMode: put the panel away because a drag has begun, if the app asked
    // for that and there is a panel to put away. See the definition for what "dismiss"
    // has to mean on a platform where the panel's life is tied to focus.
    void dismissKeyboardForDrag();

    // Draws the two indicators, and keeps them fading.
    void updateIndicators(QSGNode *root);
    void showIndicators();

    QPointF dragLastScenePoint_;
    QPointF dragStartScenePoint_;
    bool dragging_{false};
    bool pressed_{false};
    // directionalLockEnabled: which axis this particular drag was allowed to move on,
    // decided once from the travel that broke the slop and held for the rest of the drag.
    enum class DragAxis { Free, Horizontal, Vertical };
    DragAxis dragAxis_{DragAxis::Free};
    // Distance the content has moved since the last velocity sample was taken, and when
    // that was. Only meaningful while dragging_.
    QPointF dragMovedSinceSample_;
    QPointF dragVelocity_;
    QElapsedTimer sinceDragSample_;

public:

    // Where the content currently sits, and how big it is. React Native's virtualisation -
    // <FlatList> deciding which rows exist - is driven entirely by these numbers arriving
    // as onScroll, so a platform that scrolls without reporting it renders a list that
    // never fills in.
    // `force` bypasses scrollEventThrottle. The last event of a gesture must always be
    // delivered or JavaScript's idea of the offset stays wherever the throttle happened to
    // stop - which is a stale number that never corrects itself.
    void emitScrollEvent(bool force = false) const;

private:
    QSizeF contentSize() const;

    QQuickItem *content_;

    bool scrollEnabled_{true};
    bool showsVerticalIndicator_{true};
    bool showsHorizontalIndicator_{true};
    bool persistentIndicators_{false};
    bool centerContent_{false};
    bool insetApplied_{false};
    QPointF lastRequestedOffset_{-1, -1};
    bool pagingEnabled_{false};
    // In item units. Zero means no interval snapping.
    qreal snapToInterval_{0};
    std::vector<qreal> snapToOffsets_;
    ScrollViewSnapToAlignment snapAlignment_{ScrollViewSnapToAlignment::Start};
    bool snapToStart_{true};
    bool snapToEnd_{true};
    // decelerationRate scales how long the settle takes. React Native's "normal" is 0.998
    // and "fast" 0.99; the faster the rate, the shorter the animation.
    qreal decelerationRate_{0.998};
    bool disableIntervalMomentum_{false};
    bool directionalLock_{false};
    QVariantAnimation settle_;
    // A wheel has no release to settle on - it is a stream of steps with no end marked in
    // it - so the end of one is a quiet moment rather than an event. Restarted by every
    // notch; what it fires is settleAfterWheel().
    QTimer wheelSettle_;
    QColor indicatorColor_{0, 0, 0, 128};
    // react-native-tvos' focus-scroll knobs. See applyProps for what the defaults mean.
    bool scrollAnimationEnabled_{true};
    // 24 here must stay equal to kRevealMargin in the .cpp, which is where the value is
    // explained; this is only the value before any props have been applied.
    qreal snapToItemPadding_{24};
    QMarginsF contentInset_;
    QMarginsF indicatorInsets_;
    // The two props that could not be answered until this port knew where LG's on-screen
    // keyboard was (#28). Both default to off, so a scroll view in an app that sets neither
    // does not read the panel, does not register an observer, and behaves exactly as it did.
    bool adjustKeyboardInsets_{false};
    ScrollViewKeyboardDismissMode keyboardDismissMode_{ScrollViewKeyboardDismissMode::None};
    // Whether this view has asked to be told when the panel moves. Registered on the first
    // prop update that wants it and never withdrawn - the registration is dropped when this
    // item is destroyed, and an app that turns the prop off keeps a callback that finds
    // nothing to do, which is cheaper than a way to unregister that nothing else needs.
    bool watchingKeyboard_{false};
    // Milliseconds React Native asked for between onScroll events. Zero means every one.
    int scrollEventThrottleMs_{0};
    mutable QElapsedTimer sinceLastScrollEvent_;

    QSGNode *indicatorRoot_{nullptr};
    QSGGeometryNode *verticalIndicator_{nullptr};
    QSGGeometryNode *horizontalIndicator_{nullptr};
    WebOSDecorationMaterial *verticalIndicatorMaterial_{nullptr};
    WebOSDecorationMaterial *horizontalIndicatorMaterial_{nullptr};
    // 1 while scrolling, fading to 0 a moment after it stops - unless the app asked for
    // them to stay.
    qreal indicatorOpacity_{0};
    QVariantAnimation indicatorFade_;
};

}  // namespace facebook::react::webos
