/*
 * Which view the remote is pointing at.
 *
 * A television has no pointer: the only way to reach anything is to move a highlight with
 * four arrow keys and activate it with one more. React Native's core has no focus model
 * for that, so a webOS platform has to decide two things for itself, and this is where
 * both are decided. The vocabulary is not this port's invention: it builds against
 * react-native-tvos, whose nextFocus*, hasTVPreferredFocus and trapFocus* props an app
 * written for Apple TV or Android TV already uses.
 *
 * **What can be focused.** A view is focusable when its `focusable` prop is true - the same
 * signal react-native-tvos uses. React Native's own <Pressable> and <Touchable*> set it by
 * default, so the components an app already uses for tappable things become the things the
 * remote can land on, with nothing platform-specific in the app's JSX, while a bare <View>
 * does not become a focus target. It was `accessible` once; see the comment in
 * WebOSView::applyProps for why that rule had to go, which is that it made this platform a
 * second focus engine for any app that had brought its own.
 *
 * **Where a key goes.** Geometrically, from the focused view's rectangle: candidates that
 * lie in the direction pressed, scored by how far they are along that axis and how far off
 * to the side. This is spatial navigation, the same idea as Android's FocusFinder, and it
 * is the DEFAULT rather than the only rule: an explicit nextFocusUp/Down graph as the only
 * mechanism puts the burden on every app and gets a runtime-reordering list wrong, but as
 * an override it says the one thing geometry cannot work out - that this rail's visual
 * order is not its focus order. So an app that says nothing is navigable anyway, and an
 * app that knows better names a tag and is obeyed. handleKey reads the override first.
 *
 * Geometry alone is not quite enough, though. Leaving a rail at its fifth item and coming
 * back should return to the fifth item, not to whichever one happens to be nearest the
 * place focus came from - every television interface behaves this way, and one that does
 * not feels broken in a way viewers notice immediately. So each scrolling container
 * remembers the last thing focused inside it, and focus entering from outside is redirected
 * there.
 *
 * **What may be focused AT ALL**, which is a third question and the one this file got
 * wrong for a long time in three different-looking ways. A television screen has layers:
 * a navigator's cards stack, a dialog opens over a page, an app rolls its own overlay.
 * The screen underneath stays MOUNTED - @react-navigation/stack only detaches inactive
 * screens on web, Android and Apple, and CardStack.js decides that from Platform.OS - so
 * every control on it is still focusable, still has a rectangle, and is still invisible.
 *
 * One rule answers for all of it: focus may go to anything that is not PAINTED BEHIND the
 * frontmost screen. See frontmostScreen() and paintedBehind() below, which say why it is
 * paint order and not tree containment, and settleFocusAfterTransaction, findFirstFocusable,
 * findNearest, findInDirection and pointerPressed, which is the list of everything that
 * consults it. That list is the actual fix, and it is the part to keep whole: placement
 * used to consult one rule and the arrow-key search another, so a key could reach a control
 * the viewer could not see and OK could press it, and the settle afterwards only put the
 * highlight back - after the press had been delivered.
 *
 * Every entry on that list was a separate-looking bug before it joined. pointerPressed was
 * the last, and it is worth naming because it shows the shape: a Magic Remote click passed
 * through a covering view that had said `pointerEvents="box-none"`, moved the highlight to
 * a control behind it, and stranded it there - no arrow key could move it off, because the
 * arrow keys had already been taught the rule and would not score anything behind the
 * screen. A new way to place focus that does not ask this question does not fail loudly; it
 * fails as a remote that stops responding.
 *
 * Two things deliberately do NOT ask it, and both are an app stating an intent rather than
 * the platform guessing one: requestFocus(), which is requestTVFocus() from JavaScript, and
 * the nextFocus* override in handleKey. An app naming a tag has said something the geometry
 * cannot, and the specific statement beats the general rule.
 *
 * Explicit containment sits on top of that, not instead of it. accessibilityViewIsModal and
 * the four trapFocus* props name a SUBTREE that focus may not leave, which is a stricter
 * statement than z-order and one that a trapping row - not a screen at all - could not
 * make any other way.
 */
#pragma once

#include <react/renderer/core/ReactPrimitives.h>

#include <QtCore/QRectF>

class QQuickItem;

#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react::webos {

class WebOSView;

class FocusManager {
public:
    // Directions, as the key names KeyInput produces.
    static bool isDirection(const std::string &key);

    // The one focus manager, so that a view can hand it a pointer press without every
    // WebOSView carrying a back-pointer to the mounting layer. There is exactly one per
    // app - MountingManager owns it, and there is one MountingManager - and rn-host's
    // --grab and --smoke runs are one app each. Null before the first mount and after
    // teardown, which is why every caller checks.
    static FocusManager *active();

    FocusManager();
    ~FocusManager();
    FocusManager(const FocusManager &) = delete;
    FocusManager &operator=(const FocusManager &) = delete;

