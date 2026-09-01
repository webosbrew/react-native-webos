/**
 * The two focus behaviours that need a key burst of their own.
 *
 * `examples/conformance/behaviour` is the suite for everything that can be asserted in one
 * run. These two cannot join it, and the reason is mechanical rather than stylistic:
 * rn-host delivers a whole `--type` burst in ONE synchronous loop (host/main.cpp:386-406),
 * so React never re-renders between two keys of the same burst. A check that needs the app
 * to be in a state the PREVIOUS key created therefore cannot be written there - the
 * behaviour suite already spends every key it has on the covered-screen checks, and a
 * dialog that has to be open before Back is pressed is a second state entirely.
 *
 * What is asserted here, and the defect each stands for:
 *
 *   <Modal> traps the remote     the host view had no focus involvement at all, so four
 *                                arrow keys walked onto the screen behind an open dialog
 *                                and Enter pressed a control there (issue #9)
 *   <Modal> emits onShow         and emitted nothing whatever - there were zero occurrences
 *   <Modal> emits onRequestClose of `onRequestClose` under platform/ or js/, and RN's
 *                                Modal.js has no BackHandler fallback, so a dialog could
 *                                not be dismissed with the remote at all (issue #9)
 *   a text field is reachable    automatic placement skips <TextInput> so that a screen
 *                                mounting cannot raise LG's on-screen keyboard - but the
 *                                nothing-focused-yet recovery in handleKey went through the
 *                                same filter, so a screen whose only focusables were text
 *                                fields answered 0 to every key and the remote was
 *                                completely dead (issue #20)
 *
 * THE DIALOG'S ONLY CONTROL IS A TEXT FIELD, which is what lets one app carry both. It is
 * also the honest shape of the bug: a search dialog is the thing an app opens over a page,
 * and it is exactly the screen issue #20 was reported against.
 *
 * The burst is `{up}{down}{left}{right}{back}`, and every key in it is answered by
 * FocusManager alone - no re-render stands between any two of them:
 *
 *   {up}      nothing is focused, because the settle that opened the dialog refused to put
 *             focus on a text field. This is the recovery, and the field must take it.
 *   {down}    nothing above or below it inside the dialog, and nothing outside the dialog
 *             may be considered. Focus must not move.
 *   {left}    consumed by the field's own caret, which is WebOSTextInputView::handleFocusKey
 *   {right}   getting first refusal (platform/FocusManager.cpp:1010-1015). Focus must not move.
 *   {back}    closes the dialog. A focused text field does NOT eat this - handleFocusKey
 *             falls through for "Back" - so it reaches the modal.
 *
 * Run it the way the smoke job does:
 *
 *     rn-host --bundle dialog.js --smoke 20000 \
 *         --type "{up}{down}{left}{right}{back}" --type-after 3000
 */
import React from 'react';
import {Modal, Pressable, Text, TextInput, View} from 'react-native';
import {check, eventually, is, report} from '../behaviour/harness';

