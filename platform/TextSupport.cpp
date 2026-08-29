#include "TextSupport.h"

#include <react/renderer/graphics/ColorComponents.h>

#include <cmath>

namespace facebook::react::webos {

namespace {

bool isSet(Float value) {
    return !std::isnan(value);
}

}  // namespace

QString toQString(const AttributedString &attributedString) {
    QString text;
    for (const auto &fragment : attributedString.getFragments()) {
        if (fragment.isAttachment()) {
            // An inline view. It occupies one object-replacement character so that the
            // surrounding text lays out around it.
            text.append(QChar::ObjectReplacementCharacter);
            continue;
        }
        text.append(QString::fromStdString(fragment.string));
    }
    return text;
}

QFont fontFor(const TextAttributes &textAttributes, float defaultPixelSize) {
    QFont font;
    if (!textAttributes.fontFamily.empty()) {
        font.setFamily(QString::fromStdString(textAttributes.fontFamily));
    }

    // Pixels, not points: React Native sizes are device-independent pixels, and a TV
    // renders at 1:1. setPointSize would scale them by the display's DPI.
    float fontSize = isSet(textAttributes.fontSize) ? textAttributes.fontSize : defaultPixelSize;
    if (isSet(textAttributes.fontSizeMultiplier) && textAttributes.fontSizeMultiplier > 0) {
        fontSize *= textAttributes.fontSizeMultiplier;
    }
    font.setPixelSize(static_cast<int>(std::round(fontSize)));

    if (textAttributes.fontWeight.has_value()) {
        // Both scales run 100-900 in CSS terms, but Qt's QFont::Weight enum is 0-99 in
        // Qt 5. QFont::setWeight takes the Qt scale, so map rather than assign.
        const int cssWeight = static_cast<int>(*textAttributes.fontWeight);
        static const struct {
            int css;
            QFont::Weight qt;
        } kWeights[] = {{100, QFont::Thin},      {200, QFont::ExtraLight}, {300, QFont::Light},
                        {400, QFont::Normal},    {500, QFont::Medium},     {600, QFont::DemiBold},
                        {700, QFont::Bold},      {800, QFont::ExtraBold},  {900, QFont::Black}};
        QFont::Weight weight = QFont::Normal;
        for (const auto &candidate : kWeights) {
            if (cssWeight >= candidate.css) {
                weight = candidate.qt;
            }
        }
        font.setWeight(weight);
    }

    if (textAttributes.fontStyle.has_value()) {
        font.setItalic(*textAttributes.fontStyle == FontStyle::Italic ||
                       *textAttributes.fontStyle == FontStyle::Oblique);
    }

    if (isSet(textAttributes.letterSpacing)) {
        font.setLetterSpacing(QFont::AbsoluteSpacing, textAttributes.letterSpacing);
    }

    if (textAttributes.textDecorationLineType.has_value()) {
        const auto decoration = *textAttributes.textDecorationLineType;
        font.setUnderline(decoration == TextDecorationLineType::Underline ||
                          decoration == TextDecorationLineType::UnderlineStrikethrough);
        font.setStrikeOut(decoration == TextDecorationLineType::Strikethrough ||
                          decoration == TextDecorationLineType::UnderlineStrikethrough);
    }

    return font;
}

QVector<QTextLayout::FormatRange> formatsFor(const AttributedString &attributedString) {
    QVector<QTextLayout::FormatRange> formats;
    int start = 0;
    for (const auto &fragment : attributedString.getFragments()) {
        const int length = fragment.isAttachment()
                           ? 1
                           : QString::fromStdString(fragment.string).length();
        if (length == 0) {
            continue;
        }

        QTextLayout::FormatRange range;
        range.start = start;
        range.length = length;
        range.format.setFont(fontFor(fragment.textAttributes));
        if (fragment.textAttributes.foregroundColor) {
            const auto components = colorComponentsFromColor(fragment.textAttributes.foregroundColor);
            range.format.setForeground(QColor::fromRgbF(components.red, components.green,
                                                        components.blue, components.alpha));
        }
        if (fragment.textAttributes.backgroundColor) {
            const auto components = colorComponentsFromColor(fragment.textAttributes.backgroundColor);
            range.format.setBackground(QColor::fromRgbF(components.red, components.green,
                                                        components.blue, components.alpha));
        }
        formats.append(range);
        start += length;
    }
    return formats;
}

void applyFormats(QTextLayout &layout, const AttributedString &attributedString) {
    const QVector<QTextLayout::FormatRange> ranges = formatsFor(attributedString);
    QList<QTextLayout::FormatRange> asList;
    asList.reserve(ranges.size());
    for (const QTextLayout::FormatRange &range : ranges) {
        asList.append(range);
    }
    // Built by hand rather than with QVector::toList(), which is itself deprecated in 5.14
    // and would trade one deprecation warning for another.
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    layout.setAdditionalFormats(asList);
    QT_WARNING_POP
}

QSizeF layoutText(QTextLayout &layout, qreal maximumWidth, int maxLines,
                  TextAlignment alignment) {
    QTextOption option = layout.textOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);

    layout.beginLayout();
    qreal height = 0;
    qreal width = 0;
    int lines = 0;
    while (true) {
        QTextLine line = layout.createLine();
        if (!line.isValid()) {
            break;
        }
        line.setLineWidth(maximumWidth);
        // textAlign, which nothing here honoured until now: every line began at x = 0, so
        // a centred label - React Native's own <Button> among them - sat against the left
        // edge of whatever box it was given. Natural is left here; a right-to-left script
        // would want the other end, and this is where that belongs when it matters.
        qreal x = 0;
        if (std::isfinite(maximumWidth)) {
            const qreal slack = std::max(qreal(0), maximumWidth - line.naturalTextWidth());
            switch (alignment) {
                case TextAlignment::Center: x = slack / 2; break;
                case TextAlignment::Right: x = slack; break;
                case TextAlignment::Natural:
                case TextAlignment::Left:
                case TextAlignment::Justified: break;
            }
        }
        line.setPosition(QPointF(x, height));
        height += line.height();
        width = std::max(width, line.naturalTextWidth());
        if (maxLines > 0 && ++lines >= maxLines) {
            break;
        }
    }
    layout.endLayout();

    return QSizeF(width, height);
}

}  // namespace facebook::react::webos
