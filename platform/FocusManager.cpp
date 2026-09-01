#include "FocusManager.h"

#include <QtCore/QtGlobal>
#include <cstdio>

#include <chrono>

#include "WebOSScrollView.h"
#include "WebOSTextInputView.h"
#include "WebOSView.h"

#include <QtQuick/QQuickWindow>

#include <react/renderer/components/view/TouchEventEmitter.h>

#include <algorithm>
#include <iterator>
#include <cmath>
#include <limits>

namespace facebook::react::webos {

namespace {

// How much an offset to the side counts against a candidate. Above 1 so that a view
// directly below wins over one that is slightly closer but far off to the left - which is
// what makes a column of buttons behave like a column.
constexpr qreal kCrossAxisPenalty = 2.0;

}  // namespace

bool FocusManager::isDirection(const std::string &key) {
    return key == "ArrowUp" || key == "ArrowDown" || key == "ArrowLeft" || key == "ArrowRight";
}

void FocusManager::viewMounted(Tag tag, WebOSView *view) {
    views_.emplace(tag, view);
}

void FocusManager::viewUnmounted(Tag tag) {
    // Both halves of the entry, because this view may be either one: the CONTAINER that
    // remembered, or the child it remembered. Only the child half used to be pruned - the
    // map was keyed by the container's QQuickItem* and walked comparing the value - which
    // left the container's own key unerasable, and pointing at freed memory the moment the
    // container went. See the note on lastFocusedIn_ for why that survived review: in
    // practice the child's Delete arrives in the same transaction and takes the entry with
    // it. Keyed by tag now, so both prunes are the same erase and neither is an address.
    lastFocusedIn_.erase(tag);
    for (auto entry = lastFocusedIn_.begin(); entry != lastFocusedIn_.end();) {
        entry = entry->second == tag ? lastFocusedIn_.erase(entry) : std::next(entry);
    }
    views_.erase(tag);
    if (focusedTag_ == tag) {
        focusedTag_ = 0;
    }
}

void FocusManager::releaseFocus(Tag tag) {
    if (focusedTag_ != tag || tag == 0) {
        return;
    }
    if (auto *view = viewForTag(tag)) {
        view->setFocused(false);
        if (const auto &emitter = view->eventEmitter()) {
            emitter->onBlur();
        }
    }
    focusedTag_ = 0;
}

void FocusManager::requestFocus(Tag tag) {
    auto *view = viewForTag(tag);
    if (view == nullptr || !view->isFocusable() || focusedTag_ == tag) {
        return;
    }
    focus(tag);
}

void FocusManager::viewUpdated(Tag tag) {
    // A view that stopped being focusable while holding focus would trap every key.
    if (focusedTag_ == tag) {
        auto *view = viewForTag(tag);
        if (view == nullptr || !view->isFocusable()) {
            focusedTag_ = 0;
        }
    }
}

bool FocusManager::isUnder(const QQuickItem *item, const QQuickItem *ancestor) {
    for (const QQuickItem *walk = item; walk != nullptr; walk = walk->parentItem()) {
        if (walk == ancestor) {
            return true;
        }
    }
    return false;
}

QQuickItem *FocusManager::topmostFocusBranch() const {
    if (rootItem_ == nullptr) {
        return nullptr;
    }
    // The window, not the item: mounted views hang off the window's contentItem, whose own
    // size is not what an app laid out against.
    QSizeF windowSize(rootItem_->width(), rootItem_->height());
    if (windowSize.isEmpty() && rootItem_->window() != nullptr) {
        windowSize = QSizeF(rootItem_->window()->width(), rootItem_->window()->height());
    }
    if (windowSize.isEmpty()) {
        return nullptr;
    }

    // A screen, meaning something that covers the whole television. Siblings are painted in
    // order, so the last such child is the one in front - which is what a navigator's top
    // card is, and what focus should be confined to while it is there.
    //
    // The restriction only applies when such a thing exists. React Native flattens views it
    // marks collapsable, so an ordinary app's tree arrives with no container at all: the
    // buttons, the text and LogBox's notification strip all become siblings of the root.
    // There is no screen to be inside then, and reading order over everything is both the
    // right answer and the only one available.
    const QList<QQuickItem *> children = rootItem_->childItems();
    for (auto child = children.crbegin(); child != children.crend(); ++child) {
        if ((*child)->width() < windowSize.width() || (*child)->height() < windowSize.height()) {
            continue;
        }
        for (const auto &[tag, view] : views_) {
            if (view->isFocusable() && isUnder(view, *child)) {
                return *child;
            }
        }
    }
    return nullptr;
}

// The innermost mounted view that traps in all four directions. Innermost because a modal
// opened from a modal should hold focus rather than handing it back.
QQuickItem *FocusManager::totalContainmentBranch() const {
    QQuickItem *found = nullptr;
    int bestDepth = -1;
    for (const auto &[tag, view] : views_) {
        if (view == nullptr || !view->isVisible()) {
            continue;
        }
        if (!view->trapsFocusFor("ArrowUp") || !view->trapsFocusFor("ArrowDown") ||
            !view->trapsFocusFor("ArrowLeft") || !view->trapsFocusFor("ArrowRight")) {
            continue;
        }
        int depth = 0;
        for (const QQuickItem *walk = view; walk != nullptr; walk = walk->parentItem()) {
            ++depth;
        }
        if (depth > bestDepth) {
            bestDepth = depth;
            found = view;
        }
    }
    return found;
}

WebOSView *FocusManager::pendingAutoFocusBranch() const {
    WebOSView *found = nullptr;
    int bestDepth = -1;
    for (const auto &[tag, view] : views_) {
        if (view == nullptr || !view->wantsAutoFocus() || !view->isVisible()) {
            continue;
        }
        int depth = 0;
        for (const QQuickItem *walk = view; walk != nullptr; walk = walk->parentItem()) {
            ++depth;
        }
        if (depth > bestDepth) {
            bestDepth = depth;
            found = view;
        }
    }
    return found;
}

void FocusManager::settleFocusAfterTransaction() {
    // The card underneath is not hidden. @react-navigation/stack only detaches inactive
    // screens on web, Android and Apple - CardStack.js decides that from Platform.OS - so
    // on a television the previous screen stays mounted, stays marked focusable, and is
    // simply covered by an opaque one. Nothing about the view itself changed, so no
    // mutation reports it, and asking whether the focused view still exists answers yes.
    //
    // Z-order is what actually distinguishes them, and it needs no cooperation from the
    // navigator: focus belongs in the frontmost branch that has anything focusable.
    // May be null, which means "nothing covers the screen" rather than "give up".
    QQuickItem *branch = topmostFocusBranch();

    // A modal subtree wins over z-order: accessibilityViewIsModal says focus belongs
    // inside it whatever else is mounted, and a <Modal> that lets the remote wander onto
    // the screen behind it is worse than one that traps focus.
    if (QQuickItem *contained = totalContainmentBranch()) {
        branch = contained;
    }

    // autoFocus, before the "whoever holds focus keeps it" rule below and deliberately so:
    // that rule exists to stop a re-render stealing the highlight from the viewer, and
    // autoFocus is the one case where a container is entitled to take it anyway. Honoured
    // once - wantsAutoFocus goes false the moment it lands - so the next transaction is
    // governed by the ordinary rules again and the viewer can move the highlight out.
    //
    // Nothing is marked when there is nothing focusable inside yet: a container can be
    // mounted a transaction before its children are, and giving up on the first empty look
    // would make autoFocus depend on how a screen happens to be committed.
    if (WebOSView *pending = pendingAutoFocusBranch()) {
        const Tag inside = findFirstFocusable(pending);
        if (inside != 0) {
            pending->markAutoFocusHonoured();
            focus(inside);
            return;
        }
    }

    auto *focused = viewForTag(focusedTag_);
    if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
        fprintf(stderr, "[focus] transaction: root children=%d branch=%gx%g focused=%d\n",
                rootItem_ != nullptr ? rootItem_->childItems().size() : -1,
                branch != nullptr ? branch->width() : -1,
                branch != nullptr ? branch->height() : -1,
                static_cast<int>(focusedTag_));
        if (rootItem_ != nullptr) {
            for (auto *child : rootItem_->childItems()) {
                fprintf(stderr, "[focus]   child %gx%g at %g,%g visible=%d\n", child->width(),
                        child->height(), child->x(), child->y(), child->isVisible() ? 1 : 0);
            }
        }
    }
    if (focused != nullptr && focused->isFocusable() &&
        (branch == nullptr || isUnder(focused, branch))) {
        // A viewer who moved the highlight keeps it, whatever else the app re-renders -
        // this must not fight a list that appends rows or a button that changes its label.
        return;
    }

