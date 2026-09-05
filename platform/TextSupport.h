/*
 * Turning React Native's text model into Qt's.
 *
 * An AttributedString is a run of fragments, each with its own TextAttributes. Qt's
 * QTextLayout takes one string plus formats over character ranges, so this is the
 * translation between them - used by both halves of text support, measurement
 * (TextLayoutManager.cpp) and drawing (WebOSTextView.cpp), which must agree exactly or
 * text is laid out to one size and painted at another.
 */
#pragma once

#include <QtGui/QFont>
#include <QtGui/QTextLayout>
#include <QtCore/QString>

#include <limits>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/attributedstring/primitives.h>

namespace facebook::react::webos {

// Default when a fragment names no size. React Native's own default for <Text>.
inline constexpr float kDefaultFontSize = 14.0f;

QString toQString(const AttributedString &attributedString);

// The font one fragment asks for. fontFamily is resolved against the fonts the app ships
// (platform/FontRegistry.h) and then handed to Qt's matcher with the default stack behind
// it, so a name nobody has falls back to the same face unstyled text gets rather than to
// whatever fontconfig prefers.
// `defaultPixelSize` is what a fragment with no fontSize of its own gets. It is a
// parameter rather than a constant because a control and a paragraph want different
// answers - Sandstone sets an input's text at 1.25rem where React Native's cross-platform
// default is 14 - and because the size Yoga is told and the glyphs drawn must come from
// one number. See WebOSDefaults.h.
QFont fontFor(const TextAttributes &textAttributes,
              float defaultPixelSize = kDefaultFontSize);

// Per-fragment formats, as character ranges over the string toQString built.
QVector<QTextLayout::FormatRange> formatsFor(const AttributedString &attributedString);

// Give a layout the formats formatsFor() produced.
//
// Worth a function of its own only because of which Qt call it makes. setFormats() is the
// modern spelling and arrived in Qt 5.6 - and that one symbol was two firmware generations
// of reach, since webOS 3.4.0 and 3.9.2 ship Qt 5.4.1. setAdditionalFormats does the same
// job, differs only in taking a QList, is deprecated rather than gone in the 5.15 headers
// this compiles against, and is exported by every webOS release from Qt 5.0.0 up.
void applyFormats(QTextLayout &layout, const AttributedString &attributedString);

// Lays the string out into `layout` and returns the size it occupies. Shared so that
// measuring and painting cannot disagree; maxLines of 0 means unlimited.
//
// `alignment` moves each line within `alignmentWidth` and does not change the size that
// comes back - which is what lets measuring pass Natural and painting pass the real
// alignment without the two disagreeing about how big the text is.
// `alignmentWidth` is the width a finished line is aligned WITHIN, where `maximumWidth` is
// the budget a line may fill before it breaks. They are the same number for a paragraph,
// which is why the default is NaN meaning "use maximumWidth", and they are emphatically not
// the same for a caller that suppresses wrapping by laying out in an enormous box: a
// single-line <TextInput> breaks lines at ten million pixels and aligns inside its own
// field. Passing the sentinel to both is the bug this parameter exists to make
// unrepresentable - textAlign: 'right' drew every glyph ten million pixels to the right of
// a field that then looked simply empty.
// `lineHeight` is the height of the LINE BOX, React Native's meaning, not the glyphs'. NaN
// leaves Qt's own metrics in charge. It DOES change the size that comes back, so measuring
// and painting must be given the same value - see lineHeightOf.
// `ellipsizeMode` acts only when `maxLines` actually cut the text short. Clip is the
// absence of eliding - the text simply stops - and is what this did before the others
// existed. It changes the string the layout holds, so it must reach measuring and painting
// alike, like lineHeight and unlike alignment.
// `fit` is adjustsFontSizeToFit and its bounds. It runs BEFORE eliding - it tries to remove
// the overflow, and eliding is what marks the overflow that is left once it has run out of
// room - and it changes the size that comes back, so it too must reach both halves.
// What a shrink-to-fit pass may do, in one place, because the four props it is built from
// only mean anything together: adjustsFontSizeToFit is the switch and the other three are
// bounds on how far it may go. minimumFontScale is RELATIVE to the paragraph's own size and
// runs 0.01-1.0; minimumFontSize and maximumFontSize are ABSOLUTE pixels. All three are NaN
// when unset - not zero, which would be a floor of nothing and a ceiling of nothing.
//
// `maximumHeight` is the one number React Native does not put in ParagraphAttributes and the
// one this cannot be done without. layoutText is given a maximum WIDTH and Yoga decides the
// height from whatever comes back, so the height of the box the text has to fit INTO can
// only arrive from the caller: the item's own height when painting, the layout constraint
// when measuring.
//
// Not every caller has one, and a non-finite value says so rather than standing in for a
// height. That case is not a failure and not a reason to refuse to shrink, because the line
// LIMIT is the other thing text can overflow and `numberOfLines={1} adjustsFontSizeToFit` is
// this prop's commonest use by a distance: with no height, the pass shrinks until
// maximumNumberOfLines stops cutting the text off. With neither a height nor a line limit
// there is genuinely nothing to fit to, and then nothing is overflowing either, so the pass
// finds the text already fits and changes nothing.
struct FontFit {
    bool enabled = false;
    Float minimumFontSize = std::numeric_limits<Float>::quiet_NaN();
    Float maximumFontSize = std::numeric_limits<Float>::quiet_NaN();
    Float minimumFontScale = std::numeric_limits<Float>::quiet_NaN();
    qreal maximumHeight = std::numeric_limits<qreal>::infinity();
};

// The four props plus the height only the caller knows. A function rather than four field
// assignments at each call site, for the same reason lineHeightOf is one: measuring and
// painting must resolve this identically or they disagree about how big the text is.
FontFit fontFitFor(const ParagraphAttributes &paragraphAttributes, qreal maximumHeight);

QSizeF layoutText(QTextLayout &layout, qreal maximumWidth, int maxLines,
                  TextAlignment alignment = TextAlignment::Natural,
                  Float lineHeight = std::numeric_limits<Float>::quiet_NaN(),
                  EllipsizeMode ellipsizeMode = EllipsizeMode::Clip,
                  const FontFit &fit = FontFit(),
                  qreal alignmentWidth = std::numeric_limits<qreal>::quiet_NaN());

// One fragment's length in the string toQString built - which is its transformed length,
// since textTransform can change it. Anything computing offsets into that string must use
// this rather than the raw fragment.
int transformedLengthOf(const AttributedString::Fragment &fragment);

// The lineHeight a string asks for, or NaN. Taken from the first fragment, because a line
// box has one height whatever the nested <Text> runs on it say.
Float lineHeightOf(const AttributedString &attributedString);

}  // namespace facebook::react::webos