export default function App() {
  const seen = React.useRef({focus: [], events: []});
  const [open, setOpen] = React.useState(false);
  // Sampled when the dialog appears, so that "did automatic placement leave the field
  // alone" is a question about the settle rather than about the clock.
  const focusCountAtOpen = React.useRef(null);
  // Every focus event between onShow and onRequestClose, captured at the moment Back
  // arrives. Null until then, which is what the trap check waits on.
  const duringDialog = React.useRef(null);

  const noteFocus = name => () => seen.current.focus.push(name);
  const noteEvent = name => () => seen.current.events.push(name);

  React.useEffect(() => {
    // Well before --type-after, and nothing below waits on this timer: every check waits on
    // a condition the dialog's own appearance produces.
    const timer = setTimeout(() => setOpen(true), 800);
    return () => clearTimeout(timer);
  }, []);

  React.useEffect(() => {
    const shown = eventually(() => seen.current.events.includes('show'), {
      what: 'the dialog to report onShow',
    });

    check('<Modal> emits onShow when it opens', () => shown.then(() => 'emitted'));

    // Automatic placement must NOT have focused the field. Asserted against the focus
    // count sampled at onShow rather than against "no focus event yet", because the base
    // screen behind the dialog legitimately took focus before the dialog existed.
    check('opening a dialog on a text field does not raise the keyboard', () =>
      shown
        .then(() =>
          eventually(() => focusCountAtOpen.current !== null, {
            what: 'the settle that opened the dialog',
          }),
        )
        // One further turn, so that a settle placing focus wrongly has had its chance to.
        .then(() => new Promise(resolve => setTimeout(resolve, 250)))
        .then(() =>
          is(
            seen.current.focus.length,
            focusCountAtOpen.current,
            'focus events between the dialog opening and the first key',
          ),
        ),
    );

    // The recovery. Waits for the burst to have been delivered - useTVEventHandler is not
    // used here, so the signal is the field reporting focus, and the timeout is what turns
    // a dead remote into a failure rather than a hang.
    const reached = eventually(() => seen.current.focus.includes('field'), {
      timeout: 12000,
      what: 'an arrow key to reach the dialog\'s text field',
    });

    // The FIRST thing focused after the dialog opened, and not `includes('field')`, which
    // is what this was written as and which is not a guard at all: it passed against the
    // unfixed platform. There, the dialog contains focus not at all, the recovery picks
    // 'behind' on the screen underneath, and a later arrow key then reaches the field by
    // plain geometry - so the field does report focus eventually and the assertion goes
    // green over a completely dead containment rule and a recovery that never considered
    // a text field.
    //
    // Naming the first one tests the mechanism instead. The only focusable in front of the
    // frontmost screen is the text field, so a recovery that still filters text fields out
    // has nothing to answer with, returns 0, and declines the key - which is the dead
    // remote of issue #20, and shows up here as this check timing out.
    check('an arrow key reaches a screen whose only control is a text field', () =>
      reached
        .then(() =>
          is(
            seen.current.focus[focusCountAtOpen.current],
            'field',
            'what the first key after the dialog opened focused',
          ),
        ),
    );

    // Trapping. Asserted over the WINDOW in which the dialog was open rather than over the
    // state afterwards, and that is not a stylistic choice: the whole burst arrives in one
    // synchronous loop, so {back} has already closed the dialog by the time any check can
    // look, and focus has legitimately moved to 'behind' by then. Written as
    // `is(lastFocus(), 'field')` this check failed against a platform that was behaving
    // correctly - which is the failure mode the harness's own header warns about.
    //
    // The slice is every focus event between onShow and onRequestClose, so it covers
    // exactly the four arrow keys. 'behind' is the only other focusable mounted and it is
    // on the screen the dialog covers, so naming the whole sequence tells "focus stayed
    // put" apart from "focus went out and came back", which `includes` would not.
    check('<Modal> does not let an arrow key onto the screen behind it', () =>
      eventually(() => duringDialog.current !== null, {
        timeout: 12000,
        what: 'the dialog to be dismissed',
      }).then(() =>
        is(duringDialog.current, 'field', 'what took focus while the dialog was open'),
      ),
    );

    check('Back closes a dialog through onRequestClose', () =>
      eventually(() => seen.current.events.includes('requestClose'), {
        timeout: 12000,
        what: 'Back to reach the dialog',
      }).then(() => 'emitted'),
    );

    report();
  }, []);

  return (
    <View style={{flex: 1, backgroundColor: '#111111', padding: 20}}>
      {/* The screen the dialog covers. It exists so that "focus stayed in the dialog" is a
          claim with something to be false about - with nothing else focusable anywhere, an
          arrow key that escaped would have nowhere to escape TO and the check would pass
          for the wrong reason. */}
      <Pressable onFocus={noteFocus('behind')} style={{height: 60}}>
        <Text style={{color: '#ffffff'}}>a control on the screen behind</Text>
      </Pressable>

      <Modal
        visible={open}
        onShow={() => {
          noteEvent('show')();
          focusCountAtOpen.current = seen.current.focus.length;
        }}
        onRequestClose={() => {
          duringDialog.current = seen.current.focus
            .slice(focusCountAtOpen.current === null ? 0 : focusCountAtOpen.current)
            .join(',');
          noteEvent('requestClose')();
          setOpen(false);
        }}>
        <View style={{flex: 1, backgroundColor: '#101820', padding: 100}}>
          <Text style={{color: '#ffffff'}}>search</Text>
          {/* The dialog's ONLY focusable, which is what makes this both the #9 case and
              the #20 case. */}
          <TextInput
            onFocus={noteFocus('field')}
            style={{height: 50, color: '#ffffff', borderWidth: 1, borderColor: '#555555'}}
          />
        </View>
      </Modal>
    </View>
  );
}