    // Not cleared first: focus() is what tells the view losing focus that it has, and
    // clearing this beforehand leaves it with no one to blur. The visible symptom is two
    // controls wearing a focus ring at once - the one behind a dialog, and the one in it.
    const Tag first = findFirstFocusable(branch);
    if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
        fprintf(stderr, "[focus] root children=%d branch=%gx%g first=%d\n",
                rootItem_ != nullptr ? rootItem_->childItems().size() : -1,
                branch != nullptr ? branch->width() : -1,
                branch != nullptr ? branch->height() : -1, static_cast<int>(first));
        for (const auto &[tag, view] : views_) {
            if (view->isFocusable()) {
                const QRectF r = absoluteRect(view);
                const QString label = view->testId().isEmpty() ? view->accessibilityLabel()
                                                               : view->testId();
                if (!label.isEmpty()) {
                    fprintf(stderr, "[focus]   \"%s\"\n", qPrintable(label));
                }
                fprintf(stderr, "[focus]   focusable %d at %g,%g %gx%g under=%d\n",
                        static_cast<int>(tag), r.x(), r.y(), r.width(), r.height(),
                        isUnder(view, branch) ? 1 : 0);
            }
        }
    }
    if (first != 0) {
        focus(rememberedInsteadOf(first));
    }
}

