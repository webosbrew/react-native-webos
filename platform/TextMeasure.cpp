/*
 * Measuring text with Qt, for whichever ABI half is running.
 *
 * The body here was TextLayoutManager::measure until a universal build needed two of it -
 * see platform/TextMeasure.h for why the call arrives through a pointer. Measuring and
 * painting must agree exactly, so both still go through TextSupport, which is compiled
 * into this half alongside it.
 */
#include "TextMeasure.h"

#include "TextSupport.h"

#include <QtGui/QFontMetricsF>
#include <QtGui/QTextLayout>

#include <cmath>

namespace facebook::react::webos {

namespace {

TextMeasurement measureWithQt(const AttributedStringBox &attributedStringBox,
                              const ParagraphAttributes &paragraphAttributes,
                              const LayoutConstraints &layoutConstraints) {
    const auto &attributedString = attributedStringBox.getValue();

    TextMeasurement::Attachments attachments;
    if (attributedString.isEmpty()) {
        // Clamped rather than zero: ParagraphShadowNode asserts that whatever comes back
        // lies within the constraints, and a minimum width above zero is perfectly legal.
        return TextMeasurement{.size = layoutConstraints.clamp({.width = 0, .height = 0}),
                               .attachments = attachments};
    }

    const QString text = webos::toQString(attributedString);
    QTextLayout layout(text);
    // The first fragment's font is the layout's own; per-fragment fonts arrive as formats,
    // but QTextLayout still needs one to compute line heights for empty ranges.
    layout.setFont(webos::fontFor(attributedString.getFragments().front().textAttributes));
    webos::applyFormats(layout, attributedString);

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

    // Rounded up so a fractional advance never clips the last glyph - and then clamped,
    // because rounding up is exactly what can push a width past the maximum it was just
    // laid out against. ParagraphShadowNode::measureContent asserts the result is inside
    // the constraints; the television's Release build compiles that assert away, so this
    // was only ever going to be found by a build with assertions on.
    return TextMeasurement{
            .size = layoutConstraints.clamp(
                    {.width = static_cast<Float>(std::ceil(size.width())),
                     .height = static_cast<Float>(std::ceil(size.height()))}),
            .attachments = attachments};
}

}  // namespace

void installQtTextMeasurement() {
    setTextMeasureFn(&measureWithQt);
}

}  // namespace facebook::react::webos
