// P4's proof: React Native's own renderer, running on a webOS TV.
//
// No JavaScript here - this is the C++ half of Fabric doing what it does for every RN
// app: parse props, build a shadow tree, and lay it out with Yoga. If this runs, the
// dependency wall is not merely compiled, it works.
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/components/view/ViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/utils/ContextContainer.h>

#include <cstdio>
#include <memory>
#include <vector>

using namespace facebook::react;

int main() {
    auto contextContainer = std::make_shared<const ContextContainer>();
    ComponentDescriptorParameters parameters{
            EventDispatcher::Weak{}, contextContainer, nullptr};

    RootComponentDescriptor rootDescriptor{parameters};
    ViewComponentDescriptor viewDescriptor{parameters};
    printf("[fabric] descriptors: %s, %s\n",
           rootDescriptor.getComponentName(), viewDescriptor.getComponentName());

    PropsParserContext parserContext{1, *contextContainer};

    // A 1920x1080 root, as the TV would hand us.
    auto layoutConstraints = LayoutConstraints{};
    layoutConstraints.minimumSize = {1920, 1080};
    layoutConstraints.maximumSize = {1920, 1080};

    auto rootProps = std::make_shared<const RootProps>(
            parserContext, RootProps{}, layoutConstraints, LayoutContext{});
    auto rootFamily = rootDescriptor.createFamily({1, 1, nullptr});
    auto rootNode = std::static_pointer_cast<RootShadowNode>(
            rootDescriptor.createShadowNode(
                    ShadowNodeFragment{rootProps, ShadowNodeFragment::childrenPlaceholder(),
                                       ShadowNodeFragment::statePlaceholder()},
                    rootFamily));

    // One child: a 620x96 button-sized view, 90 from the left, like the samples.
    auto childProps = viewDescriptor.cloneProps(
            parserContext, nullptr,
            RawProps(folly::dynamic::object("width", 620)("height", 96)("marginLeft", 90)(
                    "marginTop", 470)("backgroundColor", 0xFF41CD52)));
    auto childFamily = viewDescriptor.createFamily({2, 1, nullptr});
    auto childNode = viewDescriptor.createShadowNode(
            ShadowNodeFragment{childProps, ShadowNodeFragment::childrenPlaceholder(),
                               ShadowNodeFragment::statePlaceholder()},
            childFamily);

    auto children = std::make_shared<const std::vector<std::shared_ptr<const ShadowNode>>>(
            std::vector<std::shared_ptr<const ShadowNode>>{childNode});
    // RootShadowNode declares its own clone(LayoutConstraints, LayoutContext), which
    // hides the base one, so the base has to be named explicitly.
    rootNode = std::static_pointer_cast<RootShadowNode>(rootNode->ShadowNode::clone(
            ShadowNodeFragment{ShadowNodeFragment::propsPlaceholder(), children}));

    // Yoga runs here.
    rootNode->layoutIfNeeded();

    auto &laidOutRoot = static_cast<const LayoutableShadowNode &>(*rootNode);
    auto rootFrame = laidOutRoot.getLayoutMetrics().frame;
    printf("[fabric] root frame:  %g,%g %gx%g\n", rootFrame.origin.x, rootFrame.origin.y,
           rootFrame.size.width, rootFrame.size.height);

    auto &laidOutChild =
            static_cast<const LayoutableShadowNode &>(*rootNode->getChildren().at(0));
    auto childFrame = laidOutChild.getLayoutMetrics().frame;
    printf("[fabric] child frame: %g,%g %gx%g\n", childFrame.origin.x, childFrame.origin.y,
           childFrame.size.width, childFrame.size.height);

    printf("P4 OK\n");
    return 0;
}