    void viewMounted(Tag tag, WebOSView *view);
    // About to be unparented. Separate from viewUnmounted because by the time the Delete
    // arrives the item has already been detached from the scene, so absoluteRect() no
    // longer knows where it WAS - and where it was is the whole answer to #21. Called for
    // every Remove, and only interesting when the focused view is at or under it.
    void viewDetached(Tag tag);
    void viewUnmounted(Tag tag);
    // Layout or focusability changed; the current focus may no longer be valid.
    void viewUpdated(Tag tag);

    // A pointer press landed on `tag`, or on something inside it. Moves focus to the
    // nearest focusable at-or-above it so that the highlight follows the Magic Remote and
    // the next arrow key continues from what was just clicked - see #23, and the note in
    // WebOSView::mousePressEvent for why a HOVER deliberately does not do this.
    //
    // Declines when that control is painted behind the frontmost screen or outside a
    // trapping subtree, which is the same rule the arrow keys obey; the touch is still
    // delivered. See the note in the definition for the box-none case that makes this
    // reachable at all.
    void pointerPressed(Tag tag);

    // Where mounted views hang, so that the topmost branch of the tree can be found.
    void setRootItem(QQuickItem *rootItem) { rootItem_ = rootItem; }

    // Called once per mounting transaction. Puts focus somewhere sensible when nothing
    // holds it, which on a television is the difference between a screen being usable and
    // the remote appearing dead until an arrow key is pressed.
    void settleFocusAfterTransaction();

    // Returns true when the key was consumed by focus movement or activation.
    // `pressed` because a touch has two ends. Only Enter has anything to do on the way
    // up - it finishes the touch activatePress opened - and everything else is answered on
    // the way down as before.
    bool handleKey(const std::string &key, bool pressed);

    Tag focusedTag() const { return focusedTag_; }

    // Asked for by a view that wants focus on its own account - a <TextInput autoFocus>,
    // which has to be granted through the focus manager rather than Qt's own focus,
    // because on a television focus is this class's idea and nothing else's.
    void requestFocus(Tag tag);

    // The other half of that: an app asking that this view NOT hold focus any more, which
    // is TextInput.blur() and View.blur(). Does nothing if the view is not the focused one,
    // so a stale blur cannot steal focus from somewhere else.
    //
    // Leaves nothing focused, deliberately. The alternative - guessing where focus should
    // go instead - is a guess, and handleKey already recovers: with no focused view the
    // next arrow key takes the first focusable one.
    void releaseFocus(Tag tag);

private:
    void focus(Tag tag);
    // Scrolls whatever containers are needed so that a newly focused view is on screen.
    static void revealInAncestors(WebOSView *view);
    // The innermost visible view that traps focus in EVERY direction - which is what a
    // modal is, now that accessibilityViewIsModal is expressed as trapsFocusFor. Focus
    // belongs inside it whatever else is mounted and wherever focus happens to be, which
    // is the one thing a per-direction barrier walked from the focused view cannot say.
    QQuickItem *totalContainmentBranch() const;
    // The barrier that applies to moving `key` from `from`: total containment if anything
    // declares it, otherwise the innermost ancestor trapping this one direction.
    QQuickItem *focusBarrier(WebOSView *from, const std::string &key) const;
    // The innermost visible view whose autoFocus has not been acted on yet. Innermost for
    // the same reason as modalFocusBranch: a container that appears inside another one is
    // the one that just appeared.
    WebOSView *pendingAutoFocusBranch() const;
    // Follows a TVFocusGuideView's destinations to where focus should actually land. A
    // guide view is reachable by geometry precisely so that reaching it can be turned into
    // going somewhere else; this is where that happens.
    Tag resolveDestination(Tag tag) const;
    // OK going down and OK coming up, as the two halves of one touch.
    //
    // Together they used to be one call that emitted onTouchStart and onTouchEnd back to
    // back, which is why onLongPress could never fire (#19): Pressability arms its
    // long-press timer on the touch start and clears it on the touch end, so the timer was
    // cancelled in the tick it was armed and delayLongPress, unstable_pressDelay and
    // pressRetentionOffset were all configuring something that could not happen. A held OK
    // does produce a real interval on the hardware - measured on uh6100, down at t=0.002
    // and up at t=3.002 for a three-second hold of the Magic Remote's OK - so the duration
    // to give the touch is simply the duration the button was held.
    void activatePress();
    void activateRelease();
    // Ends an activation whose key-up is never going to arrive - the view was unmounted
    // under the viewer's thumb, or the window lost the keyboard mid-press and the release
    // went somewhere else. Sent as a CANCEL rather than an end: the viewer never let go
    // while looking at this control, so it must not count as a press.
    void cancelActivation();
    WebOSView *viewForTag(Tag tag) const;
    // Absolute rectangle, since views are positioned relative to their parents.
    QRectF absoluteRect(const WebOSView *view) const;

