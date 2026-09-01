/**
 * Text props with KNOWN values, so a measurement can say whether they work.
 *
 * These were invisible until the prop audit learned to look inside textAttributes: a single
 * "textAttributes: Handled" line stood for twenty-five fields, and four of them were set by
 * apps and read by nothing. All four are answered here, this file being where each was
 * measured rather than looked at.
 *
 *   QT_QPA_PLATFORM=offscreen ./build-host/host/rn-host --bundle /tmp/t.js \
 *       --grab /tmp/t.png --grab-after 2000
 *
 * lineHeight is the height of the LINE BOX, not of the glyphs, and Qt has no such setting -
 * QTextLine::height() is whatever the font's metrics say. So the box is imposed by hand:
 * the pen advances by the asked-for height and the natural line is centred inside it, which
 * is Android's behaviour and is what makes a larger lineHeight read as leading split above
 * and below rather than all below. Measured at fontSize 40 in a 400-wide box:
 *
 *   no lineHeight   line bands at y 107 and 155 - a pitch of 48, the font's own
 *   lineHeight 100  line bands at y 533 and 633 - a pitch of exactly 100, and the first
 *                   line sits 26 lower than it otherwise would, which is half the slack
 *
 * textTransform is applied to the string BEFORE layout, in the one helper both toQString
 * and formatsFor use. That sharing is not tidiness: formats are character ranges over the
 * string the layout was given, and QString::toUpper() turns U+00DF into "SS", so
 * transforming in one place and measuring in the other would shift every colour and font
 * run after the first fragment whose length changed.
 *
 * "iPhone" is in the sample on purpose. capitalize must leave the rest of each word alone -
 * CSS's rule and React Native's - so it becomes "IPhone" and must never become "Iphone".
 *
 * ellipsizeMode acts only when numberOfLines actually cut the text short, and Clip - the
 * absence of an ellipsis - is what this did before the other three existed. It works by
 * replacing the last line with an elided version of EVERYTHING from where that line began,
 * not just of the characters that fitted on it, which is what makes Head and Middle mean
 * anything. Two things had to be got right and are easy to get wrong:
 *
 *   The format ranges move with it. Middle and Head remove characters from INSIDE the
 *   string, so every run after the cut shifts; clamping lengths is enough for Tail only.
 *   The rich-text rows below are here to catch that - a bold run landing on the wrong word
 *   is what the first version did.
 *
 *   The ellipsis needs a format of its own, or it is drawn in the layout's default pen -
 *   black, since every colour here comes from a range. It was present, positioned and
 *   measured, and invisible, which looks exactly like an ellipsis that was never added.
 *
 * adjustsFontSizeToFit lays the text out again at smaller whole PIXEL sizes until it stops
 * overflowing, and the size comes down for every fragment by the same factor so that runs
 * written at different sizes keep their proportions. Whole pixels because QFont::setPixelSize
 * takes an int, which makes the search a handful of layouts over a range of about forty
 * rather than a bisection over ratios that cannot tell 20.4 from 20.6.
 *
 * What it fits INSIDE is either of the two things text can overflow: the box's height, which
 * only the caller knows - layoutText is given a maximum width and Yoga decides the height
 * from what comes back - or maximumNumberOfLines, which is what makes the prop work in the
 * boxes below whose height nobody fixed. Measured at fontSize 30 in a 280-wide box:
 *
 *   fixed 280x76, off  line bands 29px tall at y 255 and 291, a pitch of 36 - and the box
 *                      ends at y 326, so two of the four lines the string needs are simply
 *                      not in the texture and the string stops at "jumps over"
 *   fixed 280x76, on   three bands 20px tall at y 254, 279 and 304, a pitch of 25, the last
 *                      of them ending at y 323 - inside the box - with all 63 characters
 *                      drawn. 21px is the largest whole size that fits, and the search does
 *                      find the largest: the same string at 22px is three lines of pitch 27,
 *                      which is 81 in a box of 76, and at 21px it is three of pitch 25, 75
 *   numberOfLines 2,   bands 15px tall at y 363 and 382, a pitch of 19, whole string: 16px,
 *   no floor           and the same string at 17px wraps to three lines
 *   numberOfLines 2,   bands 24px tall at y 364 and 393, a pitch of 29 - 24px exactly, which
 *   minimumFontScale   is 0.8 of 30 - and the second line ends in an ellipsis, because at the
 *   0.8                floor the text is still longer than two lines
 *
 * The last pair is also where measuring and painting can be caught disagreeing: those two
 * boxes have no height of their own, so the green border is the height TextMeasure returned
 * and the glyphs inside it are what WebOSTextView painted. The border hugs two lines of the
 * shrunk text in both, which it only can if both halves ran the same search and reached the
 * same size.
 *
 * The last row is a literal newline, which used to run together on one line: QTextLayout
 * breaks on WIDTH and takes U+000A as just another character. It is turned into U+2028 LINE
 * SEPARATOR, the character Qt's text engine does take as a mandatory break inside one
 * layout - which keeps this to one layout, and so keeps the format ranges over one string.
 * The green box around it is drawn by the layout rather than given a height, so if the
 * measurement ever stops agreeing with the paint the box will be one line tall around two
 * lines of text.
 */
import React from 'react';
import {Text, View} from 'react-native';