WebOSView *FocusManager::viewForTag(Tag tag) const {
    auto found = views_.find(tag);
    return found == views_.end() ? nullptr : found->second;
}

QRectF FocusManager::absoluteRect(const WebOSView *view) const {
    // Fabric's frames are relative to the parent, and so are QQuickItem's, so walking up
    // is what turns one into a screen position that directions can be compared in.
    qreal x = 0;
    qreal y = 0;
    for (const QQuickItem *item = view; item != nullptr; item = item->parentItem()) {
        x += item->x();
        y += item->y();
    }
    return QRectF(x, y, view->width(), view->height());
}

// The topmost-leftmost focusable view under `branch`, or under everything when branch is
// null. Reading order, which is the answer when nothing has said anything better.
Tag FocusManager::firstInReadingOrder(const QQuickItem *branch) const {
    Tag best = 0;
    QPointF bestOrigin;
    for (const auto &[tag, view] : views_) {
        if (!view->isFocusable()) {
            continue;
        }
        if (branch != nullptr && !isUnder(view, branch)) {
            continue;
        }
        // Never a text field, when nobody asked. Focusing one raises LG's on-screen
        // keyboard, and a keyboard that covers half the television because a screen
        // happened to mount is worse than a screen with nothing focused. Arrow keys still
        // reach it; a viewer choosing to type is a different thing from a screen deciding
        // they are about to.
        if (dynamic_cast<const WebOSTextInputView *>(view) != nullptr) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        if (best == 0 || rect.y() < bestOrigin.y() ||
            (rect.y() == bestOrigin.y() && rect.x() < bestOrigin.x())) {
            best = tag;
            bestOrigin = rect.topLeft();
        }
    }
    return best;
}

Tag FocusManager::findFirstFocusable(const QQuickItem *branch) const {
    // hasTVPreferredFocus first, and it is not a tiebreak. An app that marks the control
    // a screen should open on has said something reading order cannot express - the
    // "continue watching" button is rarely the topmost-leftmost thing on the screen. Only
    // when nothing claims it does reading order decide.
    //
    // Two views both claiming it is an app bug, but it must not be a bug that behaves
    // differently on each mount: views_ is an unordered_map, so "the first one found" is
    // whatever the hash table happens to hand back. The claimants are ranked by the same
    // reading order used below, which at least makes the wrong app deterministic.
    // A CONTAINER may claim it, not only a control, and that is the common spelling rather
    // than an edge case: <Switch> has no hasTVPreferredFocus of its own, so an app wraps it
    // in a <View> that carries the prop. Requiring the claimant to be focusable ITSELF made
    // every one of those silently do nothing - the wrapper is not focusable, so it was
    // skipped, and focus fell to reading order as though the prop had never been written.
    //
    // So a claimant counts if it is focusable, or if anything under it is; and in the second
    // case focus goes to the first focusable thing inside, in reading order, which is what
    // wrapping something in a preferred container means.
    WebOSView *preferredView = nullptr;
    QPointF preferredOrigin;
    for (const auto &[tag, view] : views_) {
        if (!view->hasTVPreferredFocus()) {
            continue;
        }
        if (branch != nullptr && !isUnder(view, branch)) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        if (preferredView == nullptr || rect.y() < preferredOrigin.y() ||
            (rect.y() == preferredOrigin.y() && rect.x() < preferredOrigin.x())) {
            preferredView = view;
            preferredOrigin = rect.topLeft();
        }
    }
    if (preferredView != nullptr) {
        if (preferredView->isFocusable()) {
            return preferredView->tag();
        }
        // Inside it, by reading order. Not a recursive call to this function: the container
        // is under itself, so it would claim preference again and never terminate.
        if (const Tag inside = firstInReadingOrder(preferredView); inside != 0) {
            return inside;
        }
        // A preferred container with nothing focusable in it says nothing useful; fall
        // through to reading order over everything.
    }

    // Topmost, then leftmost: reading order, which is where a viewer expects to start.
    return firstInReadingOrder(branch);
}

