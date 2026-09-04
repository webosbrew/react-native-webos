/**
 * What a text field tells the app about itself, where its caret starts, and what it does
 * with text the on-screen keyboard commits.
 *
 * A third suite for the same mechanical reason `examples/conformance/dialog` is a second
 * one: rn-host delivers a whole `--type` burst in ONE synchronous loop
 * (host/main.cpp:574-588), so React never re-renders between two keys of it. The behaviour
 * suite has already spent its keys on the covered-screen checks and the dialog suite on
 * opening and dismissing a modal; a field being typed into needs a burst of its own.
 *
 * What is asserted here, and the defect each stands for:
 *
 *   the caret starts at the end   #30. `caret_` was seeded from the text length ONLY inside
 *                                 the selectTextOnFocus branch, so a plain focus on a
 *                                 prefilled field left it at 0 and the first keystroke
 *                                 inserted at the START - typing into a field holding
 *                                 "hello" produced "Zhello". Every edit form and every
 *                                 search box carrying the last query was corrupted by the
 *                                 first thing the viewer typed.
 *   onKeyPress                    #30. The view config declared three direct events and no
 *   onSelectionChange             others, so even had the renderer emitted these React had
 *   onContentSizeChange           nowhere to route them. Without the third, the auto-growing
 *                                 multiline box cannot be built on this platform at all.
 *   a commit goes in at the caret QInputMethodEvent's commit was APPENDED to the value and
 *                                 its replacement range measured from the end of the string,
 *                                 where Qt defines both relative to the cursor. Measured on
 *                                 uh6100: a field holding "hello" with the caret drawn at 0,
 *                                 "xy" typed on the on-screen keyboard, value "helloxy".
 *   a keystroke survives an       `defaultValue` is sent to C++ as `text` on EVERY render, so
 *   unrelated prop change         any prop changing at all - field B's background below, at
 *                                 4.5 s - re-ran applyTextInputProps with the original value
 *                                 while the field held what had been typed into it, and that
 *                                 push won. Measured here before the fix: "hello" pushed back
 *                                 over "helloZ\n", and the commit that followed read "helloXY"
 *                                 with the Z gone. mostRecentEventCount is what dates the two
 *                                 against each other now.
 *   a click positions the caret   A click focused a field and left the caret wherever focus
 *                                 had dropped it, which is the end of the value - so
 *                                 pointing at the third character of a word and typing put
 *                                 the letter after the last one. The Magic Remote is a
 *                                 pointer and is LG's flagship input, so this is not a
 *                                 desktop-only path.
 *
 * THREE FIELDS, and each carries something the others cannot.
 *
 * A is autoFocus and asserts nothing. It is the regression guard for the SIGSEGV: a caret
 * seeded to the end of a prefill that wraps in a 60-pixel multiline box sits below the
 * viewport, so the very first paint scrolls - and updatePaintNode used to take its early
 * return there without ever setting a texture, leaving the render thread a null pointer to
 * dereference. Only autoFocus reaches it: focus during the mounting transaction means the
 * FIRST paint is the one that scrolls, where a field focused later has already painted once
 * and had a texture put on its node.
 *
 * B is focused from an effect, so it holds Qt's active focus by the time the burst lands,
 * which is what `--commit` needs: an input-method event goes to the window's active focus
 * item. A field focused during the mounting transaction has no window at that moment, and
 * while it does end up with active focus - Qt records the flag and replays it once the item
 * is parented, measured at about 2 ms later - the timing is not something a burst on a fixed
 * timer should have to race. B exists so the commit half of this suite is not sitting on
 * that race.
 *
 * C is never typed into and is positioned absolutely, at a rectangle this file and the CI
 * invocation both know: `--click` aims at a window coordinate before the app has laid
 * anything out, so the field it aims at cannot be one whose position depends on how tall the
 * two above it turned out to be. It is also the only selectTextOnFocus field here, which is
 * what makes the first click assert the collapse as well as the caret.
 *
 * Run it the way the smoke job does:
 *
 *     rn-host --bundle textinput.js --smoke 20000 \
 *         --type "Z{enter}{left}{left}" --type-after 3000 --commit "XY" --commit-after 5500 \
 *         --click 4,330 --click 580,330 --click-after 8000
 */
import React from 'react';
import {Text, TextInput, View} from 'react-native';
import {check, eventually, is, report} from '../behaviour/harness';

const PREFILL = 'hello';
// What the value must be after the typed burst, and then after the commit. Written out
// rather than assembled, because they are the whole point: 'Z' after "hello" and not before
// it is the caret starting at the end, and "XY" in the middle is the commit honouring it.
// What the clicked field holds. Six characters, and never typed into: the pointer checks
// assert WHERE a click put the caret, so the value has to stay the length they are measured
// against.
const CLICKED = 'abcdef';
const AFTER_TYPING = 'helloZ\n';
const AFTER_COMMIT = 'helloXYZ\n';

const box = {
  width: 60,
  color: '#ffffff',
  borderWidth: 1,
  borderColor: '#555555',
  marginBottom: 10,
};

