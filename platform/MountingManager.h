/*
 * Fabric's mutations, applied to the Qt item tree.
 *
 * A mounting transaction is an ordered list: Create, Insert, Update, Remove, Delete. The
 * order is part of the contract - Remove always precedes Delete, Create always precedes
 * the Insert that places it - so this applies them in the order given and does not try to
 * be clever about it.
 *
 * Everything here runs on the thread that owns the scene graph. This port runs JavaScript
 * on that same thread, so "the mounting thread" and "the JS thread" are one, and no
 * marshalling is needed. That is a choice a platform gets to make, and on a television -
 * one window, one surface, no activities - it is the simple one.
 */
#pragma once

#include <react/renderer/mounting/MountingTransaction.h>
#include <react/renderer/mounting/ShadowView.h>

#include <unordered_map>

#include "FocusManager.h"

class QQuickItem;

namespace facebook::react::webos {

class WebOSView;

class MountingManager {
public:
    // The root is the surface's item - typically the window's contentItem.
    explicit MountingManager(QQuickItem *rootItem);

    void performTransaction(const MountingTransaction &transaction);

    // The remote's keys act on what is mounted, so focus lives with the mounted views.
    FocusManager &focusManager() { return focusManager_; }

    size_t viewCount() const { return views_.size(); }

private:
    WebOSView *viewForTag(Tag tag) const;
    // Which kind of item a shadow view mounts as, and how its content is applied. Kept
    // together so that Create and Update cannot drift apart.
    static WebOSView *makeView(const ShadowView &shadowView);
    static void applyToView(WebOSView *view, const ShadowView &shadowView);

    QQuickItem *rootItem_;
    std::unordered_map<Tag, WebOSView *> views_;
    FocusManager focusManager_;
    // Start-up is reported once; everything after is a re-render.
    bool firstTransactionDone_{false};
};

}  // namespace facebook::react::webos
