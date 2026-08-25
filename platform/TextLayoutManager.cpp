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
 * Measuring and painting must agree exactly, so both go through TextSupport.
 */
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>

#include "TextSupport.h"

#include <QtGui/QFontMetricsF>
#include <QtGui/QTextLayout>

namespace facebook::react {

TextLayoutManager::TextLayoutManager(
        const std::shared_ptr<const ContextContainer> &contextContainer)
    : contextContainer_(contextContainer), textMeasureCache_(kSimpleThreadSafeCacheSizeCap) {}

TextMeasurement TextLayoutManager::measure(
        const AttributedStringBox &attributedStringBox,
        const ParagraphAttributes &paragraphAttributes,
        const TextLayoutContext & /*layoutContext*/,
        const LayoutConstraints &layoutConstraints) const {
    const auto &attributedString = attributedStringBox.getValue();

    TextMeasurement::Attachments attachments;
    if (attributedString.isEmpty()) {
        return TextMeasurement{.size = {.width = 0, .height = 0}, .attachments = attachments};
    }

    const QString text = webos::toQString(attributedString);
    QTextLayout layout(text);
    // The first fragment's font is the layout's own; per-fragment fonts arrive as formats,
    // but QTextLayout still needs one to compute line heights for empty ranges.
    layout.setFont(webos::fontFor(attributedString.getFragments().front().textAttributes));
    layout.setFormats(webos::formatsFor(attributedString));

    const auto size = webos::layoutText(layout, layoutConstraints.maximumSize.width,
                                        paragraphAttributes.maximumNumberOfLines);

    // Attachments are inline views. Fabric lays them out itself and only needs to be told
    // where the text put them; each occupies one object-replacement character.
    int characterIndex = 0;
    for (const auto &fragment : attributedString.getFragments()) {
        if (!fragment.isAttachment()) {
            characterIndex += QString::fromStdString(fragment.string).length();
            continue;
        }
        QTextLine line = layout.lineForTextPosition(characterIndex);
        const qreal x = line.isValid() ? line.cursorToX(characterIndex) : 0;
        const qreal y = line.isValid() ? line.y() : 0;
        attachments.push_back(TextMeasurement::Attachment{
                .frame = {.origin = {.x = static_cast<Float>(x), .y = static_cast<Float>(y)},
                          .size = {.width = fragment.parentShadowView.layoutMetrics.frame.size.width,
                                   .height = fragment.parentShadowView.layoutMetrics.frame.size.height}},
                .isClipped = false});
        characterIndex += 1;
    }

    return TextMeasurement{
            .size = {.width = static_cast<Float>(std::ceil(size.width())),
                     .height = static_cast<Float>(std::ceil(size.height()))},
            .attachments = attachments};
}

}  // namespace facebook::react
