// P8's proof: the TV focus props survive the trip from raw props into ViewProps.
//
// This is the seam that fails silently. react-native-tvos declares nextFocusUp,
// hasTVPreferredFocus and trapFocus* behind Apple's TARGET_OS_TV, which the headers never
// include - so if cmake/flags.cmake stopped defining it, or a react-native without the
// fork were installed, every one of these props would simply cease to exist and an app
// setting them would get no error, no warning, and no behaviour. FocusManager would read
// zeroes forever and spatial navigation would look exactly as it does today, which is what
// makes the failure so hard to see by looking.
//
// So this asserts rather than prints. A value that did not survive parsing exits non-zero.
//
// Note what this does NOT prove: that FocusManager acts on them. That needs a Qt scene and
// real key input, and it is checked on a television. This proves the layer underneath -
// that the values arrive in C++ at all.
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/utils/ContextContainer.h>

#include <cstdio>
#include <memory>

using namespace facebook::react;

static int failures = 0;

static void check(const char *what, long long got, long long want) {
    const bool ok = got == want;
    printf("  %-24s %-6lld %s\n", what, got, ok ? "ok" : "FAILED");
    if (!ok) {
        printf("      expected %lld\n", want);
        ++failures;
    }
}

int main() {
#if !defined(TARGET_OS_TV) || !TARGET_OS_TV
    printf("[tv-focus] TARGET_OS_TV is not defined - the TV props do not exist in this "
           "build. See cmake/flags.cmake.\n");
    return 1;
#else
    auto contextContainer = std::make_shared<const ContextContainer>();
    ComponentDescriptorParameters parameters{
            EventDispatcher::Weak{}, contextContainer, nullptr};
    ViewComponentDescriptor viewDescriptor{parameters};
    PropsParserContext parserContext{1, *contextContainer};

    // The tags are deliberately not neighbours of anything: this probe is about parsing,
    // and a real override is tested on the television by pointing focus somewhere the
    // geometry would never send it.
    auto props = viewDescriptor.cloneProps(
            parserContext, nullptr,
            RawProps(folly::dynamic::object("nextFocusUp", 11)("nextFocusDown", 22)(
                    "nextFocusLeft", 33)("nextFocusRight", 44)("hasTVPreferredFocus", true)(
                    "trapFocusLeft", true)("trapFocusRight", false)("isTVSelectable", true)));
    const auto &view = static_cast<const ViewProps &>(*props);

    printf("[tv-focus] props parsed into ViewProps:\n");
    check("nextFocusUp", view.nextFocusUp.value_or(-1), 11);
    check("nextFocusDown", view.nextFocusDown.value_or(-1), 22);
    check("nextFocusLeft", view.nextFocusLeft.value_or(-1), 33);
    check("nextFocusRight", view.nextFocusRight.value_or(-1), 44);
    check("hasTVPreferredFocus", view.hasTVPreferredFocus, 1);
    check("trapFocusLeft", view.trapFocusLeft, 1);
    check("trapFocusRight", view.trapFocusRight, 0);
    check("isTVSelectable", view.isTVSelectable, 1);

    // An absent prop must stay absent rather than defaulting to a real tag - 0 is what
    // WebOSView stores for "not set", and a view that silently claimed tag 0 as a target
    // would be indistinguishable from one that named nothing.
    auto bare = viewDescriptor.cloneProps(parserContext, nullptr, RawProps(folly::dynamic::object()));
    const auto &bareView = static_cast<const ViewProps &>(*bare);
    check("unset stays unset", bareView.nextFocusUp.has_value() ? 1 : 0, 0);

    printf("[tv-focus] %s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
#endif
}