Tag FocusManager::findInDirection(const std::string &key) const {
    auto *current = viewForTag(focusedTag_);
    if (current == nullptr) {
        return 0;
    }
    const QRectF from = absoluteRect(current);
    const QPointF fromCenter = from.center();

    // Containment bounds the SEARCH, not just where focus settles: without this an arrow
    // key walks straight out of a dialog onto whatever is behind it, and the next Enter
    // presses something the viewer cannot see. Settling afterwards would put focus back,
    // which hides the bug rather than fixing it - the press has already happened.
    //
    // The same filter now serves trapFocus*, which used to be applied afterwards by
    // discarding the winning candidate. Filtering first is what lets a trapped container
    // offer its own next-best control instead of simply refusing to move, and for a modal
    // - four traps at once - that difference is the whole behaviour.
    const QQuickItem *modal = focusBarrier(current, key);

    Tag best = 0;
    qreal bestScore = std::numeric_limits<qreal>::max();
    for (const auto &[tag, view] : views_) {
        if (tag == focusedTag_ || !view->isFocusable()) {
            continue;
        }
        if (modal != nullptr && !isUnder(view, modal)) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        const QPointF center = rect.center();
        const qreal dx = center.x() - fromCenter.x();
        const qreal dy = center.y() - fromCenter.y();

        qreal along = 0;
        qreal across = 0;
        if (key == "ArrowUp") {
            along = -dy;
            across = std::abs(dx);
        } else if (key == "ArrowDown") {
            along = dy;
            across = std::abs(dx);
        } else if (key == "ArrowLeft") {
            along = -dx;
            across = std::abs(dy);
        } else {
            along = dx;
            across = std::abs(dy);
        }

        // Strictly in the direction pressed: a candidate level with the current view is
        // not "below" it, however close.
        if (along <= 0) {
            continue;
        }

        const qreal score = along + across * kCrossAxisPenalty;
        if (score < bestScore) {
            bestScore = score;
            best = tag;
        }
    }
    return best;
}

WebOSView *FocusManager::trappingAncestor(WebOSView *from, const std::string &key) const {
    // Innermost first, so a row inside a trapping page is the one that answers for a key
    // the row itself traps. `from` is included: a view may trap on its own account.
    for (QQuickItem *walk = from; walk != nullptr; walk = walk->parentItem()) {
        auto *view = dynamic_cast<WebOSView *>(walk);
        if (view != nullptr && view->trapsFocusFor(key)) {
            return view;
        }
    }
    return nullptr;
}

QQuickItem *FocusManager::focusBarrier(WebOSView *from, const std::string &key) const {
    // Total containment first, and it does not depend on where focus is: a dialog must
    // hold the remote even in the moment before focus has been placed inside it. A
    // per-direction trap is walked from the focused view instead, because that is what it
    // means - the containers this particular view sits inside.
    if (QQuickItem *contained = totalContainmentBranch()) {
        return contained;
    }
    return trappingAncestor(from, key);
}

