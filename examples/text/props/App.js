/**
 * Text props with KNOWN values, so a measurement can say whether they work.
 *
 * These were invisible until the prop audit learned to look inside textAttributes: a single
 * "textAttributes: Handled" line stood for twenty-five fields, and four of them were set by
 * apps and read by nothing. Two are answered here.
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

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#000000'}}>
      {wrapped(100, null)}
      {wrapped(500, 100)}

      {transformed(100, 'none', 'hello iPhone world')}
      {transformed(200, 'uppercase', 'hello iPhone world')}
      {transformed(300, 'lowercase', 'hello iPhone world')}
      {transformed(400, 'capitalize', 'hello iPhone world')}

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
