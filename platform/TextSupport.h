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
#include <react/renderer/attributedstring/primitives.h>

namespace facebook::react::webos {

// Default when a fragment names no size. React Native's own default for <Text>.
inline constexpr float kDefaultFontSize = 14.0f;

QString toQString(const AttributedString &attributedString);

// The font one fragment asks for. fontFamily is passed to Qt's matcher, which falls back
// to the system font when the TV has nothing by that name - the usual case, since a TV
// ships few fonts and a React Native app names iOS or Android ones.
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
// `alignment` moves each line within `maximumWidth` and does not change the size that
// comes back - which is what lets measuring pass Natural and painting pass the real
// alignment without the two disagreeing about how big the text is.
// `lineHeight` is the height of the LINE BOX, React Native's meaning, not the glyphs'. NaN
// leaves Qt's own metrics in charge. It DOES change the size that comes back, so measuring
// and painting must be given the same value - see lineHeightOf.
// `ellipsizeMode` acts only when `maxLines` actually cut the text short. Clip is the
// absence of eliding - the text simply stops - and is what this did before the others
// existed. It changes the string the layout holds, so it must reach measuring and painting
// alike, like lineHeight and unlike alignment.
QSizeF layoutText(QTextLayout &layout, qreal maximumWidth, int maxLines,
                  TextAlignment alignment = TextAlignment::Natural,
                  Float lineHeight = std::numeric_limits<Float>::quiet_NaN(),
                  EllipsizeMode ellipsizeMode = EllipsizeMode::Clip);

// One fragment's length in the string toQString built - which is its transformed length,
// since textTransform can change it. Anything computing offsets into that string must use
// this rather than the raw fragment.
int transformedLengthOf(const AttributedString::Fragment &fragment);

// The lineHeight a string asks for, or NaN. Taken from the first fragment, because a line
// box has one height whatever the nested <Text> runs on it say.
Float lineHeightOf(const AttributedString &attributedString);

}  // namespace facebook::react::webos
