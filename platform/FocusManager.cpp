#include "FocusManager.h"

#include <chrono>

#include "WebOSScrollView.h"
#include "WebOSTextInputView.h"
#include "WebOSView.h"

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
    // Forget it as a remembered target too, or a container will keep redirecting focus to
    // a view that no longer exists.
    for (auto entry = lastFocusedIn_.begin(); entry != lastFocusedIn_.end();) {
        entry = entry->second == tag ? lastFocusedIn_.erase(entry) : std::next(entry);
    }
    views_.erase(tag);
    if (focusedTag_ == tag) {
        focusedTag_ = 0;
    }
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

Tag FocusManager::findFirstFocusable() const {
    // Topmost, then leftmost: reading order, which is where a viewer expects to start.
    Tag best = 0;
    QPointF bestOrigin;
    for (const auto &[tag, view] : views_) {
        if (!view->isFocusable()) {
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

Tag FocusManager::findInDirection(const std::string &key) const {
    auto *current = viewForTag(focusedTag_);
    if (current == nullptr) {
        return 0;
    }
    const QRectF from = absoluteRect(current);
    const QPointF fromCenter = from.center();

    Tag best = 0;
    qreal bestScore = std::numeric_limits<qreal>::max();
    for (const auto &[tag, view] : views_) {
        if (tag == focusedTag_ || !view->isFocusable()) {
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

Tag FocusManager::rememberedInsteadOf(Tag tag) const {
    auto *view = viewForTag(tag);
    if (view == nullptr) {
        return tag;
    }

    // Outermost container first: entering a page returns to the rail you left, and only
    // then to the item you left within it.
    const QQuickItem *currentContainer = nullptr;
    for (QQuickItem *ancestor = view->parentItem(); ancestor != nullptr;
         ancestor = ancestor->parentItem()) {
        if (dynamic_cast<WebOSScrollView *>(ancestor) == nullptr) {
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
        currentContainer = ancestor;
    }

    if (currentContainer == nullptr) {
        return tag;
    }
    auto remembered = lastFocusedIn_.find(currentContainer);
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
        if (dynamic_cast<WebOSScrollView *>(ancestor) != nullptr) {
            lastFocusedIn_[ancestor] = tag;
        }
    }
}

void FocusManager::focus(Tag tag) {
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

    const Tag next = findInDirection(key);
    if (next == 0) {
        // Nothing that way. Not consumed, so that a container above could act on it.
        return false;
    }
    focus(rememberedInsteadOf(next));
    return true;
}

}  // namespace facebook::react::webos
