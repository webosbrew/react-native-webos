#include "TextSupport.h"

#include "FontRegistry.h"
#include "WebOSDefaults.h"

#include <QtGui/QFontMetrics>

#include <react/renderer/graphics/ColorComponents.h>

#include <algorithm>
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

FontFit fontFitFor(const ParagraphAttributes &paragraphAttributes, qreal maximumHeight) {
    FontFit fit;
    fit.enabled = paragraphAttributes.adjustsFontSizeToFit;
    fit.minimumFontSize = paragraphAttributes.minimumFontSize;
    fit.maximumFontSize = paragraphAttributes.maximumFontSize;
    fit.minimumFontScale = paragraphAttributes.minimumFontScale;
    // Straight through, NaN and all: the bounds are resolved against the paragraph's own
    // font size, which is a thing only layoutText knows, since it is the layout's base font.
    fit.maximumHeight = maximumHeight;
    return fit;
}

QFont fontFor(const TextAttributes &textAttributes, float defaultPixelSize) {
    QFont font;
    if (!textAttributes.fontFamily.empty()) {
        // Not the app's string verbatim: it goes through the registration table first, so
        // that a font the app SHIPS is found under either of the two names React Native
        // apps use for one - the family inside the file, which is what iOS matches, and the
        // filename stem, which is what Android matches. fonts::familyStackFor also appends
        // the default stack behind whatever the app asked for, which is what makes a
        // fontFamily nobody has fall back to the same face as unstyled text rather than to
        // fontconfig's own idea. See platform/FontRegistry.h.
        font.setFamily(fonts::familyStackFor(QString::fromStdString(textAttributes.fontFamily)));
    } else {
        // Unstyled text gets a family too, rather than whatever fontconfig happens to
        // prefer - which on a television is Miso, a condensed clock face 24% narrower than
        // the one LG's own UI reads in. defaults::kFontFamily says which face, why, and why
        // it is a comma-separated stack in a single setFamily call rather than the
        // setFamilies this cannot use.
        font.setFamily(defaults::kFontFamily);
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
        // 100 is 1, NOT QFont::Thin, and that one substitution is a real bug fixed rather
        // than a rounding. `fontWeight: 100` came out HEAVIER than 200 or 300 - measured on
        // the television (uh6100, webOS 3.4.0, Qt 5.4.1), on the set's own default family
        // and on Museo alike, as ink integrals over the same string:
        //
        //     100  614,880     the heaviest of the three, and asked to be the lightest
        //     200  301,361
        //     300  452,880
        //
        // The MECHANISM is not established, and it is worth saying so rather than leaving a
        // plausible story here. "QFont::Thin is 0 and Qt reads a zero weight as unset" was
        // the first explanation and the Qt sources do not support it: in 5.6.2's
        // qfontdatabase.cpp, load() normalises a zero STRETCH to 100 and leaves weight
        // alone, match() copies the request's weight straight through, and bestStyle()
        // scores on a plain absolute difference - under which 0 should select the lightest
        // face, which is exactly what it does on this desktop's Qt 5.15. The sets run 5.4.1
        // and 5.12, and no source for either is on this machine.
        //
        // So this is a reproduced symptom with an unidentified cause. It may not be present
        // on the 5.12 firmwares at all. The guard is cheap and cannot hurt a Qt that was
        // already right - verified on the desktop, where 1 and 0 select the same face - but
        // anyone revisiting this should re-measure on a panel rather than trust a mechanism.
        //
        // 1 is the lightest weight Qt will actually carry: it is a weight rather than a
        // silence, and it is still well under ExtraLight's 12, so the ladder stays ordered.
        // Hence int rather than QFont::Weight here - the value wanted has no enumerator, and
        // QFont::setWeight takes the int in Qt 5 anyway.
        static const struct {
            int css;
            int qt;
        } kWeights[] = {{100, 1},                {200, QFont::ExtraLight}, {300, QFont::Light},
                        {400, QFont::Normal},    {500, QFont::Medium},     {600, QFont::DemiBold},
                        {700, QFont::Bold},      {800, QFont::ExtraBold},  {900, QFont::Black}};
        int weight = QFont::Normal;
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

namespace {

// Qt's spelling of React Native's four modes. Clip has no Qt equivalent because it is the
// absence of eliding - the text simply stops.
Qt::TextElideMode elideModeFor(EllipsizeMode mode) {
    switch (mode) {
        case EllipsizeMode::Head: return Qt::ElideLeft;
        case EllipsizeMode::Middle: return Qt::ElideMiddle;
        case EllipsizeMode::Tail: return Qt::ElideRight;
        case EllipsizeMode::Clip: break;
    }
    return Qt::ElideNone;
}

// One pass of the line loop. Returns the size, and reports through `overflowedAt` where the
// last line began when the line limit cut the text short - which is what the elide pass
// needs to know and cannot find out any other way.
//
// `maximumWidth` and `alignmentWidth` are two different jobs that used to be one number:
// the first is the budget a line may fill before it breaks, the second is the width a
// finished line is aligned WITHIN. They are the same for a paragraph, and they are not the
// same for a caller that suppresses wrapping by laying out in an enormous box - see
// layoutText, which is where the two are resolved.
QSizeF layoutLines(QTextLayout &layout, qreal maximumWidth, qreal alignmentWidth, int maxLines,
                   TextAlignment alignment, Float lineHeight, int *overflowedAt) {
    if (overflowedAt != nullptr) {
        *overflowedAt = -1;
    }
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
        //
        // Aligned within alignmentWidth and NEVER within maximumWidth. This used to read
        // the line-breaking budget, which is the same number for a paragraph and is ten
        // million pixels for a single-line <TextInput>, whose whole text was then drawn
        // that far to the right of a field that looked simply empty.
        qreal x = 0;
        if (std::isfinite(alignmentWidth)) {
            const qreal slack = std::max(qreal(0), alignmentWidth - line.naturalTextWidth());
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
            if (overflowedAt != nullptr &&
                line.textStart() + line.textLength() < layout.text().length()) {
                *overflowedAt = line.textStart();
            }
            break;
        }
    }
    layout.endLayout();

    return QSizeF(width, height);
}

// Move the format ranges from the string that was elided onto the one that replaced it.
//
// Clamping their lengths is enough for Tail, where everything past the cut is simply gone.
// It is WRONG for Middle and Head, which remove characters from inside the string: every
// range after the cut then describes characters that have shifted, and the visible result is
// a bold run landing on the wrong word - which is exactly what the first version of this
// did.
//
// The mapping is recovered from the two strings rather than from the elide mode, because Qt
// decides how much to keep and only Qt knows: whatever survived is a common PREFIX and a
// common SUFFIX with the ellipsis between them. Measuring those two gives the shift, and it
// is the same arithmetic for all three modes - Tail is just the case where the suffix is
// empty.
QList<QTextLayout::FormatRange> remapFormats(const QList<QTextLayout::FormatRange> &formats,
                                             const QString &oldText, const QString &newText,
                                             int tailStart, const QString &tail,
                                             const QString &elided) {
    int prefix = 0;
    while (prefix < tail.length() && prefix < elided.length() &&
           tail.at(prefix) == elided.at(prefix)) {
        ++prefix;
    }
    int suffix = 0;
    while (suffix < tail.length() - prefix && suffix < elided.length() - prefix &&
           tail.at(tail.length() - 1 - suffix) == elided.at(elided.length() - 1 - suffix)) {
        ++suffix;
    }
    // Kept, in coordinates of the OLD string: [0, keptUpTo) and [keptFrom, oldText.length()).
    const int keptUpTo = tailStart + prefix;
    const int keptFrom = oldText.length() - suffix;
    const int shift = newText.length() - oldText.length();  // negative

    QList<QTextLayout::FormatRange> out;
    out.reserve(formats.size());
    // Not named `emit`: Qt defines that as a macro, and a lambda by that name does not
    // survive the preprocessor.
    auto keep = [&out](QTextLayout::FormatRange range, int start, int end) {
        if (end <= start) {
            return;
        }
        range.start = start;
        range.length = end - start;
        out.append(range);
    };
    // Where the ellipsis sits in the NEW string. It has to end up inside somebody's format
    // range or it is drawn in the layout's default pen - and every colour this renderer
    // draws comes from a range, so the default pen is the painter's, which is black. The
    // symptom is an ellipsis that is present, correctly positioned, measured, and invisible
    // on a dark app. It cost a screenshot to notice, since a GAP between two words looks
    // exactly like an ellipsis that was never added.
    const int ellipsisStart = keptUpTo;
    const int ellipsisEnd = keptUpTo + (elided.length() - prefix - suffix);

    for (const QTextLayout::FormatRange &range : formats) {
        const int from = range.start;
        const int to = range.start + range.length;
        // The part before the cut keeps its offsets; the part after it moves by however
        // many characters went. A range that SPANS the cut takes the ellipsis with it -
        // which is also the right answer for what it should look like, since the ellipsis
        // stands in for the characters that range described.
        const int prefixEnd = (from < keptUpTo && to > keptUpTo) ? ellipsisEnd
                                                                 : std::min(to, keptUpTo);
        keep(range, std::min(from, keptUpTo), prefixEnd);
        keep(range, std::max(from, keptFrom) + shift, std::max(to, keptFrom) + shift);
    }

    // Head elides from the START, so there may be no range before the cut to carry the
    // ellipsis. Give it to the run that follows instead.
    const bool covered = std::any_of(out.cbegin(), out.cend(),
                                     [&](const QTextLayout::FormatRange &range) {
                                         return range.start <= ellipsisStart &&
                                                range.start + range.length >= ellipsisEnd;
                                     });
    if (!covered) {
        for (QTextLayout::FormatRange &range : out) {
            if (range.start == ellipsisEnd) {
                range.length += ellipsisEnd - ellipsisStart;
                range.start = ellipsisStart;
                break;
            }
        }
    }
    return out;
}

// A copy of `font` at `scale`.
//
// The pixel size is the one to scale: every font here comes from fontFor, which sets a pixel
// size because React Native's sizes are device-independent pixels and a television renders
// them 1:1. The point-size branch is for a font that arrived some other way - leaving such a
// font alone would break the one thing this must not break, which is that EVERY fragment
// comes down together, and a paragraph where one run kept its size is worse than one that
// never shrank.
//
// Rounding to a whole pixel is QFont::setPixelSize's doing rather than a choice - it takes
// an int - and it is why the search below always scales from the ORIGINAL fonts rather than
// from the last pass it laid out. Seven passes of round() would walk a 40 and a 30 out of
// proportion with each other, and keeping that RATIO is the entire reason this scales the
// format ranges instead of one font.
//
// letterSpacing is deliberately left alone even though QFont::AbsoluteSpacing is measured in
// the same pixels. That is iOS's behaviour: scaleFontSizeWithRatio: touches the font
// attribute and nothing else - see node_modules/react-native/Libraries/Text/Text/
// NSTextStorage+FontScaling.m line 108 - and an app that asked for 2px between letters asked
// for 2px.
QFont scaledFont(const QFont &font, qreal scale) {
    QFont out = font;
    if (font.pixelSize() > 0) {
        out.setPixelSize(std::max(1, static_cast<int>(std::round(font.pixelSize() * scale))));
    } else if (font.pointSizeF() > 0) {
        out.setPointSizeF(std::max(qreal(1), font.pointSizeF() * scale));
    }
    return out;
}

// Put the whole layout at `scale` of the fonts it started with - its base font and every one
// of its format ranges.
//
// The ranges are read back off the LAYOUT rather than rebuilt from the AttributedString,
// which this function never sees. Both callers run applyFormats before layoutText, so the
// per-fragment fonts are already here as QTextCharFormats, and a QTextCharFormat carries a
// whole QFont; the elide pass three functions down already reads and rewrites the same list
// for its own reasons. That is what keeps this out of the measure/paint plumbing entirely.
void applyFontScale(QTextLayout &layout, const QFont &baseFont,
                    const QList<QTextLayout::FormatRange> &baseFormats, qreal scale) {
    layout.setFont(scaledFont(baseFont, scale));
    QList<QTextLayout::FormatRange> scaled = baseFormats;
    for (int i = 0; i < scaled.size(); ++i) {
        scaled[i].format.setFont(scaledFont(scaled[i].format.font(), scale));
    }
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    layout.setAdditionalFormats(scaled);
    QT_WARNING_POP
}

// adjustsFontSizeToFit: the largest whole pixel size, at or below the one the app asked for,
// at which the text stops overflowing its box. Re-lays the layout at that size and returns
// the size it then occupies; `overflowedAt` is updated for the elide pass that follows.
//
// SHRINKING ONLY, never growing, even though maximumFontSize sounds like an invitation.
// That is iOS's rule and it is the one to follow: RCTTextShadowView passes the paragraph's
// OWN font size as the maximum (RCTTextShadowView.mm line 239), so the prop can never make
// text bigger than the app asked for. Android's autosize does grow to its max, and following
// it would mean every app that sets adjustsFontSizeToFit gets larger text than it wrote,
// which is not a thing to do to an app on the strength of a prop name. maximumFontSize is
// therefore a CAP on where the search starts, and it only bites when it is below the
// paragraph's own size.
//
// WHAT COUNTS AS FITTING is both of the things text can overflow: the box's height, when the
// caller had one, and the line LIMIT, whose being exceeded is reported by layoutLines. The
// second is what makes `numberOfLines={1} adjustsFontSizeToFit` - the way this prop is
// almost always written - work in a box whose height nobody constrained.
//
// AND ELIDING IS WHAT HAPPENS AFTERWARDS. The two do not fight: this pass tries to remove
// the overflow and stops at the floor, and if the floor was not enough the text is still
// being cut by maximumNumberOfLines, so layoutText's elide pass marks it exactly as it would
// have without this. Shrinking first and eliding second is also the order iOS and Android
// both use, and the alternative - eliding first - would hand this pass a string that always
// fits and so always looks like it needs no shrinking.
//
// lineHeight is NOT scaled with the fonts. iOS scales the font attribute and leaves the
// paragraph style's line height where the app put it, and a line box the app gave an exact
// height to is not a thing to quietly renegotiate. Shrinking still helps such a paragraph,
// because fewer lines are needed once the glyphs are narrower.
QSizeF fitFontToBox(QTextLayout &layout, qreal maximumWidth, qreal alignmentWidth,
                    int maxLines, TextAlignment alignment, Float lineHeight,
                    const FontFit &fit, QSizeF size, int *overflowedAt) {
    const QFont baseFont = layout.font();
    // Taken once, before anything is scaled, and every candidate is derived from THESE. See
    // scaledFont for why: a search that scaled the last pass's fonts would round seven times.
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    const QList<QTextLayout::FormatRange> baseFormats = layout.additionalFormats();
    QT_WARNING_POP
    const qreal basePixels =
            baseFont.pixelSize() > 0 ? qreal(baseFont.pixelSize()) : baseFont.pointSizeF();
    if (basePixels <= 0) {
        return size;
    }

    // Half a pixel of slack on the height, because the height the box was given is a MEASURED
    // height that went through std::ceil in TextMeasure and then Yoga's pixel grid. Without
    // it, a paragraph that was measured with this pass and is now being painted with it can
    // find itself one hundredth of a pixel over its own measurement and shrink a step further
    // than the measurement it was laid out from - and text painted smaller than it was
    // measured is precisely the disagreement this file exists to prevent. Half a pixel is
    // safe because the smallest overflow that can matter is a whole line.
    const qreal kHeightSlack = 0.5;
    auto fitsNow = [&](const QSizeF &laid, int overflowed) {
        if (overflowed >= 0) {
            return false;  // maximumNumberOfLines threw text away
        }
        if (std::isfinite(fit.maximumHeight) && laid.height() > fit.maximumHeight + kHeightSlack) {
            return false;
        }
        // Width is normally impossible to overflow - the wrap mode breaks anywhere - but a
        // single glyph wider than the box is the case that gets through, and it is the only
        // thing left to fit to when a caller has neither a height nor a line limit.
        if (std::isfinite(maximumWidth) && laid.width() > maximumWidth + kHeightSlack) {
            return false;
        }
        return true;
    };

    // The ceiling: the paragraph's own size, capped by maximumFontSize if that is lower.
    qreal highest = basePixels;
    if (isSet(fit.maximumFontSize) && fit.maximumFontSize > 0) {
        highest = std::min(highest, qreal(fit.maximumFontSize));
    }
    // The floor: the LARGEST of the floors that were asked for, since each is a promise not
    // to go below it. minimumFontScale is relative to the paragraph's own size - which is
    // what makes it scale-preserving, since one factor applies to every fragment - and
    // minimumFontSize is absolute pixels.
    qreal lowest = 0;
    if (isSet(fit.minimumFontScale)) {
        const qreal scale = std::min(qreal(1), std::max(qreal(0.01), qreal(fit.minimumFontScale)));
        lowest = std::max(lowest, scale * basePixels);
    }
    if (isSet(fit.minimumFontSize) && fit.minimumFontSize > 0) {
        lowest = std::max(lowest, qreal(fit.minimumFontSize));
    }
    if (lowest <= 0) {
        // Nothing asked for a floor. 4 pixels is iOS's own hard minimum for exactly this
        // case - MAX(_minimumFontScale * pointSize, 4.0), RCTTextShadowView.mm line 236 - and
        // a floor of none would let a long enough string shrink to an unreadable smear rather
        // than admit it does not fit.
        lowest = std::min(qreal(4), basePixels);
    }
    lowest = std::max(qreal(1), std::min(lowest, highest));

    const int baseSize = static_cast<int>(std::round(basePixels));
    // The epsilon keeps a floor that lands exactly on a whole pixel - 0.8 of 30 is 24 - from
    // being pushed a pixel up by the rounding rather than by the app.
    const int floorSize = static_cast<int>(std::ceil(lowest - 0.001));
    const int ceilingSize = static_cast<int>(std::floor(highest + 0.001));
    if (ceilingSize >= baseSize && fitsNow(size, *overflowedAt)) {
        return size;  // it already fits at the size the app wrote, which is the usual answer
    }
    if (floorSize > ceilingSize || floorSize >= baseSize) {
        return size;  // the floor is the asked-for size: there is nothing to give
    }

    // A binary search over WHOLE pixel sizes, which is the whole of the space: QFont rounds
    // to one anyway, so a search over ratios - iOS's shape, halving 1/128..128 until the
    // ratio stops moving - would spend passes distinguishing sizes that are the same font.
    // A 40-down-to-4 range is six layouts and a seventh to put the winner back.
    //
    // It assumes fitting is monotonic in the size, which is not a theorem - a narrower glyph
    // can change where a word wraps - but is true of every real paragraph, and is the same
    // assumption iOS's search makes.
    int best = floorSize;  // if nothing fits, the floor is the answer and eliding takes over
    int applied = baseSize;
    int low = floorSize;
    int high = ceilingSize;
    while (low <= high) {
        const int candidate = low + (high - low) / 2;
        applyFontScale(layout, baseFont, baseFormats, candidate / basePixels);
        size = layoutLines(layout, maximumWidth, alignmentWidth, maxLines, alignment,
                           lineHeight, overflowedAt);
        applied = candidate;
        if (fitsNow(size, *overflowedAt)) {
            best = candidate;
            low = candidate + 1;
        } else {
            high = candidate - 1;
        }
    }
    if (applied != best) {
        applyFontScale(layout, baseFont, baseFormats, best / basePixels);
        size = layoutLines(layout, maximumWidth, alignmentWidth, maxLines, alignment,
                           lineHeight, overflowedAt);
    }
    return size;
}

}  // namespace

QSizeF layoutText(QTextLayout &layout, qreal maximumWidth, int maxLines,
                  TextAlignment alignment, Float lineHeight, EllipsizeMode ellipsizeMode,
                  const FontFit &fit, qreal alignmentWidth) {
    QTextOption option = layout.textOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);

    // The width to align WITHIN, which is the width to break lines at unless the caller
    // said otherwise. Resolved once, here, so that every pass below - the first layout,
    // the shrink-to-fit search and each elide retry - aligns against the same number.
    const qreal alignWidth = std::isfinite(alignmentWidth) ? alignmentWidth : maximumWidth;

    int overflowedAt = -1;
    QSizeF size = layoutLines(layout, maximumWidth, alignWidth, maxLines, alignment, lineHeight,
                              &overflowedAt);

    // adjustsFontSizeToFit, before eliding rather than after it: eliding makes any string
    // fit, so a pass that ran second would be handed text that never needs shrinking. What
    // is left over once this has shrunk as far as its floor allows is what the elide pass
    // then marks.
    if (fit.enabled) {
        size = fitFontToBox(layout, maximumWidth, alignWidth, maxLines, alignment, lineHeight,
                            fit, size, &overflowedAt);
    }

    const Qt::TextElideMode elide = elideModeFor(ellipsizeMode);
    if (elide == Qt::ElideNone || !std::isfinite(maximumWidth)) {
        // Clip, which is what this did before the other three existed: the text stops where
        // the line limit says and nothing marks that it was cut. maxLines of 0 is unlimited
        // and never overflows, so it leaves here too.
        return size;
    }

    // Eliding measures with the layout's BASE font, and a last line whose fragments use
    // several fonts is therefore measured against the first one's - so the elided string can
    // still be too wide, the re-layout wraps it, and the ellipsis lands on a line the limit
    // then throws away. The visible result is truncated text with NO ellipsis at all, which
    // is worse than not having implemented this.
    //
    // So it retries, and each retry asks for a narrower string. Narrowing the BUDGET rather
    // than trusting the same measurement twice is the point: elidedText hands back a string
    // it believes fits in the width given, so asking it again with the same width returns
    // the same string, and a loop built on "shorten until it fits" never shortens anything.
    // The budget drops by an ellipsis' width per attempt, which converges quickly for the
    // only case that needs it - a last line carrying a font larger than the paragraph's.
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    // width(), not horizontalAdvance(): the latter arrived in Qt 5.11 and the oldest
    // televisions here run 5.4.1.
    const qreal step = std::max(qreal(1), QFontMetricsF(layout.font())
                                                  .width(QStringLiteral("\u2026")));
    QT_WARNING_POP
    qreal budget = maximumWidth;
    for (int attempt = 0; overflowedAt >= 0 && attempt < 8; ++attempt, budget -= step) {
        if (budget <= 0) {
            break;
        }
        const QString text = layout.text();
        // Everything from where the last line began, not just what fitted on it. That is
        // the difference between "abcd..." and an ellipsis pretending the rest of the
        // string does not exist, and it is what makes Middle and Head mean anything.
        const QString tail = text.mid(overflowedAt);
        const QString elided = QFontMetricsF(layout.font()).elidedText(tail, elide, budget);
        if (elided.length() >= tail.length()) {
            // No progress at this width. Not a reason to stop - the next attempt asks for
            // less - but there is nothing to apply or re-lay this time round.
            continue;
        }
        const QString replacement = text.left(overflowedAt) + elided;

        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        const QList<QTextLayout::FormatRange> formats = layout.additionalFormats();
        QT_WARNING_POP
        layout.setText(replacement);
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        layout.setAdditionalFormats(remapFormats(formats, text, replacement, overflowedAt,
                                                 tail, elided));
        QT_WARNING_POP

        size = layoutLines(layout, maximumWidth, alignWidth, maxLines, alignment, lineHeight,
                           &overflowedAt);
    }
    return size;
}

}  // namespace facebook::react::webos
