// P5, first half: Fabric's mounting instructions, on a TV.
//
// A shadow tree is only half of what a platform needs. The other half is the list of
// mutations that comes out of a commit - Create this view, Insert it there, Update these
// props - because that list is precisely what a platform layer consumes. Whether those
// instructions end up as QQuickItems or as Skia draw calls, this is the seam they arrive
// through, and it is the last thing that can be proven without a JavaScript bundle.
//
// Still no JS here: the tree is committed from C++, exactly as the UIManager would do it
// on behalf of React.
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/mounting/MountingCoordinator.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/renderer/mounting/ShadowTreeDelegate.h>
#include <react/utils/ContextContainer.h>

#include <cstdio>
#include <memory>
#include <vector>

using namespace facebook::react;

namespace {

// The delegate is where a platform would hook into commits. Fabric asks it for a final
// say on every tree before it becomes the mounted one; this one just passes them through.
class PassThroughDelegate : public ShadowTreeDelegate {
public:
    RootShadowNode::Unshared shadowTreeWillCommit(
            const ShadowTree & /*shadowTree*/,
            const RootShadowNode::Shared & /*oldRootShadowNode*/,
            const RootShadowNode::Unshared &newRootShadowNode,
            const ShadowTreeCommitOptions & /*commitOptions*/) const override {
        return newRootShadowNode;
    }

    void shadowTreeDidFinishTransaction(
            std::shared_ptr<const MountingCoordinator> /*mountingCoordinator*/,
            bool /*mountSynchronously*/) const override {
        printf("[fabric] commit finished\n");
    }

    void shadowTreeDidFinishReactCommit(const ShadowTree & /*shadowTree*/) const override {}

    void shadowTreeDidPromoteReactRevision(const ShadowTree & /*shadowTree*/) const override {}
};

const char *mutationName(ShadowViewMutation::Type type) {
    switch (type) {
        case ShadowViewMutation::Create:
            return "Create";
        case ShadowViewMutation::Delete:
            return "Delete";
        case ShadowViewMutation::Insert:
            return "Insert";
        case ShadowViewMutation::Remove:
            return "Remove";
        case ShadowViewMutation::Update:
            return "Update";
    }
    return "?";
}

std::shared_ptr<const ShadowNode> makeView(
        const ViewComponentDescriptor &descriptor,
        const PropsParserContext &parserContext,
        Tag tag,
        folly::dynamic rawProps) {
    auto props = descriptor.cloneProps(parserContext, nullptr, RawProps(std::move(rawProps)));
    auto family = descriptor.createFamily({tag, 1, nullptr});
    return descriptor.createShadowNode(
            ShadowNodeFragment{props, ShadowNodeFragment::childrenPlaceholder(),
                               ShadowNodeFragment::statePlaceholder()},
            family);
}

}  // namespace

int main() {
    auto contextContainer = std::make_shared<const ContextContainer>();
    ComponentDescriptorParameters parameters{
            EventDispatcher::Weak{}, contextContainer, nullptr};
    RootComponentDescriptor rootDescriptor{parameters};
    ViewComponentDescriptor viewDescriptor{parameters};
    PropsParserContext parserContext{1, *contextContainer};

    auto layoutConstraints = LayoutConstraints{};
    layoutConstraints.minimumSize = {1920, 1080};
    layoutConstraints.maximumSize = {1920, 1080};

    PassThroughDelegate delegate;
    ShadowTree shadowTree{1, layoutConstraints, LayoutContext{}, delegate, *contextContainer};

    // Three buttons down the left, the same screen the Qt samples draw.
    shadowTree.commit(
            [&](const RootShadowNode &oldRootShadowNode) {
                std::vector<std::shared_ptr<const ShadowNode>> children;
                for (int index = 0; index < 3; ++index) {
                    children.push_back(makeView(
                            viewDescriptor, parserContext, 100 + index,
                            // Flexbox, so siblings stack and margins accumulate: the
                            // first one is offset from the top, the rest are spaced.
                            folly::dynamic::object("width", 620)("height", 96)(
                                    "marginLeft", 90)("marginTop", index == 0 ? 470 : 20)(
                                    "backgroundColor", index == 0 ? 0xFF41CD52 : 0xFF1C242C)));
                }
                return std::static_pointer_cast<RootShadowNode>(
                        oldRootShadowNode.ShadowNode::clone(ShadowNodeFragment{
                                ShadowNodeFragment::propsPlaceholder(),
                                std::make_shared<const std::vector<
                                        std::shared_ptr<const ShadowNode>>>(children)}));
            },
            {});

    // What a platform layer would receive and turn into real views.
    auto mountingCoordinator = shadowTree.getMountingCoordinator();
    auto transaction = mountingCoordinator->pullTransaction();
    if (!transaction.has_value()) {
        printf("no transaction - nothing to mount\n");
        return 1;
    }

    printf("[fabric] mutations in transaction %d:\n", transaction->getNumber());
    for (const auto &mutation : transaction->getMutations()) {
        const auto &view = mutation.type == ShadowViewMutation::Delete ||
                                   mutation.type == ShadowViewMutation::Remove
                           ? mutation.oldChildShadowView
                           : mutation.newChildShadowView;
        const auto &frame = view.layoutMetrics.frame;
        printf("  %-6s %-8s tag %-4d  %g,%g %gx%g\n", mutationName(mutation.type),
               view.componentName != nullptr ? view.componentName : "", view.tag,
               frame.origin.x, frame.origin.y, frame.size.width, frame.size.height);
    }

    printf("P5 OK\n");
    return 0;
}
