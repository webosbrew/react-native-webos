#include "FocusManager.h"

#include <QtCore/QtGlobal>
#include <cstdio>

#include <chrono>

#include "WebOSModalView.h"
#include "WebOSScrollView.h"
#include "WebOSTextInputView.h"
#include "WebOSView.h"

#include <QtQuick/QQuickWindow>

#include <glog/logging.h>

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

// Half a pixel of slack when asking whether an item fills the television. Yoga rounds
// frames to the pixel grid and QQuickItem holds them as qreal, so a screen laid out at
// 1279.9999 must still count as covering 1280 - and did not, in the first draft of
// coversScreen, which made the rule silently do nothing on some layouts.
constexpr qreal kCoverSlack = 0.5;

// The one manager. See FocusManager::active() in the header for why this exists rather
// than a back-pointer on every view.
FocusManager *g_active = nullptr;

// The order Qt will paint two SIBLINGS in. QQuickItemPrivate::paintOrderChildItems is a
// stable sort of childItems() by z, and it is private API, so the rule is repeated here
// rather than reached for: higher z paints later, and equal z keeps list order - which
// for mounted views is the order Fabric inserted them in, since MountingManager assigns
// z = the mutation's index (MountingManager.cpp:294).
bool siblingPaintsBefore(const QQuickItem *parent, const QQuickItem *a, const QQuickItem *b) {
    if (a->z() != b->z()) {
        return a->z() < b->z();
    }
    const QList<QQuickItem *> children = parent->childItems();
    return children.indexOf(const_cast<QQuickItem *>(a)) <
           children.indexOf(const_cast<QQuickItem *>(b));
}

// Reading order between two candidates: topmost, then whichever of them a reader of THIS
// app comes to first - leftmost normally, rightmost under `direction: 'rtl'` - and, only
// when two views stand on the very same edge, by tag.
//
// ONE function rather than the four copies of `y < y || (y == y && x < x)` this file had
// grown: firstInReadingOrder, findFirstFocusable's hasTVPreferredFocus claimant scan,
// findNearest's tie-break, and - as of #34 - findInDirection, which is the one that had
// never been written at all. Three spellings of a rule are three chances for it to drift,
// and the fourth site is the evidence that it does: every place that had to choose between
// two equal candidates arrived at the same idea independently, and the one place that did
// not simply took whatever the hash table offered. It is also what makes the rtl half below
// arrive everywhere at once instead of in whichever of the four somebody remembered.
//
// THE VERTICAL HALF DOES NOT DEPEND ON THE LANGUAGE, and the horizontal half does. rtl
// reverses the line, not the page: the top of the screen is the start of it for every
// reader. That asymmetry is the whole of #34's first half - firstInReadingOrder hard-coded
// topmost-then-LEFTMOST, so a row of one/two/three under `direction: 'rtl'` opened with the
// highlight on `three`, which is where that row ENDS.
//
// The reversal needs BOTH views to resolve right-to-left, and that is a deliberate choice
// rather than caution. The textbook rule orders two elements by the direction of their
// nearest common ancestor, and this cannot use it: Fabric flattens a view that forms no
// stacking context, so the rtl row is very often not a mounted item at all and its children
// arrive as siblings under an LTR root - the same reason paintedBehind cannot use tree
// containment either. What each view resolved for itself survives flattening; the ancestor
// does not. Requiring both to agree then means an app that is entirely rtl reads entirely
// right-to-left, an app that is entirely ltr is untouched to the pixel, and the only case
// that falls back to ltr is a comparison ACROSS the boundary between two differently
// directed subtrees - where the document direction is ltr anyway, because ReactHost.cpp:2325
// pins the surface to it.
//
// The tag is the last resort and it is deliberately not called a reading order, because it
// is not one: it is Fabric's creation counter, handed out two at a time as views are created
// (node_modules/react-native/Libraries/Renderer/implementations/ReactFabric-prod.js:7097,
// `nextReactTag += 2`), so of two views standing on the same edge the one React created
// first wins. That is nothing an app reasons about. But two superimposed rectangles have no
// reading order left to appeal to, and the alternative is not a better answer - it is
// unordered_map's iteration, which is a function of the hash and the allocator rather than
// of anything in the app. A wrong answer that is the SAME wrong answer every time is one a
// viewer can describe and a developer can reproduce; that is the whole of what this buys.
bool precedesInReadingOrder(const QRectF &aRect, const WebOSView *a,
                            const QRectF &bRect, const WebOSView *b) {
    if (aRect.top() != bRect.top()) {
        return aRect.top() < bRect.top();
    }
    const bool rightToLeft = a->layoutDirection() == LayoutDirection::RightToLeft &&
                             b->layoutDirection() == LayoutDirection::RightToLeft;
    // The far EDGE rather than the origin, because that is what "first" means on each side:
    // for two boxes of different widths sharing a line, the rtl reader meets the one whose
    // right edge is furthest right. For ltr the two are the same number, so nothing about
    // the existing behaviour moves.
    if (rightToLeft) {
        if (aRect.right() != bRect.right()) {
            return aRect.right() > bRect.right();
        }
    } else if (aRect.left() != bRect.left()) {
        return aRect.left() < bRect.left();
    }
    return a->tag() < b->tag();
}