Tag FocusManager::rememberedInsteadOf(Tag tag) const {
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        return tag;
    }

    // Outermost container first: entering a page returns to the rail you left, and only
    // then to the item you left within it.
    const WebOSScrollView *currentContainer = nullptr;
    for (QQuickItem *ancestor = view->parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        const auto *scroller = dynamic_cast<WebOSScrollView *>(ancestor);
        if (scroller == nullptr) {
            continue;
        }
        // Only when focus is coming from outside this container: moving *within* it is
        // ordinary geometric navigation, and redirecting that would pin focus in place.
        if (auto *previous = viewForTag(focusedTag_)) {
            bool cameFromInside = false;
            for (QQuickItem *item = previous->parentItem(); item != nullptr;
                 item = item->parentItem()) {
                if (item == ancestor) {
                    cameFromInside = true;
                    break;
                }
            }
            if (cameFromInside) {
                continue;
            }
        }
        currentContainer = scroller;
    }

    if (currentContainer == nullptr) {
        return tag;
    }
    auto remembered = lastFocusedIn_.find(currentContainer->tag());
    if (remembered == lastFocusedIn_.end()) {
        return tag;
    }
    // The remembered view may have been unmounted since - a list that reloaded, a row that
    // scrolled out of existence - in which case geometry decides after all.
    return viewForTag(remembered->second) != nullptr ? remembered->second : tag;
}

void FocusManager::rememberFocus(Tag tag) {
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        return;
    }
    for (QQuickItem *ancestor = view->parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        if (const auto *scroller = dynamic_cast<WebOSScrollView *>(ancestor)) {
            lastFocusedIn_[scroller->tag()] = tag;
        }
    }
}

Tag FocusManager::resolveDestination(Tag tag) const {
    // Bounded, because a guide view may name another guide view and an app is free to make
    // that a cycle. Eight hops is far past any real focus graph and cannot hang the remote.
    for (int hop = 0; hop < 8; ++hop) {
        WebOSView *view = viewForTag(tag);
        if (view == nullptr) {
            return tag;
        }
        const std::vector<Tag> &destinations = view->focusDestinations();
        if (destinations.empty()) {
            return tag;
        }
        Tag next = 0;
        for (const Tag candidate : destinations) {
            WebOSView *destination = viewForTag(candidate);
            if (destination == nullptr) {
                continue;
            }
            // A destination may be a control or a container, and an app has no reason to
            // care which: naming a row and naming the first button in it should both work.
            if (destination->isFocusable()) {
                next = candidate;
            } else {
                next = findFirstFocusable(destination);
            }
            if (next != 0) {
                break;
            }
        }
        if (next == 0 || next == tag) {
            // Every destination is gone or unfocusable. Staying on the guide view is wrong
            // - it is an empty region - but so is refusing to move, so this leaves the tag
            // as it is and lets the ordinary rules have it.
            return tag;
        }
        tag = next;
    }
    return tag;
}

void FocusManager::focus(Tag tag) {
    tag = resolveDestination(tag);
    if (tag == focusedTag_) {
        return;
    }

    if (auto *previous = viewForTag(focusedTag_)) {
        if (auto *input = dynamic_cast<WebOSTextInputView *>(previous)) {
            input->setFocused(false);
        } else {
            previous->setFocused(false);
        }
        if (const auto &emitter = previous->eventEmitter()) {
            emitter->onBlur();
        }
    }

    focusedTag_ = tag;

    if (auto *next = viewForTag(tag)) {
        if (auto *input = dynamic_cast<WebOSTextInputView *>(next)) {
            input->setFocused(true);
        } else {
            next->setFocused(true);
        }
        rememberFocus(tag);
        revealInAncestors(next);
        if (const auto &emitter = next->eventEmitter()) {
            emitter->onFocus();
        }
    }
}

void FocusManager::revealInAncestors(WebOSView *view) {
    // Every scroll view between here and the root gets a chance to move, innermost first,
    // because scrolling an inner one changes where the outer one sees this rectangle.
    QQuickItem *child = view;
    for (QQuickItem *ancestor = view->parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        auto *scrollView = dynamic_cast<WebOSScrollView *>(ancestor);
        if (scrollView == nullptr) {
            continue;
        }
        // mapRectToItem rather than arithmetic on x/y: the content item sits between the
        // focused view and the scroll view, and it is the thing that has been moved.
        const QRectF rect = child->mapRectToItem(scrollView,
                                                 QRectF(0, 0, child->width(), child->height()));
        scrollView->revealRect(rect);
        child = scrollView;
    }
}

