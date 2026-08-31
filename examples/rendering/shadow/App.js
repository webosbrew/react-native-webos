/**
 * Shadows with KNOWN values, so a measurement can say whether they are right.
 *
 * This exists because "the shadow offset is wrong" was reported from screenshots of a
 * third-party TV app - whose two shadowOffsets are both {width: 0, height: 0}. There was no
 * offset there to get wrong, so there was nothing to check against either. Diffing someone
 * else's app confounds too much at once: a different React Native, a different navigator,
 * desktop Qt and desktop fonts against a television's.
 *
 * So: black ground, white shadows, three boxes whose offsets differ only in one axis each,
 * at coordinates written down here. Grab a frame and the numbers either match or they do
 * not:
 *
 *   cmake --build build-host --target rn-host
 *   npx react-native bundle --platform webos --dev false \
 *       --entry-file examples/rendering/shadow/index.js --bundle-output /tmp/s.js
 *   QT_QPA_PLATFORM=offscreen ./build-host/host/rn-host --bundle /tmp/s.js \
 *       --grab /tmp/s.png --grab-after 2000
 *
 * Measured that way, with shadowRadius 20 spreading about 37px past each edge:
 *
 *   centred   x 163..436 (box 200..400, centre 300 - symmetric)
 *              y 263..536 (box 300..500, centre 400 - symmetric)
 *   +60 across x ends at 996 (box right 900, so 900 + 37 + 60) and nothing moves vertically
 *   +60 down   y ends at 596 (box bottom 500, so 500 + 37 + 60) and nothing moves across
 *
 * The bottom rows are the same question for text, which is drawn by a different path - a
 * second geometry node under the glyphs rather than a rounded-rect material. Black glyphs on
 * black ground with a WHITE shadow, so that every lit pixel is shadow and nothing else:
 * white-on-white proves nothing, because the glyphs dominate whatever the shadow does.
 *
 *   offset 0     y=940  white x 170..450, around a glyph box of 200..421 - symmetric
 *   offset 100   y=1040 white x 270..550, the same span moved by exactly 100
 *
 * That second row is what caught the bug this example was written to look for, and it was
 * not the offset: React Native gives <Text> overflow: hidden, so the item carried Qt's
 * scissor, and the scissor cut the shadow off square at the glyph box. Before the fix both
 * rows ended at 420 - the item's own right edge - so an offset shadow simply disappeared on
 * the side it moved towards. See WebOSTextView::wantsItemClip.
 */
import React from 'react';
import {Text, View} from 'react-native';

const box = (offset, left) => (
  <View
    key={left}
    style={{
      position: 'absolute',
      left,
      top: 300,
      width: 200,
      height: 200,
      backgroundColor: '#202020',
      shadowColor: '#ffffff',
      shadowOpacity: 1,
      shadowRadius: 20,
      shadowOffset: offset,
    }}
  />
);

const label = (text, left) => (
  <Text key={left} style={{position: 'absolute', left, top: 560, color: '#8a8a8a', fontSize: 24}}>
    {text}
  </Text>
);

// Black on black, lit only by the shadow. MMMM because a repeated wide glyph gives a solid
// block whose edges are easy to measure, which "some words" does not.
const shadowedText = (top, offset) => (
  <Text
    key={top}
    style={{
      position: 'absolute',
      left: 200,
      top,
      color: '#000000',
      fontSize: 64,
      textShadowColor: '#ffffff',
      textShadowRadius: 40,
      textShadowOffset: offset,
    }}>
    MMMM
  </Text>
);

export default function App() {
  return (
    <View style={{flex: 1, backgroundColor: '#000000'}}>
      {box({width: 0, height: 0}, 200)}
      {box({width: 60, height: 0}, 700)}
      {box({width: 0, height: 60}, 1200)}
      {label('offset 0, 0', 200)}
      {label('offset 60 across', 700)}
      {label('offset 60 down', 1200)}

      {shadowedText(900, {width: 0, height: 0})}
      {shadowedText(1000, {width: 100, height: 0})}
      {label('text shadow offset 0 / 100 across, white on black', 700)}
    </View>
  );
}
