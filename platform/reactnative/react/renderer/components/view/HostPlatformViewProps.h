/*
 * `elevation`, so a television can draw the shadow the app actually asked for.
 *
 * ReactCommon's platform/cxx copy of this header is `using HostPlatformViewProps =
 * BaseViewProps;` - no extra props at all - and that is what this port compiled against
 * until now. The consequence was invisible rather than loud: an app styling a focused card
 * the way every Android TV app does, with `elevation` beside the iOS shadow quartet, had
 * its elevation silently discarded, and we drew the quartet instead. Android does the
 * opposite, drawing the elevation and largely ignoring the quartet, so the same app looked
 * different on the two - measurably: on Amazon's TV sample, ~35px of glow above a focused
 * card on Android against 6px of bare border here.
 *
 * The fork's own platform/tvos copy adds `focusable` and nothing else - no elevation,
 * because tvOS has none - so it could not simply be adopted for this. This is the same
 * shape, 30 lines, with the one field Android defines and TV apps are written against.
 *
 * Adding a prop here is only half of it: js/BaseViewConfig.webos.js has to name it too, or
 * a static view config drops it in JavaScript long before it reaches this struct.
 */
#pragma once

#include <react/renderer/components/view/BaseViewProps.h>
#include <react/renderer/core/PropsParserContext.h>

namespace facebook::react {

class HostPlatformViewProps : public BaseViewProps {
public:
    HostPlatformViewProps() = default;
    HostPlatformViewProps(const PropsParserContext &context,
                          const HostPlatformViewProps &sourceProps, const RawProps &rawProps,
                          const std::function<bool(const std::string &)> &filterObjectKeys = nullptr);

    void setProp(const PropsParserContext &context, RawPropsPropNameHash hash, const char *propName,
                 const RawValue &value);

#pragma mark - Props

    // Android's units: density-independent pixels of height above the surface. Not a
    // shadow itself - WebOSView turns it into one, because nothing else here has a
    // z-ordered compositor to do it properly.
    Float elevation{};

    // The fork's own TV focusability, and the reason this port stopped inventing its own.
    // ReactCommon's platform/tvos copy of this header carries exactly this field; Pressable
    // and every Touchable set it - `focusable={focusable !== false && isTVSelectable !==
    // false}` - so an ordinary app is navigable by remote with no TV-specific JSX, while a
    // plain <View> stays out of the focus order. That distinction is what lets an app bring
    // its own focus engine without fighting this one.
    bool focusable{false};
};

}  // namespace facebook::react
