/**
 * What a text field tells the app about itself, and where its caret starts.
 *
 * A third suite for the same mechanical reason `examples/conformance/dialog` is a second
 * one: rn-host delivers a whole `--type` burst in ONE synchronous loop
 * (host/main.cpp:574-588), so React never re-renders between two keys of it. The behaviour
 * suite has already spent its keys on the covered-screen checks and the dialog suite on
 * opening and dismissing a modal; a field being typed into needs a burst of its own,
 * arriving at a field that is already focused.
 *
 * What is asserted here, and the defect each stands for (all issue #30):
 *
 *   the caret starts at the end   `caret_` was seeded from the text length ONLY inside the
 *                                 selectTextOnFocus branch, so a plain focus on a prefilled
 *                                 field left it at 0 and the first keystroke inserted at the
 *                                 START - typing "XY" into a field holding "plain default"
 *                                 produced "XYplain default". Every edit form and every
 *                                 search box with the last query in it was corrupted by its
 *                                 first keystroke.
 *   onKeyPress                    the view config declared three direct events and no
 *   onSelectionChange             others, so even had the renderer emitted these React had
 *   onContentSizeChange           nowhere to route them. Without the third, the auto-growing
 *                                 multiline box - which is how every message composer is
 *                                 built - cannot be built on this platform at all.
 *
 * ONLY NAMED KEYS ARE USED, and that is a limitation of the host rather than a preference.
 * A printable character from `--type` reaches KeyInput's filter, has no name
 * (platform/KeyInput.cpp:163), and correctly falls through to be delivered to whatever holds
 * Qt's active focus - and nothing does, so WebOSTextInputView::keyPressEvent never runs and
 * the character is dropped. That is a real gap and it is not this issue's: a television
 * types through LG's on-screen keyboard, which arrives as an input-method event on a
 * different path entirely. It does mean the character half of onKeyPress cannot be asserted
 * from here. `{enter}` can, because Enter is a named key and goes through FocusManager to
 * handleFocusKey, so that is what this suite presses.
 *
 * THE FIELD IS 60 PIXELS WIDE, which is not an arbitrary shape. A multiline box that narrow
 * wraps its prefill onto several lines, so the caret seeded to the end of the text is below
 * the viewport on the FIRST paint - which used to scroll, take updatePaintNode's early
 * return, and leave a node in the scene graph whose texture had never been set. The render
 * thread then dereferenced it and the process died in QSGTexture::setFiltering. Nothing
 * could reach that while the caret began at 0. Keep the width: this app is the regression
 * guard for that crash as much as it is for the events.
 *
 * Run it the way the smoke job does:
 *
 *     rn-host --bundle textinput.js --smoke 20000 --type "{left}{enter}{enter}{right}" \
 *         --type-after 3000
 */
import React from 'react';
import {Text, TextInput, View} from 'react-native';
import {check, eventually, is, report} from '../behaviour/harness';

// What the field is prefilled with. Named rather than inlined because every check below
// asserts against its length, and a burst that disagreed with it would fail them all for a
// reason that has nothing to do with the caret.
const PREFILL = 'hello';

