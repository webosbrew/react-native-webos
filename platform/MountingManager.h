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

#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ComponentDescriptor.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/mounting/MountingTransaction.h>
#include <react/renderer/mounting/ShadowView.h>

#include <functional>
#include <memory>
#include <unordered_map>

#include "FocusManager.h"

class QQuickItem;

namespace facebook::react::webos {

class WebOSView;

class MountingManager {
public:
    // The root is the surface's item - typically the window's contentItem.
    explicit MountingManager(QQuickItem *rootItem);

    // Set once, after ReactHost has built it - the mounting manager is constructed before
    // the container exists. Needed to parse an animated frame's props: PropsParserContext
    // takes one, and without it a native-driven animation is silently dropped.
    void setContextContainer(std::shared_ptr<const ContextContainer> contextContainer) {
        contextContainer_ = std::move(contextContainer);
    }

    // How to find the component descriptor for a handle. A raw props payload cannot be
    // read until the component's own parser has been over it, and the descriptor is what
    // owns that parser - cloneProps does the parse and the merge together. Passed as a
    // lookup rather than a registry because the Scheduler owns it and is built after this.
    using DescriptorLookup = std::function<const ComponentDescriptor *(ComponentHandle)>;
    void setDescriptorLookup(DescriptorLookup lookup) { descriptorLookup_ = std::move(lookup); }

    void performTransaction(const MountingTransaction &transaction);

    // A frame of a native-driven animation.
    //
    // React Native's animated backend does not commit these through the shadow tree - that
    // is the whole point of `useNativeDriver: true` - it calls the scheduler delegate once
    // per frame with the tag and the props that changed, and expects the platform to put
    // them on the view immediately. Dropping them is not a slow animation, it is no
    // animation: the view only moves when JavaScript eventually commits the final value.
    void synchronouslyUpdateProps(Tag tag, const folly::dynamic &props);

    // The remote's keys act on what is mounted, so focus lives with the mounted views.
    FocusManager &focusManager() { return focusManager_; }

    size_t viewCount() const { return views_.size(); }

    // A view command from JavaScript, on its way to the view it names.
    //
    // Nothing carried these before: ReactHost's schedulerDidDispatchCommand was an empty
    // override, so every Commands.* call in every component reached the scheduler and was
    // dropped there without a word. Unhandled commands are reported now rather than
    // ignored, because the failure they produce otherwise is a feature that does nothing
    // and says nothing.
    void dispatchCommand(Tag tag, const std::string &name, const folly::dynamic &args);

    // How many commands arrived that nothing handled. A command with no handler is a
    // feature doing nothing in silence - scrollTo, requestTVFocus and setDestinations were
    // each exactly that - so this is counted rather than only printed, and rn-host's
    // --smoke refuses a run that saw one. It costs no test to write and catches the whole
    // class.
    static int unhandledCommandCount();

private:
    WebOSView *viewForTag(Tag tag) const;

    // Which kind of item a shadow view mounts as, and how its content is applied. Kept
    // together so that Create and Update cannot drift apart.
    static WebOSView *makeView(const ShadowView &shadowView);
    static void applyToView(WebOSView *view, const ShadowView &shadowView);
    void grantAutoFocus(WebOSView *view, Tag tag);
    void rememberProps(const ShadowView &shadowView);

    QQuickItem *rootItem_;
    std::unordered_map<Tag, WebOSView *> views_;

    // The props each view was last mounted with, and the surface they belong to. An
    // animated frame is a *partial* update - one or two properties - so merging it needs
    // the full props it is merging onto, and parsing it needs the surface id.
    struct Mounted {
        SurfaceId surfaceId{};
        ComponentHandle componentHandle{};
        Props::Shared props;
    };
    std::unordered_map<Tag, Mounted> mounted_;
    std::shared_ptr<const ContextContainer> contextContainer_;
    DescriptorLookup descriptorLookup_;
    FocusManager focusManager_;
    // Start-up is reported once; everything after is a re-render.
    bool firstTransactionDone_{false};
};

}  // namespace facebook::react::webos
