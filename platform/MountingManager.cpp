#include "MountingManager.h"

#include "WebOSView.h"

#include <QtQuick/QQuickItem>

#include <react/renderer/components/view/ViewProps.h>

namespace facebook::react::webos {

MountingManager::MountingManager(QQuickItem *rootItem) : rootItem_(rootItem) {}

WebOSView *MountingManager::viewForTag(Tag tag) const {
    auto found = views_.find(tag);
    return found == views_.end() ? nullptr : found->second;
}

void MountingManager::performTransaction(const MountingTransaction &transaction) {
    for (const auto &mutation : transaction.getMutations()) {
        switch (mutation.type) {
            case ShadowViewMutation::Create: {
                // Created unparented: the Insert that follows decides where it goes. Its
                // props and layout arrive with the Create, so apply them now - Fabric does
                // not re-send them in the Insert.
                const auto &shadowView = mutation.newChildShadowView;
                auto *view = new WebOSView();
                view->applyLayoutMetrics(shadowView.layoutMetrics);
                if (const auto *props = dynamic_cast<const ViewProps *>(shadowView.props.get())) {
                    view->applyProps(*props);
                }
                views_.emplace(shadowView.tag, view);
                break;
            }

            case ShadowViewMutation::Insert: {
                auto *view = viewForTag(mutation.newChildShadowView.tag);
                if (view == nullptr) {
                    break;
                }
                // The mutation carries the parent as a tag, not a view. The surface root
                // has no WebOSView of its own - its children hang off the item this
                // manager was given, which is the window's contentItem.
                auto *parentView = viewForTag(mutation.parentTag);
                auto *parent = parentView != nullptr ? static_cast<QQuickItem *>(parentView)
                                                     : rootItem_;
                if (parent == nullptr) {
                    break;
                }
                view->setParentItem(parent);
                // Fabric inserts in painting order, and Qt draws children in list order,
                // so index maps onto z. Setting it explicitly keeps a later Insert in the
                // middle of the list from painting on top of its successors.
                view->setZ(static_cast<qreal>(mutation.index));
                break;
            }

            case ShadowViewMutation::Update: {
                auto *view = viewForTag(mutation.newChildShadowView.tag);
                if (view == nullptr) {
                    break;
                }
                const auto &shadowView = mutation.newChildShadowView;
                view->applyLayoutMetrics(shadowView.layoutMetrics);
                if (const auto *props = dynamic_cast<const ViewProps *>(shadowView.props.get())) {
                    view->applyProps(*props);
                }
                break;
            }

            case ShadowViewMutation::Remove: {
                if (auto *view = viewForTag(mutation.oldChildShadowView.tag)) {
                    // Unparented, not destroyed: a Remove can be followed by an Insert
                    // elsewhere. The Delete is what destroys it.
                    view->setParentItem(nullptr);
                }
                break;
            }

            case ShadowViewMutation::Delete: {
                const auto tag = mutation.oldChildShadowView.tag;
                if (auto *view = viewForTag(tag)) {
                    delete view;
                    views_.erase(tag);
                }
                break;
            }
        }
    }
}

}  // namespace facebook::react::webos
