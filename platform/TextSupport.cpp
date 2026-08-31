#include "TextSupport.h"

#include <react/renderer/graphics/ColorComponents.h>

#include <cmath>
#include <limits>

namespace facebook::react::webos {

namespace {

bool isSet(Float value) {
    return !std::isnan(value);
}

// Case mapping, one character at a time.
//
// NOT QString::toUpper(). Against the 5.15 headers this compiles with, that is an inline
// call to QString::toUpper_helper(const QString &) - a symbol introduced in Qt 5.5 and
// exported by no firmware this targets. The cross build links it happily, because the
// linker is content with a lazy binding, and the firmware symbol check is what says no.
//
// QChar::toUpper() resolves to QChar::toUpper(uint) instead, which has been exported since
// Qt 4. Two things are given up by working per character, and both are worth stating rather
// than discovering: a mapping that changes LENGTH cannot happen, so U+00DF stays "ß" where
// QString::toUpper() would give "SS"; and a character outside the BMP is a surrogate pair
// that this maps half at a time, which leaves it unchanged, since neither half is a letter.
// Neither costs a television anything - both are wrong only for text this platform's fonts
// largely cannot draw - and the alternative is an app that will not start.
QString mapCase(const QString &text, bool toUpper) {
    QString out;
    out.reserve(text.length());
    for (const QChar character : text) {
        out.append(toUpper ? character.toUpper() : character.toLower());
    }
    return out;
}

// One fragment's text, with textTransform applied.
//
// Shared by toQString and formatsFor rather than done in the first and forgotten in the
// second, and that is not tidiness: formats are character RANGES over the string toQString
// built, so the two must agree about every fragment's length, and the only way to be sure
// of that is for both to ask the same function.
QString transformedText(const AttributedString::Fragment &fragment) {
    if (fragment.isAttachment()) {
        // An inline view. It occupies one object-replacement character so that the
        // surrounding text lays out around it.
        return QString(QChar::ObjectReplacementCharacter);
    }
    // Newlines become U+2028 LINE SEPARATOR, which is what makes them break.
    //
    // QTextLayout does not treat U+000A as anything - its line loop breaks on WIDTH, and a
    // newline is just another character to it, so `"one\ntwo"` came out as "onetwo". Qt
    // expects the caller to have split paragraphs itself, which is what QTextDocument does
    // and this does not. U+2028 is the character its text engine DOES take as a mandatory
    // break inside one layout, so the split can be expressed in the string rather than by
    // running a layout per paragraph and keeping the format ranges aligned across them.
    //
    // Done here, in the shared helper, so that toQString and formatsFor see the same
    // lengths. CRLF is the one case that shortens - two characters become one - and it
    // shortens identically for both.
    //
    // WebOSTextInputView has done this since multiline inputs were written; see the
    // `shown.replace` there. <Text> is simply the half that never got it, which is worth
    // knowing because it means the technique was already proven on a television rather
    // than chosen here.
    QString text = QString::fromStdString(fragment.string);
    text.replace(QStringLiteral("\r\n"), QString(QChar::LineSeparator));
    text.replace(QLatin1Char('\n'), QChar(QChar::LineSeparator));
    text.replace(QLatin1Char('\r'), QChar(QChar::LineSeparator));
    switch (fragment.textAttributes.textTransform.value_or(TextTransform::None)) {
        case TextTransform::Uppercase:
            return mapCase(text, true);
        case TextTransform::Lowercase:
            return mapCase(text, false);
        case TextTransform::Capitalize: {
            // Every word, not just the first, which is what CSS text-transform: capitalize
            // does and what React Native documents. The rest of each word is left alone
            // rather than lowercased - again CSS's rule, and the difference shows on
            // "iPhone", which stays "IPhone" and must not become "Iphone".
            //
            // Built by appending rather than by assigning through out[i]. QString::
            // operator[] returns a QCharRef in Qt 5, and assigning to one calls
            // QtPrivate::DeprecatedRefClassBehavior::warn - a symbol that exists in the
            // desktop's 5.15 and in no firmware this targets. The host build linked it
            // happily; the cross build did not, which is the whole reason that build runs
            // before anything is believed.
            QString out;
            out.reserve(text.length());
            bool atWordStart = true;
            for (const QChar character : text) {
                if (atWordStart && character.isLetter()) {
                    out.append(character.toUpper());
                    atWordStart = false;
                } else {
                    out.append(character);
                    if (character.isSpace()) {
                        atWordStart = true;
                    }
                }
            }
            return out;
        }
        case TextTransform::None:
        case TextTransform::Unset:
            break;
    }
    return text;
}

}  // namespace

QString toQString(const AttributedString &attributedString) {
    QString text;
    for (const auto &fragment : attributedString.getFragments()) {
        text.append(transformedText(fragment));
    }
    return text;
}

int transformedLengthOf(const AttributedString::Fragment &fragment) {
    return transformedText(fragment).length();
}

Float lineHeightOf(const AttributedString &attributedString) {
    // The first fragment's, because a line box has one height and React Native resolves it
    // from the paragraph. A nested <Text> with a lineHeight of its own does not get to
    // change the leading of the line it happens to sit on.
    const auto &fragments = attributedString.getFragments();
    if (fragments.empty()) {
        return std::numeric_limits<Float>::quiet_NaN();
    }
    return fragments.front().textAttributes.lineHeight;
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
        const int length = transformedText(fragment).length();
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
                  TextAlignment alignment, Float lineHeight) {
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
        // lineHeight, which is the height of the LINE BOX rather than of the glyphs. Qt
        // has no such setting - QTextLine::height() is whatever the font's metrics say -
        // so the box is imposed here, by advancing the pen by the asked-for height and
        // centring the natural line inside it. Centring rather than sitting it on top is
        // Android's behaviour, and it is what makes lineHeight larger than the font look
        // like extra leading split above and below instead of all below.
        //
        // A lineHeight SMALLER than the glyphs is honoured too, and deliberately: the
        // lines then overlap, which is what the app asked for and what every other
        // platform does with it.
        if (isSet(lineHeight) && lineHeight > 0) {
            const qreal slack = lineHeight - line.height();
            line.setPosition(QPointF(x, height + slack / 2));
            height += lineHeight;
        } else {
            line.setPosition(QPointF(x, height));
            height += line.height();
        }
        width = std::max(width, line.naturalTextWidth());
        if (maxLines > 0 && ++lines >= maxLines) {
            break;
        }
    }
    layout.endLayout();

    return QSizeF(width, height);
}

}  // namespace facebook::react::webos
