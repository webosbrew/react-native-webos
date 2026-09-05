/**
 * That a font an app ships is the font its text is drawn in.
 *
 * WHY THIS IS MEASURED AND NOT LOOKED AT. The defect this suite exists for rendered every
 * react-native-vector-icons glyph as an empty box: nothing registered a font file, so
 * `fontFamily: 'MaterialIcons'` matched nothing, Qt fell back, and the fallback has no
 * glyph at U+E5C4 so it drew .notdef. A screenshot cannot tell that apart from a working
 * icon - a right glyph and a wrong glyph are both some pixels of the right colour and
 * roughly the right size, and .notdef is a box that looks deliberate. A WIDTH can: Material
 * Icons is drawn on a 512-unit em and every glyph in it advances the full 512, so three
 * characters at 40px come to exactly 120.0 from this font and to nothing like that from a
 * text face. Every check below is a number out of onLayout.
 *
 * WHY THE DISCRIMINATING STRING IS THREE LETTER i AND NOT THREE ICONS. Registering a font
 * with QFontDatabase does not only make it matchable by name - it joins Qt's FALLBACK
 * chain, and Qt will reach into any registered font for a codepoint the requested family
 * lacks. So once MaterialIcons.ttf is registered, U+E5C4 measures 40px wide under EVERY
 * fontFamily including none at all: measured here, the icon string came to 120.0 in all
 * four samples with --fonts and 72.0 in all four without it. That is the icons working, and
 * it is worth having, but it is registration alone - it says nothing about whether
 * `fontFamily` resolved. Only a codepoint BOTH fonts have can say that, and Material Icons
 * carries a-z, 0-9 and underscore as the components of its ligature names. 'iii' is
 * therefore three glyphs of one em each here and three narrow glyphs anywhere else, and no
 * fallback can rescue a family that failed to resolve. It is also not the name of any icon,
 * so the font's `liga` table leaves it as three glyphs.
 *
 * WHAT IS BEING ASSERTED, and the thing each stands for:
 *
 *   stem vs unstyled     the file was registered AND resolved under the name Android
 *                        matches - the filename stem, MaterialIcons, which appears nowhere
 *                        inside the file
 *   stem vs family       and under the name iOS matches - "Material Icons", with a space,
 *                        which is what QFontDatabase::applicationFontFamilies() actually
 *                        returns for this file and what react-native-vector-icons asks for
 *                        on any platform it does not recognise (Platform.OS === 'webos'
 *                        falls to its `default` branch)
 *   one em per glyph     that the face resolved to is this font and not some third one
 *                        that merely differs from the fallback
 *   unknown vs unstyled  that a fontFamily nobody has falls back to the SAME face unstyled
 *                        text gets, which is a decision (platform/FontRegistry.h) rather
 *                        than whatever fontconfig would have picked
 *   the icon itself      that U+E5C4 comes out of the icon font rather than as .notdef,
 *                        which is the symptom an app author actually sees
 *
 * The font is examples/conformance/fonts/assets/fonts/MaterialIcons.ttf - `assets/fonts`
 * being where `npx react-native-asset` puts fonts and where both iOS and Android read them
 * from, so this directory is what a real app looks like. The desktop host is pointed at it
 * with --fonts; an ipk carries it because scripts/package-webos.js copies it in.
 */
import React from 'react';
import {Text, View} from 'react-native';
import {check, eventually, near, report} from '../behaviour/harness';

// The discriminator: a codepoint the shipped font and every text face both have, so its
// width names the face that was chosen rather than the one Qt fell back into.
const LETTERS = 'iii';

// arrow_back, menu, home - the real Material Icons codepoints out of
// react-native-vector-icons' own glyph map, which is to say the string the broken app drew.
const ICONS = '\ue5c4\ue5d2\ue88a';

// Large enough that half a pixel of tolerance is a fraction of a percent, and a round
// number so that "one em per glyph" is 3 x 40 = 120 rather than an arithmetic puzzle.
const SIZE = 40;

// The four ways to name - or not name - the font, and what each one is testing.
const CASES = [
  // Android's spelling: assets/fonts/MaterialIcons.ttf, stem only. Nothing inside the file
  // says this.
  {name: 'stem', fontFamily: 'MaterialIcons'},
  // iOS's spelling, and the one react-native-vector-icons hands an unrecognised platform.
  {name: 'family', fontFamily: 'Material Icons'},
  // A name no set and no app has. Deliberately specific, so that a television with an
  // oddly-stocked font directory cannot match it by accident.
  {name: 'unknown', fontFamily: 'No Such Family 8f3a1c'},
  // A STACK, which an app may write and CSS-shaped style sheets often do. Each name is
  // resolved on its own, so the shipped font wins from second place.
  {name: 'stack', fontFamily: 'No Such Family 8f3a1c, MaterialIcons'},
  // No fontFamily at all - the platform default stack, which is what the others are
  // measured against.
  {name: 'unstyled', fontFamily: undefined},
];