// Root-first chain of ancestors, ending with the item itself.
std::vector<const QQuickItem *> ancestry(const QQuickItem *item) {
    std::vector<const QQuickItem *> chain;
    for (const QQuickItem *walk = item; walk != nullptr; walk = walk->parentItem()) {
        chain.push_back(walk);
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

}  // namespace

FocusManager *FocusManager::active() {
    return g_active;
}

FocusManager::FocusManager() {
    g_active = this;
}

FocusManager::~FocusManager() {
    if (g_active == this) {
        g_active = nullptr;
    }
}

bool FocusManager::isDirection(const std::string &key) {
    return key == "ArrowUp" || key == "ArrowDown" || key == "ArrowLeft" || key == "ArrowRight";
}

void FocusManager::viewMounted(Tag tag, WebOSView *view) {
    views_.emplace(tag, view);
}

void FocusManager::viewDetached(Tag tag) {
    // Only the removal that takes the focused view with it, and only while the scene
    // still says where that view is. A Remove is also half of a REPARENT - Fabric sends
    // Remove then Insert - but in that case the Delete never comes, focusedTag_ stays
    // valid, and the next settle keeps the highlight where it is without ever looking at
    // this rectangle. So recording it costs one rect and is never wrong to have.
    //
    // `tag` is not necessarily the focused view: React removes the TOP of a removed
    // subtree and then deletes everything under it, so a row inside a removed container
    // gets no Remove of its own. Hence the isUnder test rather than a tag comparison.
    if (focusedTag_ == 0) {
        return;
    }
    auto *focused = viewForTag(focusedTag_);
    auto *detached = viewForTag(tag);
    if (focused == nullptr || detached == nullptr || !isUnder(focused, detached)) {
        return;
    }
    unmountedFocusRect_ = absoluteRect(focused);
    // Whose rectangle it is, so that viewUnmounted can tell a fresh record from a stale
    // one. A Remove that is half of a REPARENT is never followed by a Delete, so the
    // rectangle it recorded is left behind; without this tag the next unrelated deletion
    // of a focused view would find that leftover rectangle valid and place focus near
    // where some other view used to be, on a screen that may no longer exist.
    unmountedFocusTag_ = focusedTag_;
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
    // A control that goes away while it is being held - a row deleted by the very press
    // that is still down, or a screen replaced from onPressIn - takes its key-up with it:
    // the release will arrive, but there will be nothing left to send it to. Cancelled here
    // rather than left to time out, while the view and its emitter are still alive; the
    // Delete that follows in MountingManager is what destroys them.
    if (activationTag_ == tag) {
        cancelActivation();
    }
    // A FOCUSED view that goes away has to be told it lost focus, and this is the last
    // moment anything can tell it: views_ is about to forget the pointer and the Delete
    // that follows in MountingManager destroys the object. It matters because
    // WebOSTextInputView::setFocused(false) is what lowers LG's on-screen keyboard - so a
    // screen that replaces a focused field, which is every "search" button that navigates
    // away, used to leave the panel standing over whatever came next with nothing focused
    // underneath it. Ordered before the erase for the obvious reason: after it there is no
    // view to ask.
    //
    // No onBlur beside it, unlike releaseFocus. The view is being unmounted, React is not
    // listening for events on a component it is removing, and the one thing that must still
    // happen is the native side letting go of the keyboard.
    if (focusedTag_ == tag) {
        if (auto *view = viewForTag(tag)) {
            view->setFocused(false);
        }
    }
    views_.erase(tag);
    if (focusedTag_ == tag) {
        focusedTag_ = 0;
        // The next settle places focus by PROXIMITY to where this view was rather than by
        // reading order (#21). Without this, deleting the fifth row of a list returned the
        // viewer to the first - which on a television means scrolling all the way back
        // down. viewDetached recorded the rectangle while the item was still in the scene,
        // and recorded WHOSE it was; if no Remove preceded this Delete, or the record is
        // left over from an earlier reparent, the tags disagree, findNearest is never
        // asked, and reading order has it after all.
        placeNearUnmounted_ = unmountedFocusTag_ == tag && unmountedFocusRect_.isValid();
        unmountedFocusTag_ = 0;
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

bool FocusManager::paintedBehind(const QQuickItem *item, const QQuickItem *screen) {
    if (screen == nullptr || item == nullptr || item == screen) {
        return false;
    }
    const std::vector<const QQuickItem *> mine = ancestry(item);
    const std::vector<const QQuickItem *> theirs = ancestry(screen);

    // Where the two branches part company. Everything before that is shared, so it says
    // nothing about which paints first.
    size_t shared = 0;
    while (shared < mine.size() && shared < theirs.size() && mine[shared] == theirs[shared]) {
        ++shared;
    }

    if (shared == mine.size()) {
        // `item` is an ANCESTOR of the screen. Qt paints a parent before its children, so
        // the wrapper around the top card is itself behind it - which is exactly the case
        // #22 is about, and the case topmostFocusBranch got wrong by answering with the
        // wrapper. Nothing focusable is normally a bare wrapper, but say the true thing.
        return true;
    }
    if (shared == theirs.size()) {
        // Inside the screen: in front of it, by the same rule.
        return false;
    }
    if (shared == 0) {
        // No common ancestor at all, so `item` is not in the same scene as the screen -
        // which in practice means unparented: Fabric's Create arrives before the Insert
        // that decides where a view goes, and a Remove detaches a view before its Delete.
        // Nothing off the scene is on the television, so it is behind everything. Also the
        // reason this branch exists at all rather than being unreachable: without it the
        // sibling comparison below indexes mine[shared - 1] with shared == 0.
        return true;
    }
    // Siblings under their lowest common ancestor, which is mine[shared - 1].
    return siblingPaintsBefore(mine[shared - 1], mine[shared], theirs[shared]);
}

bool FocusManager::coversScreen(const WebOSView *view) const {
    if (rootItem_ == nullptr || view == nullptr || !view->isVisible()) {
        return false;
    }
    // On the scene at all, which is not pedantry: it is what makes frontmostScreen's sort
    // legal. paintedBehind answers TRUE in both directions for two items with no common
    // ancestor - deliberately, since neither is on the television - and a std::sort
    // comparator for which comp(a,b) and comp(b,a) are both true violates the strict weak
    // ordering it requires. libstdc++'s __unguarded_linear_insert then walks off the front
    // of the range, which is memory corruption rather than a wrong answer.
    //
    // Reachable, and by the one view this rule cares most about: views_ gains a view on
    // Fabric's CREATE, which arrives before the INSERT that parents it, and coversScreen
    // says yes to a visible WebOSModalView whatever its rectangle - so a modal opening
    // beside any mounted full-screen card is exactly the pair that breaks the ordering.
    // Excluding what is not in the mounted tree is also simply the true answer: a view
    // that is not on the scene covers nothing.
    if (!isUnder(view, rootItem_)) {
        return false;
    }
    // The window, not the item: mounted views hang off the window's contentItem, whose own
    // size is not what an app laid out against.
    QSizeF windowSize(rootItem_->width(), rootItem_->height());
    if (windowSize.isEmpty() && rootItem_->window() != nullptr) {
        windowSize = QSizeF(rootItem_->window()->width(), rootItem_->window()->height());
    }
    if (windowSize.isEmpty()) {
        return false;
    }
    // A <Modal> is a screen whatever rectangle it happens to have, and this is not a
    // convenience. Its host view is sized by ModalHostViewShadowNode from a screen size
    // captured once at startup, it is laid out in FLOW inside whatever contains it - so a
    // modal declared inside a padded container is offset and covers nothing - and
    // animationType slides or fades it, which moves it off the window mid-animation. Every
    // one of those would silently drop containment and let the remote onto the screen
    // behind an open dialog, which is #9. Saying "a modal is a screen" once here is what
    // makes that impossible instead of merely unlikely.
    if (dynamic_cast<const WebOSModalView *>(view) != nullptr) {
        return true;
    }
    const QRectF rect = absoluteRect(view);
    return rect.left() <= kCoverSlack && rect.top() <= kCoverSlack &&
           rect.right() >= windowSize.width() - kCoverSlack &&
           rect.bottom() >= windowSize.height() - kCoverSlack;
}

QQuickItem *FocusManager::frontmostScreen() const {
    if (rootItem_ == nullptr) {
        return nullptr;
    }

    // Every screen-covering view in the whole tree, not only the root's direct children.
    // Depth is what topmostFocusBranch could not see: a hand-rolled overlay puts two
    // full-window cards inside one collapsable={false} wrapper, the scan stopped at the
    // wrapper, and "inside the topmost branch" then meant "anywhere at all" (#22).
    //
    // Ranked by paint order rather than by tree position, which is the other half of the
    // same fix - see paintedBehind for why the item tree is not the React tree.
    std::vector<WebOSView *> screens;
    for (const auto &[tag, view] : views_) {
        if (coversScreen(view)) {
            screens.push_back(view);
        }
    }
    // Frontmost first. There are only ever a handful of window-covering views - a root, a
    // card or two, a modal - so the sort is over a tiny list even in a large app.
    std::sort(screens.begin(), screens.end(), [](const QQuickItem *a, const QQuickItem *b) {
        return paintedBehind(b, a);
    });

    // The restriction only applies to a screen that focus can actually live on. A
    // decorative full-window overlay drawn on top of everything - a scrim, a gradient -
    // has nothing focusable at or in front of it, and confining the remote to it would
    // leave a television with a dead remote and no way out. The next one back answers
    // instead, and when none of them does, nothing covers and every focusable is a
    // candidate. That last case is the ordinary one for a small app: React Native
    // flattens what it can, so the buttons, the text and LogBox's strip arrive as
    // siblings with no screen among them at all.
    for (WebOSView *screen : screens) {
        for (const auto &[tag, view] : views_) {
            if (view->isFocusable() && !paintedBehind(view, screen)) {
                return screen;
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
    // navigator: focus belongs in front of the frontmost screen. May be null, which means
    // "nothing covers the television" rather than "give up".
    //
    // Applied by findFirstFocusable and findInDirection too, which is the difference from
    // what this used to be: restricting only the SETTLE meant an arrow key could still
    // reach a control behind a dialog and Enter could press it, and the settle afterwards
    // only put the highlight back - 256 ms too late, with the press already delivered (#7).
    QQuickItem *const screen = frontmostScreen();

    // A trapping subtree is stricter still: accessibilityViewIsModal and the four
    // trapFocus* props say focus belongs inside THIS view whatever else is mounted, which
    // a paint-order floor cannot express - a trapping row is not a screen.
    QQuickItem *const branch = totalContainmentBranch();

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
        LOG(INFO) << "[focus] transaction: root children="
                  << (rootItem_ != nullptr ? static_cast<int>(rootItem_->childItems().size())
                                           : -1)
                  << " screen="
                  << (screen != nullptr
                              ? static_cast<int>(static_cast<WebOSView *>(screen)->tag())
                              : 0)
                  << " " << (screen != nullptr ? screen->width() : -1) << "x"
                  << (screen != nullptr ? screen->height() : -1) << " branch="
                  << (branch != nullptr
                              ? static_cast<int>(static_cast<WebOSView *>(branch)->tag())
                              : 0)
                  << " focused=" << static_cast<int>(focusedTag_);
        if (rootItem_ != nullptr) {
            for (auto *child : rootItem_->childItems()) {
                LOG(INFO) << "[focus]   child " << child->width() << "x"
                          << child->height() << " at " << child->x() << "," << child->y()
                          << " visible=" << (child->isVisible() ? 1 : 0);
            }
        }
    }
    if (focused != nullptr && focused->isFocusable() && !paintedBehind(focused, screen) &&
        (branch == nullptr || isUnder(focused, branch))) {
        // A viewer who moved the highlight keeps it, whatever else the app re-renders -
        // this must not fight a list that appends rows or a button that changes its label.
        return;
    }

    // The view holding focus was unmounted, so place by where it WAS rather than by
    // reading order (#21). Before findFirstFocusable, and above hasTVPreferredFocus too:
    // a screen's preferred control is a statement about ARRIVING at the screen, and
    // deleting a row is not arriving anywhere - re-running it would send the viewer back
    // to the "continue watching" button every time a list dropped an item.
    if (placeNearUnmounted_) {
        placeNearUnmounted_ = false;
        const QRectF was = unmountedFocusRect_;
        unmountedFocusRect_ = QRectF();
        if (const Tag near = findNearest(was); near != 0) {
            if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
                LOG(INFO) << "[focus] unmounted at " << was.x() << "," << was.y() << " "
                          << was.width() << "x" << was.height() << " -> nearest "
                          << static_cast<int>(near);
            }
            focus(rememberedInsteadOf(near));
            return;
        }
    }

    // Not cleared first: focus() is what tells the view losing focus that it has, and
    // clearing this beforehand leaves it with no one to blur. The visible symptom is two
    // controls wearing a focus ring at once - the one behind a dialog, and the one in it.
    const Tag first = findFirstFocusable(branch);
    if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
        LOG(INFO) << "[focus] root children="
                  << (rootItem_ != nullptr ? static_cast<int>(rootItem_->childItems().size())
                                           : -1)
                  << " screen=" << (screen != nullptr ? screen->width() : -1) << "x"
                  << (screen != nullptr ? screen->height() : -1)
                  << " first=" << static_cast<int>(first);
        for (const auto &[tag, view] : views_) {
            if (view->isFocusable()) {
                const QRectF r = absoluteRect(view);
                const QString label = view->testId().isEmpty() ? view->accessibilityLabel()
                                                               : view->testId();
                if (!label.isEmpty()) {
                    LOG(INFO) << "[focus]   \"" << qPrintable(label) << "\"";
                }
                LOG(INFO) << "[focus]   focusable " << static_cast<int>(tag) << " at "
                          << r.x() << "," << r.y() << " " << r.width() << "x" << r.height()
                          << " covered=" << (paintedBehind(view, screen) ? 1 : 0)
                          << " under="
                          << (branch == nullptr || isUnder(view, branch) ? 1 : 0);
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

// The first focusable view in reading order under `branch`, or under everything when branch
// is null - topmost, then the leading edge, which is the left one for an ltr app and the
// right one under `direction: 'rtl'` (#34). The answer when nothing has said anything
// better.
Tag FocusManager::firstInReadingOrder(const QQuickItem *branch, bool textFieldsEligible) const {
    const QQuickItem *screen = frontmostScreen();
    Tag best = 0;
    QRectF bestRect;
    WebOSView *bestView = nullptr;
    for (const auto &[tag, view] : views_) {
        if (!view->isFocusable()) {
            continue;
        }
        if (branch != nullptr && !isUnder(view, branch)) {
            continue;
        }
        if (paintedBehind(view, screen)) {
            continue;
        }
        // Never a text field, when nobody asked. Focusing one raises LG's on-screen
        // keyboard, and a keyboard that covers half the television because a screen
        // happened to mount is worse than a screen with nothing focused.
        //
        // "Nobody asked" is now a PARAMETER rather than an assumption, and that is #20.
        // The comment here used to end "arrow keys still reach it", which was simply
        // untrue: handleKey's nothing-focused-yet recovery came through this same filter,
        // so a screen whose only focusables were <TextInput>s returned 0 for every key and
        // the remote was inert - no arrows, no OK, no focus event, ever. A viewer pressing
        // a key IS somebody asking, and raising the keyboard because they did is the
        // wanted behaviour rather than the feared one. Automatic placement - a screen
        // mounting, a transaction settling - still passes false.
        if (!textFieldsEligible && dynamic_cast<const WebOSTextInputView *>(view) != nullptr) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        if (best == 0 || precedesInReadingOrder(rect, view, bestRect, bestView)) {
            best = tag;
            bestRect = rect;
            bestView = view;
        }
    }
    return best;
}

Tag FocusManager::findFirstFocusable(const QQuickItem *branch, bool textFieldsEligible) const {
    const QQuickItem *screen = frontmostScreen();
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
    QRectF preferredRect;
    for (const auto &[tag, view] : views_) {
        if (!view->hasTVPreferredFocus()) {
            continue;
        }
        if (branch != nullptr && !isUnder(view, branch)) {
            continue;
        }
        // A screen that is not on top does not get to say where focus starts. Without
        // this, @react-navigation pushing a card whose predecessor carries
        // hasTVPreferredFocus put the highlight back on the covered screen every time.
        if (paintedBehind(view, screen)) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        if (preferredView == nullptr ||
            precedesInReadingOrder(rect, view, preferredRect, preferredView)) {
            preferredView = view;
            preferredRect = rect;
        }
    }
    if (preferredView != nullptr) {
        if (preferredView->isFocusable()) {
            return preferredView->tag();
        }
        // Inside it, by reading order. Not a recursive call to this function: the container
        // is under itself, so it would claim preference again and never terminate.
        if (const Tag inside = firstInReadingOrder(preferredView, textFieldsEligible);
            inside != 0) {
            return inside;
        }
        // A preferred container with nothing focusable in it says nothing useful; fall
        // through to reading order over everything.
    }

    // Topmost, then leftmost: reading order, which is where a viewer expects to start.
    return firstInReadingOrder(branch, textFieldsEligible);
}

Tag FocusManager::findNearest(const QRectF &origin) const {
    if (!origin.isValid()) {
        return 0;
    }
    const QQuickItem *screen = frontmostScreen();
    const QQuickItem *branch = totalContainmentBranch();
    const QPointF from = origin.center();

    Tag best = 0;
    qreal bestScore = std::numeric_limits<qreal>::max();
    QRectF bestRect;
    WebOSView *bestView = nullptr;
    for (const auto &[tag, view] : views_) {
        if (!view->isFocusable()) {
            continue;
        }
        if (branch != nullptr && !isUnder(view, branch)) {
            continue;
        }
        if (paintedBehind(view, screen)) {
            continue;
        }
        // Still not a text field. The screen re-laying itself out is not somebody asking
        // to type, and a delete that raised LG's keyboard would be worse than the bug.
        if (dynamic_cast<const WebOSTextInputView *>(view) != nullptr) {
            continue;
        }
        const QRectF rect = absoluteRect(view);
        const QPointF center = rect.center();
        const qreal dx = center.x() - from.x();
        const qreal dy = center.y() - from.y();
        // Plain distance between centres, and NOT findInDirection's along/across metric,
        // which the issue suggested reusing: that metric needs a DIRECTION to decide which
        // axis is "along", and an unmount has none. Weighting one axis without a direction
        // would simply prefer rows over columns in every list, which is a guess dressed up
        // as a rule.
        //
        // By the time this runs the transaction has already been laid out, so the row that
        // moved up into the deleted one's place is sitting on the deleted rectangle and
        // wins outright - which is what makes this Android's behaviour rather than an
        // approximation of it.
        const qreal score = dx * dx + dy * dy;
        // Reading order breaks a tie, so that deleting a row between two equidistant
        // neighbours is deterministic rather than dependent on unordered_map's iteration.
        if (score < bestScore ||
            (score == bestScore && bestView != nullptr &&
             precedesInReadingOrder(rect, view, bestRect, bestView))) {
            bestScore = score;
            best = tag;
            bestRect = rect;
            bestView = view;
        }
    }
    return best;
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

    // And z-order, which is the fix for #7. The barrier above covers what an app DECLARED
    // - accessibilityViewIsModal, trapFocus* - and covers nothing at all for two ordinary
    // full-screen cards, which declare nothing because there is nothing to declare: the
    // one in front is in front. Placement already knew that and the search did not, so a
    // four-key run walked three controls on a covered screen and Enter pressed one of
    // them. Both consult frontmostScreen() now, which is the whole of the fix.
    const QQuickItem *screen = frontmostScreen();

    Tag best = 0;
    qreal bestScore = std::numeric_limits<qreal>::max();
    QRectF bestRect;
    WebOSView *bestView = nullptr;
    for (const auto &[tag, view] : views_) {
        if (tag == focusedTag_ || !view->isFocusable()) {
            continue;
        }
        if (modal != nullptr && !isUnder(view, modal)) {
            continue;
        }
        if (paintedBehind(view, screen)) {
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
        // A TIE GOES TO READING ORDER, and this is #34's second half.
        //
        // Two candidates can score identically, and not only in a contrived layout: `along`
        // is equal for anything on the same row, and `across` is an ABSOLUTE offset, so two
        // controls placed symmetrically about the focused one - one as far to the left as
        // the other is to the right, which is what a pair of buttons under a centred title
        // is - come out at exactly the same number. Superimposed rectangles do too. This
        // loop keeps only what STRICTLY improves on the best, so before this the winner of
        // such a pair was whichever of them views_ happened to hand back first, and views_
        // is an unordered_map: that order is a function of the hash and of the allocator,
        // not of anything the app wrote.
        //
        // WHAT WAS AND WAS NOT SEEN, because the two are easy to run together. #34 filed
        // this without a reproduction: six identical runs of the symmetric case all chose
        // the same view, so run to run it was stable, and it is stable for a reason -
        // libstdc++'s unordered_map iterates a list whose order is fixed by the tags and
        // the insertion sequence, both of which are the same on every run of the same
        // bundle. That remains true and this comment does not claim otherwise.
        //
        // What the fixture DID show, once it was built for the fix, is the half that
        // matters to an app: the winner is decided by the order the two views were
        // created, not by where they are. Swapping which of `west` and `east` is written
        // first in the JSX - identical geometry, identical scores, measured at
        // 300,300 200x80 and 780,300 200x80 about a focused box centred at 640,140 -
        // flipped the answer from west to east on rn-host, four runs each way. After the
        // tie-break it is west both ways. So an app that reorders two siblings for a
        // reason that has nothing to do with layout would have found the highlight going
        // somewhere else, with nothing on screen to explain it. findFirstFocusable had
        // already been through this reasoning for its own hasTVPreferredFocus tie (see the
        // comment there); this is the same argument, now with a measurement behind it.
        //
        // Reading order does not make the answer RIGHT. Two controls at an equal score are
        // an ambiguity the app created, and nothing here can resolve it in the app's
        // favour - the leftmost of the two is not more correct, it is merely nameable. It
        // makes the answer STABLE, which is what turns "sometimes it goes the wrong way"
        // into something a viewer can describe and a developer can put in a bug report.
        if (score < bestScore ||
            (score == bestScore && bestView != nullptr &&
             precedesInReadingOrder(rect, view, bestRect, bestView))) {
            bestScore = score;
            best = tag;
            bestRect = rect;
            bestView = view;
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

    // Every move, not only the settles. RN_WEBOS_FOCUS used to print the tree at each
    // transaction and nothing at all when a key moved the highlight, so answering "where
    // did focus actually go" meant reading a screenshot and guessing - which is how the
    // reproductions for #7, #9 and #23 ended up phrased as pictures rather than as logs.
    // One line per move makes every one of those a grep.
    if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
        auto *landed = viewForTag(tag);
        const QString label = landed == nullptr ? QString()
                              : landed->testId().isEmpty() ? landed->accessibilityLabel()
                                                           : landed->testId();
        LOG(INFO) << "[focus] -> " << static_cast<int>(tag)
                  << (label.isEmpty() ? "" : " ") << qPrintable(label);
    }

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

void FocusManager::pointerPressed(Tag tag) {
    // The pressed item is rarely the focusable one: a <Pressable> renders a focusable
    // <View> with a <Text> inside it, and the press lands on whichever accepts the button
    // deepest. So walk up to the nearest focusable ancestor, which is the control the
    // viewer believes they clicked.
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        // Before the two scans below, which are each a walk over every mounted view. A
        // press on something this manager has never heard of is not worth them.
        return;
    }

    // The same two filters placement and the arrow keys use, because this is placement -
    // it is the fifth consumer of the rule in the header's list, and it was missing from
    // it. Qt's own hit testing hides most of the hole: an opaque covering view accepts the
    // press itself and nothing behind it is ever reached. It does not hide all of it. A
    // covering view with `pointerEvents="box-none"` - an overlay wrapper whose children are
    // meant to be clickable and whose own background is not - lets the press through to the
    // screen behind, and this used to move the highlight there.
    //
    // Measured: a click at 500,350 through such an overlay focused AND pressed a control
    // the viewer could not see, and the next arrow key then did nothing at all, because
    // findInDirection scores only candidates that are not behind the frontmost screen and
    // there was none in that direction. Focus was stranded on an invisible control with no
    // key able to move it - a dead remote, which is #20's symptom arrived at through #7's
    // defect and #23's input.
    //
    // The PRESS is left alone. box-none is the app saying pointer events pass through, and
    // the responder system is entitled to believe it; what the app has not said is that the
    // highlight should go somewhere invisible. So the touch is delivered and the focus is
    // not moved, which is also the only choice that keeps the two inputs agreeing - the
    // whole of what #23 asks for.
    const QQuickItem *screen = frontmostScreen();
    const QQuickItem *branch = totalContainmentBranch();
    for (QQuickItem *walk = view; walk != nullptr; walk = walk->parentItem()) {
        auto *candidate = dynamic_cast<WebOSView *>(walk);
        if (candidate == nullptr || !candidate->isFocusable()) {
            continue;
        }
        // Give up rather than keep walking up. Every ancestor of a covered control is
        // itself covered or is the root, so there is nothing better further up, and
        // "leave the highlight where the viewer last put it" is the right answer.
        if (paintedBehind(candidate, screen) ||
            (branch != nullptr && !isUnder(candidate, branch))) {
            if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
                LOG(INFO) << "[focus] pointer on " << static_cast<int>(candidate->tag())
                          << " refused: covered or outside a trap";
            }
            return;
        }
        // NOT rememberedInsteadOf: a container's memory of where focus last was is a guess
        // about where the viewer would go, and pointing at something is a statement about
        // where they are going. Same reasoning as the nextFocus* path in handleKey.
        //
        // A press on the view that already holds focus is a no-op inside focus(), so this
        // costs nothing on the common repeat-click.
        focus(candidate->tag());
        return;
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

namespace {

// A touch at the middle of a view. React Native's press handling is the touch responder
// system, so this is what makes <Pressable> and the Touchable* components work from a
// remote without knowing anything about one.
//
// Built fresh for each end of the activation rather than kept from the down, so that a
// control which moved while it was held - a row that scrolled itself into view under the
// viewer's thumb - reports where it actually is. The identifier is what ties the two ends
// together for React's touch history, and it is the same on both.
Touch touchAtCentreOf(const QRectF &rect, Tag target) {
    Touch touch{};
    touch.identifier = 0;
    touch.target = target;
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
    return touch;
}

}  // namespace

void FocusManager::activatePress() {
    // Whatever was held before this is over, and it did not end with a release. That is a
    // press the app was told about and never told the end of - focus was taken away
    // mid-hold and the key-up went to the shell, say - and React's responder system would
    // still be holding it. Ending it here, before opening another, is what keeps a lost
    // release from costing the NEXT press: two touch starts with the same identifier and no
    // end between them is the "Cannot find single active touch" case.
    cancelActivation();

    auto *view = viewForTag(focusedTag_);
    if (view == nullptr) {
        return;
    }
    const auto &emitter = view->eventEmitter();
    if (!emitter) {
        return;
    }
    activationTag_ = focusedTag_;

    const Touch touch = touchAtCentreOf(absoluteRect(view), activationTag_);
    TouchEvent down{};
    down.touches = {touch};
    down.changedTouches = {touch};
    down.targetTouches = {touch};
    emitter->onTouchStart(down);
}

void FocusManager::activateRelease() {
    if (activationTag_ == 0) {
        return;
    }
    // Cleared first, so that every way out of here leaves no activation open - including
    // the ones where the view has gone and there is nobody left to tell.
    const Tag tag = activationTag_;
    activationTag_ = 0;

    // The view the press STARTED on, not the focused one. An app may move focus from its
    // own onPressIn - a menu that opens on press-in and takes focus into itself is the
    // ordinary case - and the release belongs to the control being pressed. It may also
    // have unmounted between the two halves, which is why this is looked up again rather
    // than remembered as a pointer: viewUnmounted cancels the activation for exactly that,
    // and this null check is what covers a view that left some other way.
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        return;
    }
    const auto &emitter = view->eventEmitter();
    if (!emitter) {
        return;
    }

    // `touches` means the touches still on the glass, so it is empty once this one has
    // lifted - only `changedTouches` carries it. Sending the down event's payload again
    // tells React one touch is still active while none is, and its own bookkeeping says so:
    // "Cannot find single active touch", after which the responder system is left holding a
    // touch that never ends.
    const Touch touch = touchAtCentreOf(absoluteRect(view), tag);
    TouchEvent up{};
    up.touches = {};
    up.changedTouches = {touch};
    up.targetTouches = {};
    emitter->onTouchEnd(up);
}

void FocusManager::cancelActivation() {
    if (activationTag_ == 0) {
        return;
    }
    const Tag tag = activationTag_;
    activationTag_ = 0;
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        return;
    }
    const auto &emitter = view->eventEmitter();
    if (!emitter) {
        return;
    }
    // A cancel and not an end, which is the whole point of having it: Pressability answers
    // an end with onPress and a cancel with nothing but onPressOut. The viewer never let go
    // while this control was under their thumb, so it must not count as having been pressed.
    const Touch touch = touchAtCentreOf(absoluteRect(view), tag);
    TouchEvent cancel{};
    cancel.touches = {};
    cancel.changedTouches = {touch};
    cancel.targetTouches = {};
    emitter->onTouchCancel(cancel);
}

bool FocusManager::handleKey(const std::string &key, bool pressed) {
    // The release half. Only Enter has one to do anything with - it closes the touch that
    // activatePress opened, and that is what gives the press a DURATION and makes
    // onLongPress reachable at all (#19). Everything else is decided on the way down, so a
    // release of it is not ours and must fall through to the shell.
    //
    // Consumed only when there was an activation to end, so that an Enter release whose
    // press went somewhere else - a <TextInput> that took it for a submit - is not
    // swallowed on that field's behalf.
    if (!pressed) {
        if (key == "Enter" && activationTag_ != 0) {
            activateRelease();
            return true;
        }
        return false;
    }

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
        activatePress();
        return true;
    }

    // Back closes the dialog, which on a television is universal - there is no other way
    // out of one, because there is no pointer to click the scrim with. #9: an open <Modal>
    // was a dialog that could neither be escaped nor closed. Back itself was always
    // delivered correctly; nothing listened for it on the modal's behalf.
    //
    // Offered to the FRONTMOST visible modal: a dialog opened from a dialog closes itself
    // first. Paint order rather than tree depth, which is what this was written as and is
    // the same mistake the rest of the file was opened to fix. Two modals are rarely
    // nested - Fabric hoists the second out of the first's subtree unless the first forms
    // a stacking context, and Modal.js renders each into the tree where it was declared -
    // so in practice they arrive as SIBLINGS at equal depth, where "innermost" cannot
    // choose between them and the winner was whichever unordered_map happened to yield
    // first. Back would then close a dialog at random. paintedBehind orders them the way
    // the viewer sees them stacked, which is the only order that makes the question
    // meaningful.
    //
    // Consumed when a modal takes it, so it does NOT go on to reach BackHandler - the
    // press must close the dialog rather than pop the navigation stack underneath it. When
    // no modal is open this returns false and ReactHost's hardwareBackPress path runs
    // exactly as before.
    if (key == "Back") {
        WebOSModalView *frontmost = nullptr;
        for (const auto &[tag, view] : views_) {
            auto *modal = dynamic_cast<WebOSModalView *>(view);
            // Off the scene is not open. A modal exists in views_ from its Create, which
            // arrives before the Insert that parents it, and Back must not be answered by
            // a dialog that is not on the television yet.
            if (modal == nullptr || !modal->isVisible() || !isUnder(modal, rootItem_)) {
                continue;
            }
            if (frontmost == nullptr || paintedBehind(frontmost, modal)) {
                frontmost = modal;
            }
        }
        return frontmost != nullptr && frontmost->requestClose();
    }

    if (!isDirection(key)) {
        return false;
    }

    // Nothing focused yet - the first key press lands somewhere sensible rather than
    // being swallowed.
    //
    // Text fields ARE eligible here, and only here (#20). This is the "somebody asked"
    // that firstInReadingOrder's comment requires: the viewer has pressed a key. A screen
    // whose only focusables are <TextInput>s used to answer 0 to this and return false, so
    // no key did anything at all - a search screen, a PIN pad or a login form left the
    // viewer holding an inert remote.
    if (viewForTag(focusedTag_) == nullptr) {
        const Tag first = findFirstFocusable(nullptr, /*textFieldsEligible=*/true);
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
