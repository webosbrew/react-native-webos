/*
 * Whether a <View> that carries only TV focus props still becomes a real view.
 *
 * React Native flattens away views that draw nothing and receive nothing: a
 * <View style={{flexDirection: 'row'}}> with no background, no border and no accessible
 * prop produces layout and no host view at all. That is a large win on a phone and it is
 * exactly wrong for a focus container, because trapFocusRight is a statement a container
 * makes about the region it occupies - and FocusManager walks the view tree to find it. A
 * flattened row is not in that tree, so the trap silently does nothing.
 *
 * ViewShadowNode::initialize offers each platform this hook for precisely this, and using
 * it is a very different thing from carrying a props class of this port's own: nothing
 * here is duplicated, and the twenty-odd conditions that decide flattening stay upstream's
 * to maintain. Only the platform-specific answer is ours.
 *
 * The include path puts this ahead of ReactCommon's own platform/cxx copy, whose answer is
 * an unconditional false. So is the fork's platform/tvos copy, which is why this could not
 * simply be borrowed: react-native-tvos declares the props but never makes them keep a
 * view alive, and an Apple TV app gets away with it because its focus containers tend to
 * carry a background or an accessible prop that forms a view for other reasons.
 *
 * Discovered by measurement, not by reading: a trapFocusRight row let focus walk straight
 * out of it, identically to the same example with the prop deleted.
 */
#pragma once

#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ShadowNodeTraits.h>

namespace facebook::react::HostPlatformViewTraitsInitializer {

// Containment - the props whose whole meaning is "focus stays inside ME". These need a
// STACKING CONTEXT, not merely a view, and the difference is not cosmetic: Fabric's
// differentiator nests a subtree under an ancestor only when that ancestor forms a
// stacking context. A node that forms a view without one is mounted as a SIBLING of its
// own children, which are hoisted to the nearest stacking context above it.
//
// That distinction cost a debugging session. With formsView alone the trapping row was
// created and its trapFocusRight was read correctly, and it still did nothing, because
// FocusManager walks parentItem() to find a container and the row was never any button's
// parent - every button was mounted directly on the surface root.
inline bool containsFocus(const ViewProps &props) {
#if defined(TARGET_OS_TV) && TARGET_OS_TV
    return props.autoFocus || props.trapFocusUp || props.trapFocusDown ||
           props.trapFocusLeft || props.trapFocusRight;
#else
    (void)props;
    return false;
#endif
}

inline bool formsView(const ViewProps &props) {
#if defined(TARGET_OS_TV) && TARGET_OS_TV
    // hasTVPreferredFocus needs a view of its own but has nothing to say about its
    // children, so it stops here rather than forcing a stacking context.
    //
    // isTVSelectable and the nextFocus* targets are deliberately absent altogether:
    // nextFocus* is read off the view that ALREADY holds focus, which is focusable and so
    // already forms a view, and forcing a host view for every element carrying a prop is
    // a cost paid on every frame of every list.
    return containsFocus(props) || props.hasTVPreferredFocus;
#else
    (void)props;
    return false;
#endif
}

inline bool formsStackingContext(const ViewProps &props) {
    // Yes for containment, and only for containment. A stacking context also changes paint
    // order and clipping, which is a real cost to impose - so an app that merely names a
    // preferred starting control does not get one.
    return containsFocus(props);
}

inline bool isKeyboardFocusable(const ViewProps & /*props*/) {
    return false;
}

}  // namespace facebook::react::HostPlatformViewTraitsInitializer