const wrapped = (top, lineHeight) => (
  <Text
    key={top}
    style={{
      position: 'absolute',
      left: 100,
      top,
      width: 400,
      color: '#ffffff',
      fontSize: 40,
      ...(lineHeight ? {lineHeight} : null),
    }}>
    one two three four five six seven eight
  </Text>
);

const transformed = (top, textTransform, text) => (
  <Text
    key={top}
    style={{
      position: 'absolute',
      left: 700,
      top,
      color: '#ffffff',
      fontSize: 40,
      textTransform,
    }}>
    {text}
  </Text>
);

const S = 'the quick brown fox jumps over the lazy dog and keeps on running';

const elided = (top, mode) => (
  <View
    key={top}
    style={{position: 'absolute', left: 100, top, width: 600, borderWidth: 1,
            borderColor: '#41cd52'}}>
    <Text numberOfLines={1} ellipsizeMode={mode} style={{color: '#ffffff', fontSize: 30}}>
      {S}
    </Text>
  </View>
);

// The same four again, over a string carrying several colours and a font a third larger
// than the paragraph's. The larger run is deliberate: eliding measures with the layout's
// base font, so a last line with a bigger font in it is measured short, and without the
// retry the ellipsis lands on a line the limit throws away.
const elidedRich = (top, mode) => (
  <View
    key={top}
    style={{position: 'absolute', left: 100, top, width: 600, borderWidth: 1,
            borderColor: '#41cd52'}}>
    <Text numberOfLines={1} ellipsizeMode={mode} style={{color: '#ffffff', fontSize: 30}}>
      plain then <Text style={{color: '#ff7f27'}}>orange</Text> then{' '}
      <Text style={{fontWeight: 'bold'}}>bold</Text> then{' '}
      <Text style={{color: '#41cd52', fontSize: 40}}>bigger green</Text> then plain again
    </Text>
  </View>
);

// adjustsFontSizeToFit, in two pairs, because the prop is only ever interesting next to a
// control that has it off.
//
// The first pair is a box with a FIXED height. That is the case Yoga answers by itself -
// with both dimensions exact it never calls the measure function at all - so the shrinking
// happens in WebOSTextView, against the item's own height, and nowhere else. The control
// overflows it: the glyphs are painted into a texture the size of the item, so the lines
// that do not fit are not drawn at all - the third of the four it needs begins below the
// bottom edge - and the string stops mid-sentence with nothing to say that it did.
//
// The border is a marker for where the box is, not a frame the text is inset by: this
// renderer lays text out in the item's whole rect and knows nothing of borders or padding.
const fitted = (left, adjusts) => (
  <Text
    key={left}
    numberOfLines={0}
    adjustsFontSizeToFit={adjusts}
    style={{
      position: 'absolute',
      left,
      top: 250,
      width: 280,
      height: 76,
      borderWidth: 1,
      borderColor: '#41cd52',
      color: '#ffffff',
      fontSize: 30,
    }}>
    {S}
  </Text>
);

// The second pair is the FLOOR. Neither box has a height - they are two lines tall because
// numberOfLines says two - so what the text has to fit inside is the line LIMIT, which is
// how this prop is almost always written and the only thing left to fit to when nobody
// constrained a height.
//
// Without a floor the text shrinks until all of it fits on those two lines. With
// minimumFontScale 0.8 it may not go below 24px, cannot fit at 24px, and stops there - and
// then the text is still being cut by numberOfLines, so the ellipsis appears exactly as it
// would have if nothing had shrunk at all. That is the whole interaction between this prop
// and ellipsizeMode: shrink first, mark what is left over second.
const floored = (left, minimumFontScale) => (
  <Text
    key={left}
    numberOfLines={2}
    adjustsFontSizeToFit
    minimumFontScale={minimumFontScale}
    style={{
      position: 'absolute',
      left,
      top: 360,
      width: 280,
      borderWidth: 1,
      borderColor: '#41cd52',
      color: '#ffffff',
      fontSize: 30,
    }}>
    {S}
  </Text>
);

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#000000'}}>
      {wrapped(100, null)}
      {wrapped(500, 100)}

      {transformed(100, 'none', 'hello iPhone world')}
      {transformed(200, 'uppercase', 'hello iPhone world')}
      {transformed(300, 'lowercase', 'hello iPhone world')}
      {transformed(400, 'capitalize', 'hello iPhone world')}

      {fitted(100, false)}
      {fitted(400, true)}

      {floored(100, undefined)}
      {floored(400, 0.8)}

      {elided(700, 'clip')}
      {elided(780, 'tail')}
      {elided(860, 'middle')}
      {elided(940, 'head')}
      {elidedRich(1010, 'tail')}

      {/* Not absolutely positioned in height: the View wraps whatever the text measured
          to, so the border is the measurement made visible. Two lines of text in a box one
          line tall would mean TextMeasure and WebOSTextView had stopped agreeing. */}
      <View style={{position: 'absolute', left: 700, top: 560, borderWidth: 2,
                    borderColor: '#41cd52', alignSelf: 'flex-start'}}>
        <Text style={{color: '#8a8a8a', fontSize: 28}}>
          {'a newline\nbreaks here now'}
        </Text>
      </View>
    </View>
  );
}