export default function App() {
  const seen = React.useRef({keys: [], selections: [], sizes: []});
  // The value as the APP sees it, which is what the caret bug corrupts. The field is
  // uncontrolled - `defaultValue`, so C++ owns the text - and onChangeText is how an app
  // following its own field would learn what is in it.
  const value = React.useRef(PREFILL);

  React.useEffect(() => {
    // Every check waits for the burst to have been delivered rather than for a clock. The
    // signal is Enter having been seen, which is the middle key of three, so a platform that
    // emits nothing fails by timing out here rather than by asserting against an empty list
    // a millisecond before it would have filled.
    const pressed = eventually(() => seen.current.keys.length > 0, {
      timeout: 12000,
      what: 'the burst to reach the field',
    });

    // THE caret check, and it is worth being precise about why this proves it. The burst
    // opens with {left}. A caret seeded to the end of "hello" is at 5, so one Left puts it
    // at 4 and reports it. A caret left at 0 - the bug - cannot move left at all:
    // handleFocusKey returns false without touching it, no event is emitted, and this check
    // fails by timing out rather than by reporting the wrong number.
    check('a focused field puts its caret at the end of the text it already has', () =>
      pressed
        .then(() =>
          eventually(() => seen.current.selections.length > 0, {
            what: 'the field to report where its caret went',
          }),
        )
        .then(() =>
          is(
            seen.current.selections[0].start,
            PREFILL.length - 1,
            'where one Left key put the caret',
          ),
        ),
    );

    check('<TextInput> emits onKeyPress', () =>
      pressed
        .then(() =>
          eventually(() => seen.current.keys.length >= 2, {what: 'both Enter presses'}),
        )
        .then(() => is(seen.current.keys.join(','), 'Enter,Enter', 'the keys reported')),
    );

    // Enter on a multiline field breaks the line rather than submitting, so the value gains
    // a newline at the caret - which is both the edit and the thing that makes the box grow.
    check('Enter breaks the line of a multiline field at the caret', () =>
      pressed
        .then(() =>
          eventually(() => value.current !== PREFILL, {what: 'the value to change'}),
        )
        .then(() =>
          eventually(() => value.current.split('\n').length >= 3, {
            what: 'both newlines',
          }),
        )
        .then(() => is(value.current, 'hell\n\no', 'the value after two Enters')),
    );

    // Four keys, four caret positions: 4 after {left}, then 5 and 6 as each Enter inserts a
    // newline at the caret, then 7 after {right}. Asserted on the last one, and on start
    // equalling end, because this platform has a caret POSITION and not a selection a viewer
    // can make (WebOSTextInputView.h:130-134).
    check('<TextInput> emits onSelectionChange as the caret moves', () =>
      pressed
        .then(() =>
          eventually(() => seen.current.selections.length >= 4, {
            what: 'a selection for each of the four keys',
          }),
        )
        .then(() => {
          const last = seen.current.selections[seen.current.selections.length - 1];
          is(last.end, last.start, 'the selection end against its start');
          return is(last.start, PREFILL.length + 2, 'where the caret finished');
        }),
    );

    check('<TextInput> emits onContentSizeChange', () =>
      eventually(() => seen.current.sizes.length > 0, {
        timeout: 12000,
        what: 'the field to report a content size',
      }).then(() => {
        const last = seen.current.sizes[seen.current.sizes.length - 1];
        if (!(last.width > 0 && last.height > 0)) {
          throw new Error(`content size is not a real size: ${last.width}x${last.height}`);
        }
        return `content size = ${Math.round(last.width)}x${Math.round(last.height)}`;
      }),
    );

    // The auto-growing box, which is the whole point of the third event.
    //
    // TWO Enters, not one, and that is a fact about this field rather than caution: "hello"
    // already wraps onto two lines in a box this narrow, so a single newline inserted
    // mid-word only moves where the break falls - "hell\no" is still two lines and still
    // exactly as tall, and no event is emitted because nothing changed. Measured, not
    // assumed. The second newline is the one that adds a line: 74 -> 110.
    check('a multiline field grows when a line is added to it', () =>
      pressed
        .then(() =>
          eventually(() => seen.current.sizes.length > 1, {
            what: 'a second content size',
          }),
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

    report();
  }, []);

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 20}}>
      <Text style={{color: '#ffffff'}}>typing into a prefilled field</Text>

      {/* autoFocus rather than a focus() from an effect: the burst arrives on a fixed timer
          and the field has to be holding focus before it does, so the platform's own
          automatic placement is what should put it there. */}
      <TextInput
        autoFocus
        multiline
        // Without a line count the layout caps how many lines it will lay out, and the box
        // stops growing after two or three - the height simply stops changing and the growth
        // check below fails against a field that is behaving as configured. An auto-growing
        // composer sets a maximum anyway; this is that maximum.
        numberOfLines={6}
        autoCapitalize="none"
        defaultValue={PREFILL}
        onChangeText={text => {
          value.current = text;
        }}
        onKeyPress={event => seen.current.keys.push(event.nativeEvent.key)}
        onSelectionChange={event =>
          seen.current.selections.push(event.nativeEvent.selection)
        }
        onContentSizeChange={event =>
          seen.current.sizes.push(event.nativeEvent.contentSize)
        }
        style={{width: 60, color: '#ffffff', borderWidth: 1, borderColor: '#555555'}}
      />
    </View>
  );
}