export default function App() {
  const widths = React.useRef({});

  React.useEffect(() => {
    const letters = name => widths.current[`${name}/letters`];
    const icons = name => widths.current[`${name}/icons`];
    const measured = () => Object.keys(widths.current).length === CASES.length * 2;
    const ready = () =>
      eventually(measured, {what: `${CASES.length * 2} onLayout callbacks`});

    check('every sample is measured', () =>
      ready().then(() =>
        CASES.map(c => `${c.name}=${letters(c.name).toFixed(1)}`).join(' '),
      ),
    );

    // The one that says the registration reached the name the app used. If FontRegistry
    // never ran, or ran against the wrong directory, or registered the file under only the
    // family inside it, the shipped font and the fallback are the same face and these two
    // numbers are identical - which is exactly the bug, and is what this refuses to pass.
    // A whole pixel of margin, because "the same face" means identical layout, not close.
    check('a shipped font measures differently from the fallback', () =>
      ready().then(() => {
        const shipped = letters('stem');
        const fallback = letters('unstyled');
        if (Math.abs(shipped - fallback) < 1) {
          throw new Error(
            `fontFamily made no difference: MaterialIcons ${shipped}, unstyled ${fallback}`,
          );
        }
        return `MaterialIcons ${shipped}, unstyled ${fallback}`;
      }),
    );

    // Both spellings, one face. This is the whole filename-versus-family question in a
    // single assertion: an implementation that resolved only what is inside the file would
    // fail the check above, and one that resolved only the filename fails this.
    check('the filename stem and the family inside the file are the same font', () =>
      ready().then(() =>
        near(letters('stem'), letters('family'), 0.5, 'MaterialIcons against Material Icons'),
      ),
    );

    // That the face resolved to is THIS font. Without it the check above would pass for any
    // two spellings that agreed on any one wrong font.
    check('a glyph from the shipped font advances one em', () =>
      ready().then(() => near(letters('stem'), 3 * SIZE, 1, `three glyphs at ${SIZE}px`)),
    );

    // The deliberate half of the fallback. Before FontRegistry, a fontFamily Qt could not
    // find fell through to fontconfig's own preference while text that named no family got
    // defaults::kFontFamily - two different faces for what an app means as one absence. Now
    // the default stack sits behind whatever the app asked for, so these two agree.
    check('an unknown family falls back to the face unstyled text gets', () =>
      ready().then(() =>
        near(letters('unknown'), letters('unstyled'), 0.5, 'unknown family against no family'),
      ),
    );

    // That the resolution is per NAME and not per string. QFontDatabase splits setFamily's
    // argument on commas - the trick WebOSDefaults.h's kFontFamily already rests on - so a
    // stack has to be taken apart, each entry looked up, and the result put back together;
    // matching the whole string against the table would leave this one falling back.
    check('a family stack resolves each name in it', () =>
      ready().then(() =>
        near(letters('stack'), letters('stem'), 0.5, 'second in a stack against first'),
      ),
    );

    // The symptom itself, in the form an app author meets it: an icon codepoint that comes
    // out of the icon font is one em wide, and one that came out as .notdef is not. See the
    // header for why this passes on registration alone and therefore cannot stand in for
    // the checks above.
    check('an icon codepoint is drawn by the icon font', () =>
      ready().then(() => near(icons('stem'), 3 * SIZE, 1, `three icons at ${SIZE}px`)),
    );

    report();
  }, []);

  const sample = (name, fontFamily, text) => (
    <Text
      key={`${name}/${text === ICONS ? 'icons' : 'letters'}`}
      onLayout={event => {
        widths.current[`${name}/${text === ICONS ? 'icons' : 'letters'}`] =
          event.nativeEvent.layout.width;
      }}
      style={{
        color: '#ffffff',
        fontSize: SIZE,
        fontFamily,
        // The measurement itself. A <Text> in a column stretches to the container's width
        // by default, and every sample would then report the same 1880 pixels - eight
        // identical numbers that agree for the one reason that has nothing to do with
        // fonts. flex-start makes onLayout report the text's own width.
        alignSelf: 'flex-start',
      }}>
      {text}
    </Text>
  );

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 20}}>
      {CASES.map(c => sample(c.name, c.fontFamily, LETTERS))}
      {CASES.map(c => sample(c.name, c.fontFamily, ICONS))}
    </View>
  );
}
