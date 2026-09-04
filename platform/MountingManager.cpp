#include "MountingManager.h"

#include <QtCore/QtGlobal>
#include <cstdio>
#include "PropAudit.h"
#include "Startup.h"

#include "WebOSImageView.h"
#include "WebOSScrollView.h"
#include "WebOSModalView.h"
#include "WebOSTextInputView.h"
#if RN_WEBOS_HAVE_VIDEO
#include "WebOSVideoView.h"
#endif
#include "WebOSTextView.h"
#include "WebOSView.h"

#include <QtQuick/QQuickItem>

#include <glog/logging.h>

#include <cstring>

#include <react/renderer/components/text/ParagraphState.h>
#include <react/renderer/components/image/ImageProps.h>
#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ConcreteState.h>

#include <atomic>
#include <iomanip>

namespace facebook::react::webos {

namespace {

// Paragraph is the component <Text> becomes; everything else this platform can mount is a
// box. componentName is a `const char *` compared by value, not by pointer.
bool isComponent(const ShadowView &shadowView, const char *name) {
    return shadowView.componentName != nullptr &&
           std::strcmp(shadowView.componentName, name) == 0;
}

}  // namespace

MountingManager::MountingManager(QQuickItem *rootItem) : rootItem_(rootItem) {
    focusManager_.setRootItem(rootItem);
}

// What the last commit said this view's props are. An animated frame merges onto this,
// and a commit replaces whatever the animation had merged - which is the right order:
// React is the authority, the animation is a per-frame overlay on top of it.
void MountingManager::rememberProps(const ShadowView &shadowView) {
    if (shadowView.props) {
        mounted_[shadowView.tag] = Mounted{.surfaceId = shadowView.surfaceId,
                                           .componentHandle = shadowView.componentHandle,
                                           .props = shadowView.props};
    }
}

void MountingManager::synchronouslyUpdateProps(Tag tag, const folly::dynamic &props) {
    auto *view = viewForTag(tag);
    const auto mounted = mounted_.find(tag);
    if (view == nullptr || mounted == mounted_.end() || !mounted->second.props ||
        !contextContainer_) {
        return;
    }

    // Parsed by React Native rather than read key by key. The payload is the raw-props
    // shape - AnimationBackend packs it straight out of RawProps - so the props class that
    // normally consumes it can consume it here too, merged onto what the view was last
    // mounted with. Which means this keeps working when the native driver is allowed to
    // animate something it cannot animate today: nothing here names a property.
    // The component's own descriptor does the work: cloneProps runs the raw props through
    // the parser that belongs to this component and merges the result onto what is already
    // there. Reading the payload directly is not an option - RawProps asserts it has been
    // parsed before anything may be read out of it - and going through the descriptor is
    // also what keeps this correct for props the native driver has not been allowed to
    // animate yet. Nothing here names a property.
    const auto *descriptor =
            descriptorLookup_ ? descriptorLookup_(mounted->second.componentHandle) : nullptr;
    if (descriptor == nullptr) {
        return;
    }

    PropsParserContext context{mounted->second.surfaceId, *contextContainer_};
    auto updated = descriptor->cloneProps(context, mounted->second.props, RawProps(props));
    if (const auto *viewProps = dynamic_cast<const ViewProps *>(updated.get())) {
        view->applyProps(*viewProps);
    }

    // Kept, because the next frame merges onto this one rather than onto the last
    // committed shadow tree - otherwise every frame would start from the same place.
    mounted->second.props = std::move(updated);
}

WebOSView *MountingManager::makeView(const ShadowView &shadowView) {
    if (isComponent(shadowView, "Paragraph")) {
        return new WebOSTextView();
    }
    if (isComponent(shadowView, "Image")) {
        return new WebOSImageView();
    }
    if (isComponent(shadowView, "ScrollView")) {
        return new WebOSScrollView();
    }
    if (isComponent(shadowView, "ModalHostView")) {
        return new WebOSModalView();
    }
    if (isComponent(shadowView, "WebOSTextInput")) {
        return new WebOSTextInputView();
    }
#if RN_WEBOS_HAVE_VIDEO
    if (isComponent(shadowView, "WebOSVideo")) {
        return new WebOSVideoView();
    }
#endif
    if (qEnvironmentVariableIsSet("RN_WEBOS_COMPONENTS")) {
        LOG(INFO) << "[mount] plain view for <"
                  << (shadowView.componentName != nullptr ? shadowView.componentName : "?")
                  << ">";
    }
    return new WebOSView();
}

// A <TextInput autoFocus> asks for focus through the focus manager rather than Qt's, since
// on a television focus is the focus manager's idea and nothing else's. Granted here rather
// than in applyProps because this is the first moment the view is certainly mounted, and
// because applyToView is static and has no manager to ask.
void MountingManager::grantAutoFocus(WebOSView *view, Tag tag) {
    if (auto *input = dynamic_cast<WebOSTextInputView *>(view)) {
        if (input->takeAutoFocusRequest()) {
            focusManager_.requestFocus(tag);
        }
    }
}

void MountingManager::applyToView(WebOSView *view, const ShadowView &shadowView) {
    view->applyLayoutMetrics(shadowView.layoutMetrics);
    // Re-set on every update: a mutation carries a fresh emitter, and holding the old one
    // sends events to a view React has already forgotten.
    view->setEventEmitter(
            std::static_pointer_cast<const ViewEventEmitter>(shadowView.eventEmitter));
    if (const auto *props = dynamic_cast<const ViewProps *>(shadowView.props.get())) {
        view->applyProps(*props);
        if (propAuditEnabled()) {
            auditViewProps(shadowView.componentName, *props);
        }
    }

    // The per-component props, audited where they are already being cast. Each is only
    // reached for the component that actually carries it.
    if (propAuditEnabled()) {
        if (const auto *image = dynamic_cast<const ImageProps *>(shadowView.props.get())) {
            auditImageProps(shadowView.componentName, *image);
        }
        if (const auto *paragraph =
                    dynamic_cast<const ParagraphProps *>(shadowView.props.get())) {
            auditParagraphProps(shadowView.componentName, *paragraph);
        }
        if (const auto *scroll =
                    dynamic_cast<const ScrollViewProps *>(shadowView.props.get())) {
            auditScrollViewProps(shadowView.componentName, *scroll);
        }
        if (const auto *input =
                    dynamic_cast<const WebOSTextInputProps *>(shadowView.props.get())) {
            auditTextInputProps(shadowView.componentName, *input);
        }
    }

    if (auto *scroll = dynamic_cast<WebOSScrollView *>(view)) {
        if (const auto *props = dynamic_cast<const ScrollViewProps *>(shadowView.props.get())) {
            scroll->applyScrollProps(*props);
        }
    }

    if (auto *modal = dynamic_cast<WebOSModalView *>(view)) {
        if (const auto *props = dynamic_cast<const ModalHostViewProps *>(shadowView.props.get())) {
            modal->applyModalProps(*props);
        }
    }

    if (auto *input = dynamic_cast<WebOSTextInputView *>(view)) {
        if (const auto *props = dynamic_cast<const WebOSTextInputProps *>(shadowView.props.get())) {
            input->applyTextInputProps(*props);
        }
    }

#if RN_WEBOS_HAVE_VIDEO
    if (auto *video = dynamic_cast<WebOSVideoView *>(view)) {
        if (const auto *props = dynamic_cast<const WebOSVideoProps *>(shadowView.props.get())) {
            video->applyVideoProps(*props);
        }
    }
#endif

    if (auto *imageView = dynamic_cast<WebOSImageView *>(view)) {
        if (const auto *props = dynamic_cast<const ImageProps *>(shadowView.props.get())) {
            imageView->applyImageProps(*props);
        }
    }

    // The text itself is not a prop - it is the paragraph's state, because Fabric computes
    // it while measuring and hands the result back to the platform.
    if (auto *textView = dynamic_cast<WebOSTextView *>(view)) {
        if (const auto *state =
                    dynamic_cast<const ConcreteState<ParagraphState> *>(shadowView.state.get())) {
            const auto &data = state->getData();
            textView->setParagraph(data.attributedString, data.paragraphAttributes);
        }
    }
}

WebOSView *MountingManager::viewForTag(Tag tag) const {
    auto found = views_.find(tag);
    return found == views_.end() ? nullptr : found->second;
}

// Namespace scope for the same reason ReactHost's error counter is: there is one mounting
// manager in a process and the thing being counted is a property of the run.
static std::atomic<int> unhandledCommands{0};

int MountingManager::unhandledCommandCount() {
    return unhandledCommands.load();
}

void MountingManager::dispatchCommand(Tag tag, const std::string &name,
                                      const folly::dynamic &args) {
    WebOSView *view = viewForTag(tag);
    if (view == nullptr) {
        LOG(WARNING) << "[mount] command " << name << " for tag " << static_cast<int>(tag)
                     << ", which is not mounted";
        return;
    }
    // focus, blur and requestTVFocus are answered HERE rather than by the view, because
    // focus on this platform is FocusManager's idea and nothing else's - a view granting
    // itself focus would leave the manager's own record of who holds it wrong.
    //
    // All three names, because React Native uses different ones for the same intent:
    // ViewNativeComponent declares focus, blur and requestTVFocus; TextInput's native
    // components declare focus and blur. An app calling ref.focus() on either should get
    // the same thing.
    if (name == "focus" || name == "requestTVFocus") {
        focusManager_.requestFocus(tag);
        return;
    }
    if (name == "blur") {
        focusManager_.releaseFocus(tag);
        return;
    }
    if (!view->handleCommand(name, args)) {
        // Named rather than counted: the useful thing about an unhandled command is which
        // one it was. scrollTo, focus and blur all arrive here and all still do nothing,
        // and this is what will say so the first time an app depends on one.
        ++unhandledCommands;
        LOG(WARNING) << "[mount] no handler for command " << name << " on tag "
                     << static_cast<int>(tag);
    }
}

void MountingManager::performTransaction(const MountingTransaction &transaction) {
    for (const auto &mutation : transaction.getMutations()) {
        switch (mutation.type) {
            case ShadowViewMutation::Create: {
                // Created unparented: the Insert that follows decides where it goes. Its
                // props and layout arrive with the Create, so apply them now - Fabric does
                // not re-send them in the Insert.
                const auto &shadowView = mutation.newChildShadowView;
                auto *view = makeView(shadowView);
                view->setTag(shadowView.tag);
                applyToView(view, shadowView);
                rememberProps(shadowView);
                views_.emplace(shadowView.tag, view);
                focusManager_.viewMounted(shadowView.tag, view);
                // After viewMounted, not before: requestFocus looks the tag up, and at
                // Create time it is not registered yet.
                grantAutoFocus(view, shadowView.tag);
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
                // contentParent(), not the view itself: a scroll view puts its children
                // into an item it can move, and everything else answers with itself.
                auto *parent = parentView != nullptr ? parentView->contentParent() : rootItem_;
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
                applyToView(view, mutation.newChildShadowView);
                rememberProps(mutation.newChildShadowView);
                focusManager_.viewUpdated(mutation.newChildShadowView.tag);
                grantAutoFocus(view, mutation.newChildShadowView.tag);
                break;
            }

            case ShadowViewMutation::Remove: {
                if (auto *view = viewForTag(mutation.oldChildShadowView.tag)) {
                    // Before the unparenting, because that is the last moment the scene
                    // still knows where the focused view IS. By the time the Delete
                    // arrives its absoluteRect() walks a chain that no longer reaches the
                    // root and answers with a position relative to nothing - which is why
                    // removing the focused row used to throw the highlight to the top of
                    // the screen instead of to its neighbour (#21).
                    focusManager_.viewDetached(mutation.oldChildShadowView.tag);
                    // Unparented, not destroyed: a Remove can be followed by an Insert
                    // elsewhere. The Delete is what destroys it.
                    view->setParentItem(nullptr);
                }
                break;
            }

            case ShadowViewMutation::Delete: {
                const auto tag = mutation.oldChildShadowView.tag;
                if (auto *view = viewForTag(tag)) {
                    focusManager_.viewUnmounted(tag);
                    delete view;
                    views_.erase(tag);
                    mounted_.erase(tag);
                }
                break;
            }
        }
    }

    // The first frame a viewer could actually see - which is the number that decides
    // whether an app feels like part of the television or like a web page. Reported once,
    // because every transaction after this one is a re-render rather than a start-up.
    if (!firstTransactionDone_) {
        firstTransactionDone_ = true;
        LOG(INFO) << "[startup] first mount at " << std::fixed << std::setprecision(0)
                  << millisecondsSinceStart() << " ms, " << views_.size() << " views";
    }

    // After the whole transaction, not during it: a screen arrives as a batch of mutations,
    // and choosing during one focuses whichever view happened to be mounted first rather
    // than whichever is topmost on screen.
    //
    // This is what a television needs and a phone does not. When react-navigation pushes a
    // screen, the view holding focus is unmounted with the old one, and nothing takes its
    // place - so the remote's OK does nothing until the viewer presses an arrow key to wake
    // the focus model up, and in the meantime focus can wander somewhere they cannot see.
    focusManager_.settleFocusAfterTransaction();
}

}  // namespace facebook::react::webos