    // WHICH SUBTREE MAY RECEIVE FOCUS - one rule, consulted by everything.
    //
    // #7, #22 and the trapping half of #9 were one defect: settleFocusAfterTransaction
    // restricted PLACEMENT to a branch while findInDirection filtered only by
    // focusBarrier, so every mounted focusable was a candidate for every arrow key and
    // the settle afterwards could only put the highlight back AFTER Enter had already
    // pressed something behind a dialog. These four now answer for both.
    //
    // The frontmost visible view that covers the television, and that has anything
    // focusable painted at or in front of it. Replaces topmostFocusBranch(), which
    // scanned only rootItem_->childItems() and so saw the WRAPPER of a hand-rolled
    // overlay rather than either card inside it (#22).
    QQuickItem *frontmostScreen() const;
    // True when `item` is painted BEFORE `screen` and is not inside it - which on a
    // television means the viewer cannot see it, whatever the focus props say.
    //
    // Paint order rather than isUnder(), and that is the load-bearing part: the mounted
    // item tree is NOT the React tree. Fabric parents a view only under an ancestor that
    // forms a STACKING CONTEXT and hoists the children of everything else up to the
    // nearest one that does, so a <View style={{flex:1, backgroundColor:'#111'}}> - which
    // forms a view but not a stacking context - arrives with its buttons as SIBLINGS of
    // it under the root. Measured with RN_WEBOS_FOCUS on examples/focus/tvapi and on
    // every probe written for #7: "is this focusable inside the top screen" answers no
    // for those and strands the remote, while "is it painted in front of it" answers yes.
    static bool paintedBehind(const QQuickItem *item, const QQuickItem *screen);
    // Does `item` fill the television? The test topmostFocusBranch made against the
    // root's direct children, made against an ABSOLUTE rectangle so it can be asked of
    // any item at any depth.
    bool coversScreen(const WebOSView *view) const;
    static bool isUnder(const QQuickItem *item, const QQuickItem *ancestor);

    // Restricted to `branch` when one is given - an autoFocus container, a focus guide's
    // destination, a modal - and ALWAYS to what is not behind the frontmost screen.
    //
    // textFieldsEligible splits the two cases firstInReadingOrder used to serve with one
    // answer (#20). Automatic placement keeps skipping text fields, because a screen
    // mounting must not raise LG's on-screen keyboard; the recovery in handleKey does
    // not, because a viewer pressing a key IS somebody asking.
    Tag findFirstFocusable(const QQuickItem *branch = nullptr,
                           bool textFieldsEligible = false) const;
    // The reading-order half of that, on its own so hasTVPreferredFocus on a CONTAINER can
    // ask for the first focusable thing inside it without recursing into itself.
    Tag firstInReadingOrder(const QQuickItem *branch, bool textFieldsEligible = false) const;
    // The focusable nearest a rectangle that is no longer there: where focus goes when the
    // view holding it was unmounted (#21). Android re-targets the nearest focusable to the
    // removed view's last rectangle, and a list that drops its focused row must not throw
    // the highlight back to the top of the screen.
    Tag findNearest(const QRectF &origin) const;
    Tag findInDirection(const std::string &key) const;
    // The innermost view at or above `from` that declares trapFocus<direction>. Focus may
    // not leave it in that direction. Null when nothing traps.
    WebOSView *trappingAncestor(WebOSView *from, const std::string &key) const;
    QQuickItem *rootItem_{nullptr};
    // If `tag` sits inside a container that remembers a different child, that child.
    Tag rememberedInsteadOf(Tag tag) const;
    void rememberFocus(Tag tag);

    // Container tag -> the tag last focused inside it.
    //
    // Both sides are tags, and that is deliberate. It used to be keyed by the container's
    // QQuickItem*, on the reasoning that a container is identified by identity - but the
    // prune in viewUnmounted walks the map comparing the VALUE, so nothing could erase an
    // entry by its key, and a key belonging to an unmounted container is a freed address
    // that rememberedInsteadOf then compares its way past. Measured on the host it never
    // survives in practice: the remembered child's Delete arrives in the same transaction
    // as its container's, and the value prune catches it. That is luck about mounting
    // order, not a guarantee, and the failure it is one allocator reuse away from is
    // restoring focus into a container that merely inherited the address. A tag is erasable
    // by the same unmount that retires it, cannot be dereferenced, and is not reused -
    // React allocates them from a counter that only goes up.
    std::unordered_map<Tag, Tag> lastFocusedIn_;

    std::unordered_map<Tag, WebOSView *> views_;
    Tag focusedTag_{0};

    // The view an open activation belongs to, or 0 when no OK is being held. The touch is
    // ended on the view it STARTED on rather than on whatever holds focus at release time:
    // an app is free to move focus from its own onPressIn handler, and the release must
    // still reach the control the viewer is pressing rather than the one they moved to.
    Tag activationTag_{0};

    // Where the focused view was, recorded as it leaves the scene rather than read back
    // afterwards - a detached item's absoluteRect() is relative to nothing. Consumed by
    // the next settle and then cleared, so an ordinary re-render never sees it.
    QRectF unmountedFocusRect_;
    // Which view that rectangle belongs to. A Remove that is half of a reparent records a
    // rectangle and is never followed by a Delete, so without this the leftover would be
    // spent on the next unrelated deletion. See viewDetached and viewUnmounted.
    Tag unmountedFocusTag_{0};
    bool placeNearUnmounted_{false};
};

}  // namespace facebook::react::webos