export default function App() {
  const field = React.useRef(null);
  const seen = React.useRef({keys: [], selections: [], sizes: [], values: [], clicks: []});
  // Nothing to do with the text, which is the entire point: it is a prop on field B that
  // changes long after the field has been typed into, so that a whole props update reaches
  // WebOSTextInputView::applyTextInputProps carrying a `text` - defaultValue - that is no
  // longer what the field holds.
  const [tint, setTint] = React.useState('#1b1b22');

  React.useEffect(() => {
    // From an effect, so the item is in the scene and takes Qt's active focus with it. Well
    // before --type-after; nothing below waits on this timer.
    const timer = setTimeout(() => field.current && field.current.focus(), 800);
    return () => clearTimeout(timer);
  }, []);

  // Between the two bursts on purpose: after --type-after 3000 has put a character and a
  // newline into field B, and before --commit-after 5500 asks the field what it is holding.
  React.useEffect(() => {
    const timer = setTimeout(() => setTint('#22222c'), 4500);
    return () => clearTimeout(timer);
  }, []);

  React.useEffect(() => {
    const typed = eventually(() => seen.current.values.includes(AFTER_TYPING), {
      timeout: 14000,
      what: 'the typed burst to reach the field',
    });
    const committed = eventually(() => seen.current.values.includes(AFTER_COMMIT), {
      timeout: 16000,
      what: 'the input method commit to reach the field',
    });

    // Proven by WHERE the Z landed. A caret seeded to the end of "hello" puts it after the
    // prefill; the caret left at 0 - the bug - puts it before, and this reads "Zhello".
    check('a focused field puts its caret at the end of the text it already has', () =>
      typed.then(() => is(seen.current.values[0], 'helloZ', 'the value after one keystroke')),
    );

    check('<TextInput> emits onKeyPress for characters and for Enter', () =>
      typed
        .then(() =>
          eventually(() => seen.current.keys.length >= 2, {what: 'both keys'}),
        )
        .then(() =>
          is(seen.current.keys.slice(0, 2).join(','), 'Z,Enter', 'the keys reported'),
        ),
    );

    // Three keys move it: to 6 after Z, to 7 after the newline, then back to 6 and 5.
    check('<TextInput> emits onSelectionChange as the caret moves', () =>
      typed
        .then(() =>
          eventually(() => seen.current.selections.length >= 4, {
            what: 'a selection for each key',
          }),
        )
        .then(() => {
          const last = seen.current.selections[seen.current.selections.length - 1];
          is(last.end, last.start, 'the selection end against its start');
          return is(last.start, PREFILL.length, 'where the caret finished');
        }),
    );

    check('<TextInput> emits onContentSizeChange', () =>
      eventually(() => seen.current.sizes.length > 0, {
        timeout: 14000,
        what: 'the field to report a content size',
      }).then(() => {
        const last = seen.current.sizes[seen.current.sizes.length - 1];
        if (!(last.width > 0 && last.height > 0)) {
          throw new Error(`content size is not a real size: ${last.width}x${last.height}`);
        }
        return `content size = ${Math.round(last.width)}x${Math.round(last.height)}`;
      }),
    );

    // The auto-growing box, which is the whole point of the third event: Enter puts a line
    // into a box already too narrow to hold "hello" on one, so the height must go up.
    check('a multiline field grows when a line is added to it', () =>
      typed
        .then(() =>
          eventually(() => seen.current.sizes.length > 1, {what: 'a second content size'}),
        )
        .then(() => {
          const sizes = seen.current.sizes;
          const first = sizes[0].height;
          const last = sizes[sizes.length - 1].height;
          if (!(last > first)) {
            throw new Error(`height did not grow with the new line: ${first} -> ${last}`);
          }
          return `height ${Math.round(first)} -> ${Math.round(last)}`;
        }),
    );

    // The on-screen keyboard's path, which is the only way anyone types on a television.
    // The caret is at 5 by the time the commit arrives, so "XY" belongs in the middle; the
    // bug appended it and this read "helloZ\nXY".
    check('an input method commit goes in at the caret, not at the end', () =>
      committed.then(() =>
        is(
          seen.current.values[seen.current.values.length - 1],
          AFTER_COMMIT,
          'the value after the commit',
        ),
      ),
    );

    // Android emits one onKeyPress per soft key, and a commit is normally one character.
    // The staleness guard, read through the commit because that is the only way to ask the
    // field what it is holding. It shares its evidence with the caret check above and
    // asserts something weaker and different: not WHERE the commit landed, but that the Z
    // typed before the prop change is still there at all. Without mostRecentEventCount the
    // background changing at 4.5 s pushes "hello" back over "helloZ\n", and the value here
    // reads "helloXY" - a field that silently undoes what the viewer typed whenever the app
    // re-renders it for any reason whatever.
    // Waited on by COUNT rather than by value, unlike everything else here: `committed`
    // resolves on the exact final string, so hanging this off it would report a timeout
    // where what is wanted is the wrong value itself. Three changes reach the field - Z,
    // the newline, then the commit - and the third is the one to look at whatever it says.
    check('an unrelated prop change does not put a stale value back into a field', () =>
      eventually(() => seen.current.values.length >= 3, {
        timeout: 16000,
        what: 'the commit that reads the field back',
      }).then(() => {
        const value = seen.current.values[seen.current.values.length - 1];
        if (value.indexOf('Z') < 0) {
          throw new Error(
            `the character typed before the prop change is gone: ${JSON.stringify(value)}`,
          );
        }
        return `value after a prop change and a commit = ${JSON.stringify(value)}`;
      }),
    );

    check('an input method commit reports its characters as keys', () =>
      committed
        .then(() =>
          eventually(() => seen.current.keys.length >= 4, {what: 'the commit to report keys'}),
        )
        .then(() => is(seen.current.keys.slice(2).join(','), 'X,Y', 'the keys the commit reported')),
    );

    // The pointer half, and the only check here that nothing types into. Every check above
    // is driven by keys, which is how a viewer reaches a field with the remote's arrows; LG's
    // flagship remote is a POINTER, and a click used to focus a field and leave the caret
    // wherever focus had dropped it - at the end of the value. Pointing at the third
    // character of a word and typing put the letter after the last one instead.
    //
    // Two clicks on the field at the bottom, both delivered in one --click burst:
    //
    //   inside the left padding, before the first glyph, must report {0,0} - which is three
    //   things at once. The field is UNFOCUSED when the press arrives, so ONE click has to
    //   both focus it and place the caret. Focus alone seeds the caret to the end of the
    //   text, so a 0 cannot be that seed. And the field is selectTextOnFocus, so the
    //   highlight focus puts over the whole value has to be collapsed by the same press, or
    //   this reads {0,6} instead.
    //
    //   far to the right of six characters must report {6,6}: a click past the end of a line
    //   clamps to the end of it rather than to an index the value does not have.
    check('a click puts the caret where it landed', () =>
      eventually(() => seen.current.clicks.length >= 2, {
        timeout: 16000,
        what: 'a selection for each of the two clicks',
      }).then(() => {
        const [before, past] = seen.current.clicks;
        is(`${before.start},${before.end}`, '0,0', 'the caret after a click before the text');
        return is(
          `${past.start},${past.end}`,
          `${CLICKED.length},${CLICKED.length}`,
          'the caret after a click past the end of the text',
        );
      }),
    );

    report();
  }, []);

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 20}}>
      <Text style={{color: '#ffffff'}}>typing into a prefilled field</Text>

      {/* The crash guard. Nothing is asserted about it and nothing needs to be: if the fix
          in updatePaintNode is not there, the render thread dereferences a null texture and
          the process dies before any check can report. */}
      <TextInput autoFocus multiline numberOfLines={6} defaultValue={PREFILL} style={box} />

      <TextInput
        ref={field}
        multiline
        // Without a line count the layout caps how many lines it will lay out and the box
        // stops growing, which would fail the growth check against a field behaving as
        // configured. An auto-growing composer sets a maximum anyway; this is that maximum.
        numberOfLines={6}
        // Load-bearing: appendTyped passes every typed piece through capitalized(), so the
        // default would make these assertions depend on a second behaviour.
        autoCapitalize="none"
        defaultValue={PREFILL}
        // The array, and the state in it, is the whole of the prop-change check: a
        // background colour is the least text-like prop there is, and it still brings the
        // field's `text` down with it on the update it causes.
        style={[box, {backgroundColor: tint}]}
        onChangeText={text => seen.current.values.push(text)}
        onKeyPress={event => seen.current.keys.push(event.nativeEvent.key)}
        onSelectionChange={event => seen.current.selections.push(event.nativeEvent.selection)}
        onContentSizeChange={event => seen.current.sizes.push(event.nativeEvent.contentSize)}
      />

      {/* The pointer's field, and the only one here nothing types into.
          Positioned absolutely because a click has to be aimed from the command line before
          the app has laid anything out, and `--click x,y` cannot be told "wherever the third
          field ended up". left/top/width/height in one place, on one child of a root that
          fills the window, is a rectangle this file and the CI invocation can both know.
          Wide enough that a click far to the right of six characters is still inside it,
          which is what the clamp assertion needs.
          selectTextOnFocus for the third thing the check asserts: the press that lands the
          caret is the same press that focused the field, so the whole-field highlight exists
          for the instant between the two and has to be gone by the time the caret is
          reported. */}
      <TextInput
        selectTextOnFocus
        autoCapitalize="none"
        defaultValue={CLICKED}
        style={{
          position: 'absolute',
          left: 0,
          top: 300,
          width: 600,
          height: 60,
          color: '#ffffff',
          borderWidth: 1,
          borderColor: '#555555',
        }}
        onSelectionChange={event => seen.current.clicks.push(event.nativeEvent.selection)}
      />
    </View>
  );
}
