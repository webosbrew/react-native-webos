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
 * **What can be focused.** A view is focusable when its `accessible` prop is true. That is
 * the cross-platform prop meaning "this is an element a user interacts with", and React
 * Native's own <Pressable> and <Touchable*> set it by default - so the components an app
 * already uses for tappable things become the things the remote can land on, with nothing
 * platform-specific in the app's JSX.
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

    void viewMounted(Tag tag, WebOSView *view);
    void viewUnmounted(Tag tag);
    // Layout or focusability changed; the current focus may no longer be valid.
    void viewUpdated(Tag tag);

    // Where mounted views hang, so that the topmost branch of the tree can be found.
    void setRootItem(QQuickItem *rootItem) { rootItem_ = rootItem; }

    // Called once per mounting transaction. Puts focus somewhere sensible when nothing
    // holds it, which on a television is the difference between a screen being usable and
    // the remote appearing dead until an arrow key is pressed.
    void settleFocusAfterTransaction();

    // Returns true when the key was consumed by focus movement or activation.
    bool handleKey(const std::string &key);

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
    void activate();
    WebOSView *viewForTag(Tag tag) const;
    // Absolute rectangle, since views are positioned relative to their parents.
    QRectF absoluteRect(const WebOSView *view) const;
    // The last child of the root that has anything focusable under it - which is the
    // screen on top, because siblings are painted in order and a navigator appends.
    QQuickItem *topmostFocusBranch() const;
    static bool isUnder(const QQuickItem *item, const QQuickItem *ancestor);
    // Restricted to `branch` when one is given, so that focus cannot land on a screen
    // buried under the one being looked at.
    Tag findFirstFocusable(const QQuickItem *branch = nullptr) const;
    // The reading-order half of that, on its own so hasTVPreferredFocus on a CONTAINER can
    // ask for the first focusable thing inside it without recursing into itself.
    Tag firstInReadingOrder(const QQuickItem *branch) const;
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
};

}  // namespace facebook::react::webos
