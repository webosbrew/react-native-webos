/*
 * Text measurement for webOS, replacing React Native's cross-platform stub.
 *
 * Fabric measures text during layout: Yoga asks the paragraph how big it wants to be, and
 * the answer has to come from whatever can actually draw glyphs. React Native ships an
 * implementation per platform for this reason, and the `cxx` one - the only one that is
 * not Android or Apple - returns the constraint's *minimum* size, so every string measures
 * as nothing and every <Text> lays out at zero height. cmake/platform.cmake swaps this
 * file in for it.
 *
 * What this file no longer contains is the measuring. That is in platform/TextMeasure.cpp,
 * on the far side of a function pointer, because a compat build has two Qt halves and
 * this class belongs to neither - it is React's, called from ParagraphShadowNode, and it
 * has to reach whichever half is running. TextMeasure.h says why at length.
 */
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>

#include "TextMeasure.h"

#include <glog/logging.h>

#include <cstdio>
#include <cstdlib>

namespace facebook::react::webos {

namespace {
TextMeasureFn g_measure = nullptr;
}  // namespace

void setTextMeasureFn(TextMeasureFn measure) {
    g_measure = measure;
}

}  // namespace facebook::react::webos

namespace facebook::react {

TextLayoutManager::TextLayoutManager(
        const std::shared_ptr<const ContextContainer> &contextContainer)
    : contextContainer_(contextContainer), textMeasureCache_(kSimpleThreadSafeCacheSizeCap) {}

TextMeasurement TextLayoutManager::measure(
        const AttributedStringBox &attributedStringBox,
        const ParagraphAttributes &paragraphAttributes,
        const TextLayoutContext & /*layoutContext*/,
        const LayoutConstraints &layoutConstraints) const {
    // Never null in a running application: the Qt half installs its measurement before it
    // creates a surface, and nothing measures text before there is one. If it ever is, say
    // so and stop - the alternative is every string on screen laying out at zero height,
    // which is the exact bug this file exists to fix and is far harder to recognise.
    if (facebook::react::webos::g_measure == nullptr) {
        LOG(ERROR) << "[text] no measurement installed - see platform/TextMeasure.h";
        abort();
    }
    return facebook::react::webos::g_measure(attributedStringBox, paragraphAttributes,
                                            layoutConstraints);
}

}  // namespace facebook::react
