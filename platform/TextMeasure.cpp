/*
 * Measuring text with Qt, for whichever ABI half is running.
 *
 * The body here was TextLayoutManager::measure until a compat build needed two of it -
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

    // lineHeight goes to BOTH halves or to neither. It changes how tall the text is, so a
    // measurement taken without it and a paint taken with it disagree, and the visible
    // result is text clipped by the box Yoga was told to make. Alignment is the opposite
    // case and stays absent here - it moves lines inside a width without changing the size.
    // adjustsFontSizeToFit needs a HEIGHT, and this is the only side that has one: the
    // constraint Yoga is measuring against. It is usually infinite - a <Text> whose height
    // nobody fixed is measured with an unbounded one - and FontFit takes that as "no height
    // to fit to" rather than as zero, leaving maximumNumberOfLines as the thing to fit
    // inside. The case where the app DID fix a height never reaches here at all: Yoga skips
    // the measure callback entirely when both dimensions are exact, so a fixed-size <Text>
    // is shrunk in WebOSTextView and nowhere else.
    const auto size = webos::layoutText(layout, layoutConstraints.maximumSize.width,
                                        paragraphAttributes.maximumNumberOfLines,
                                        TextAlignment::Natural,
                                        webos::lineHeightOf(attributedString),
                                        paragraphAttributes.ellipsizeMode,
                                        webos::fontFitFor(paragraphAttributes,
                                                          layoutConstraints.maximumSize.height));

    // Attachments are inline views. Fabric lays them out itself and only needs to be told
    // where the text put them; each occupies one object-replacement character.
    int characterIndex = 0;
    for (const auto &fragment : attributedString.getFragments()) {
        if (!fragment.isAttachment()) {
            // The transformed length, for the same reason formatsFor uses it: these are
            // offsets into the string the layout was given, and textTransform can change
            // how long a fragment is.
            characterIndex += webos::transformedLengthOf(fragment);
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