void FocusManager::activate() {
    auto *view = viewForTag(focusedTag_);
    if (view == nullptr) {
        return;
    }
    const auto &emitter = view->eventEmitter();
    if (!emitter) {
        return;
    }

    // A touch at the middle of the view, down and immediately up. React Native's press
    // handling is the touch responder system, so this is what makes <Pressable> and the
    // Touchable* components work from a remote without knowing anything about one.
    const QRectF rect = absoluteRect(view);
    Touch touch{};
    touch.identifier = 0;
    touch.target = focusedTag_;
    touch.offsetPoint = {static_cast<Float>(rect.width() / 2),
                         static_cast<Float>(rect.height() / 2)};
    touch.pagePoint = {static_cast<Float>(rect.center().x()),
                       static_cast<Float>(rect.center().y())};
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

    TouchEvent down{};
    down.touches = {touch};
    down.changedTouches = {touch};
    down.targetTouches = {touch};

    // `touches` means the touches still on the glass, so it is empty once this one has
    // lifted - only `changedTouches` carries it. Sending the down event's payload again
    // tells React one touch is still active while none is, and its own bookkeeping says so:
    // "Cannot find single active touch", after which the responder system is left holding a
    // touch that never ends.
    TouchEvent up{};
    up.touches = {};
    up.changedTouches = {touch};
    up.targetTouches = {};

    emitter->onTouchStart(down);
    emitter->onTouchEnd(up);
}

bool FocusManager::handleKey(const std::string &key) {
    // The focused view gets first refusal on everything. A <TextInput> moves its caret
    // with left and right and takes Enter for a newline or a submit; it declines at the
    // ends, which is what lets one arrow key mean "move within this field" and then
    // "leave this field" with no mode the viewer has to know about.
    if (auto *focused = viewForTag(focusedTag_)) {
        if (focused->handleFocusKey(key)) {
            return true;
        }
    }

    if (key == "Enter") {
        if (focusedTag_ == 0) {
            return false;
        }
        activate();
        return true;
    }

    if (!isDirection(key)) {
        return false;
    }

    // Nothing focused yet - the first key press lands somewhere sensible rather than
    // being swallowed.
    if (viewForTag(focusedTag_) == nullptr) {
        const Tag first = findFirstFocusable();
        if (first == 0) {
            return false;
        }
        focus(first);
        return true;
    }

    // react-native-tvos' explicit focus graph, consulted BEFORE any rectangle is scored.
    //
    // Geometry is the default and stays the default - an app that says nothing gets
    // spatial navigation, which is the only thing that behaves sensibly for a list whose
    // contents change at runtime. But geometry cannot know that a rail's visual order is
    // not its focus order, and an app that does know should be able to say so. That is
    // what nextFocus* is for, and it is why it is read here rather than used as a tiebreak
    // inside the scoring: an override that only wins when geometry is undecided is not an
    // override.
    if (auto *focused = viewForTag(focusedTag_)) {
        if (const Tag named = focused->nextFocusFor(key); named != 0) {
            auto *target = viewForTag(named);
            // A tag that names nothing mounted, or something not focusable, falls through
            // to geometry rather than swallowing the key. An app whose target is on a
            // screen that has not mounted yet should not have a dead remote.
            if (target != nullptr && target->isFocusable()) {
                // NOT rememberedInsteadOf: a container's memory of where focus last was
                // is a guess about intent, and an app naming a tag has stated its intent.
                // The guess must not overrule the statement.
                //
                // A trap does not stop this either, and the order is deliberate: naming a
                // target outside a container that traps in the same direction is a
                // contradiction only the app could have written, and the specific
                // statement beats the general one.
                focus(named);
                return true;
            }
        }
    }

    const Tag next = findInDirection(key);
    if (next == 0) {
        // Nothing that way - but WHY there is nothing decides who else may act.
        //
        // A trap keeps focus inside a CONTAINER, which is a statement a row makes about
        // itself - "the remote does not leave me sideways" - while the view actually
        // holding focus is one of its buttons, which knows nothing about it. When a
        // barrier is what emptied the search, the key is CONSUMED rather than declined:
        // declining would let a container further up act on it, which is exactly what a
        // trap exists to prevent.
        if (auto *focused = viewForTag(focusedTag_)) {
            if (focusBarrier(focused, key) != nullptr) {
                return true;
            }
        }
        return false;
    }

    focus(rememberedInsteadOf(next));
    return true;
}

}  // namespace facebook::react::webos
