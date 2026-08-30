/*
 * The parsing half of the header beside this one. Modelled on ReactCommon's own
 * platform/tvos version, which is the smallest correct example of this shape - one field,
 * parsed in the constructor and again in setProp, because Fabric reaches props both ways
 * depending on the C++ props-iterator feature flag.
 */
#include "HostPlatformViewProps.h"

#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

HostPlatformViewProps::HostPlatformViewProps(
        const PropsParserContext &context, const HostPlatformViewProps &sourceProps,
        const RawProps &rawProps, const std::function<bool(const std::string &)> &filterObjectKeys)
    : BaseViewProps(context, sourceProps, rawProps, filterObjectKeys),
      elevation(convertRawProp(context, rawProps, "elevation", sourceProps.elevation, {})),
      focusable(convertRawProp(context, rawProps, "focusable", sourceProps.focusable, false)) {}

void HostPlatformViewProps::setProp(const PropsParserContext &context, RawPropsPropNameHash hash,
                                    const char *propName, const RawValue &value) {
    BaseViewProps::setProp(context, hash, propName, value);

    static auto defaults = HostPlatformViewProps{};

    switch (hash) {
        RAW_SET_PROP_SWITCH_CASE_BASIC(elevation);
        RAW_SET_PROP_SWITCH_CASE_BASIC(focusable);
    }
}

}  // namespace facebook::react
