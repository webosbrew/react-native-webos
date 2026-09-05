/**
 * Behaviour that has silently broken before, asserted so it cannot break silently again.
 *
 * Every test here stands for a real regression. They are not chosen for coverage; they are
 * the things that actually went wrong, each of which passed every check that existed at the
 * time - the bundle built, the app started, the screen rendered, and the feature was dead.
 *
 *   TextInput focusable      focusability moved from `accessible` to `focusable` and this
 *                            shim was not moved with it, so no text input could be reached
 *                            by the remote or by ref.focus() - which on a television means
 *                            no text entry at all
 *   preferred focus          hasTVPreferredFocus on a CONTAINER was ignored, because the
 *                            claimant had to be focusable itself
 *   scrollTo                 ScrollView implemented no commands, so every FlatList method
 *                            that moves a list did nothing
 *   requestTVFocus           the same, for moving focus programmatically
 *   useTVEventHandler        the fork's own hook threw, because our shim's default export
 *                            had no static addListener for its internals to call
 *   newline                  QTextLayout does not break on \n, so every literal newline
 *                            was swallowed
 *   lineHeight               read by nothing, so the prop did nothing
 *   Unicode                  Hermes was configured HERMES_UNICODE_LITE for the television,
 *                            and two of that file's four functions have literally empty
 *                            bodies while a third assigns the string "dateFormat not
 *                            implemented" - so toUpperCase, normalize, localeCompare and
 *                            toLocaleDateString were all silently wrong on a set (issue #43)
 *   failure is a timeout     platform/Networking.cpp computed XHR's timeOutError argument
 *                            from "was there any error at all", so a 404, a refused
 *                            connection, a DNS miss and an untrusted certificate all
 *                            arrived as `TypeError: Network request timed out` and an app
 *                            could not branch on any of them (issue #12)
 *   a covered screen        findInDirection filtered only by focusBarrier while placement
 *                            filtered by the topmost branch, so an arrow key walked onto a
 *                            control on a screen the viewer cannot see and Enter PRESSED
 *                            it - four keys reached three separate controls behind an open
 *                            dialog (issues #7, #22)
 *   a click behind it        and the same, through the pointer, which is a separate focus
 *                            entry point that did not consult the rule: a click passing
 *                            through a box-none overlay moved the highlight to a control
 *                            the viewer could not see, and no arrow key could then move it
 *                            off (issue #23)
 *   a deleted focused row    viewUnmounted forgot where the focused view was, so the next
 *                            settle took reading order and deleting the fifth row of a list
 *                            returned the viewer to the first (issue #21)
 *   rtl initial focus        firstInReadingOrder hard-coded topmost-then-LEFTMOST, so a row
 *                            of one/two/three under `direction: 'rtl'` opened with the
 *                            highlight on `three` - where that row ENDS for the reader it
 *                            was written for (issue #34)
 *   a list that fills        VirtualizedList wraps every list on a TV platform in a
 *                            <TVFocusGuideView> that carries no style, so the wrapper is
 *                            content-sized and a `<FlatList style={{flex: 1}}>` lays out
 *                            one pixel tall. That bug is upstream's and is deliberately
 *                            NOT fixed here - see the fixture below for why - so what is
 *                            asserted is the WORKAROUND, `height: '100%'`. Asserting the
 *                            defect instead
 *                            would have to be deleted the day upstream fixes it; asserting
 *                            the workaround stays true either way, and is what an app in
 *                            the wild actually depends on. THE DATA IS DELIBERATELY SHORT:
 *                            a content-sized wrapper holding more rows than the box also
 *                            reports the box's height, so a check written with a long list
 *                            passes under styles that merely shrink-wrap - `flexGrow: 1`
 *                            among them - and would prove nothing
 *   Latin-1 response bodies  no BlobModule was registered, so whatwg-fetch's `new Blob()`
 *                            feature detection failed, fetch fell back to an arraybuffer
 *                            response, and its text decoder is String.fromCharCode per
 *                            byte - every UTF-8 body came back as mojibake and
 *                            `response.json()` parsed the wrong string (issue #13)
 *
 * WHAT THE TWO NETWORKING CHECKS CANNOT REACH, and why they are shaped as they are. This
 * suite runs with `--smoke` against a bundle on disk; there is no HTTP server, and adding
 * one would mean the runner and the CI plumbing this file exists to avoid. So each of the
 * two asks its question through the part of the path that needs no server:
 *
 *   - the timeout one uses a REFUSED CONNECTION, which is the same completion event a 404
 *     travels on and which loopback port 1 supplies in a millisecond with nothing
 *     listening. It cannot see the other half of #12 - that a 404 now arrives as a 404
 *     rather than a rejection - which stays a manual probe against a local server.
 *   - the UTF-8 one builds the Blob itself instead of fetching one. Everything after the
 *     socket is identical: whatwg-fetch's `support.blob` decides the same way, Response
 *     takes the same branch, and Body.text() runs the same readBlobAsText -> FileReader ->
 *     native decode. It fails in both directions - before the fix `new Blob()` throws
 *     outright, and a Latin-1 decode gives the wrong string and the wrong length.
 *
 * WHY A HOST RUN IS TRUSTED TO JUDGE THE TELEVISION'S UNICODE. It was not, until the fix
 * these checks guard. `scripts/build-hermes.sh` passed -DHERMES_UNICODE_LITE=ON to the
 * TARGET configure and not to the host one, so the host build took Hermes' default and
 * linked the desktop's ICU. rn-host is the target every automated check in this repository
 * runs against, this suite included: it had working Unicode while the television had none,
 * and no check here could see the difference - which is exactly why the bug survived. The
 * fix passes -DHERMES_UNICODE_QT=ON to BOTH configures, so desktop and set now compile the
 * same PlatformUnicodeQt.cpp and the desktop's answers ARE the set's answers. That shared
 * code path is the whole reason an assertion made from here means anything about a
 * television. If the two configures ever diverge again these go back to proving nothing,
 * and that - not a red run - is the failure mode to watch for.
 *
 * Their inputs are written as \u escapes deliberately. An editor or a tool that normalises
 * this file would otherwise rewrite the very characters the NFC/NFD checks are about, and
 * the test would quietly start asking a different question.
 *
 * One of them needs a REAL LOCALE. Qt short-circuits the C locale to a plain code-unit
 * comparison, which is the same answer the lite stub gave, so a run with LANG unset or C
 * cannot tell collation from no collation. test.yml sets LANG for that reason.
 *
 * WHY IT RUNS AT ALL: failures are console.error, and rn-host's --smoke already exits
 * non-zero when JavaScript reports an error. No runner, no protocol, no new CI plumbing.
 *
 * Two of these need a key press, which the run supplies with --type. See the smoke job.
 *
 * <Modal> IS NOT TESTED HERE, and the note that used to claim issue #9 among the covered
 * screens above was wrong to. The covering screen below is a plain <View> - the shape a
 * hand-rolled overlay produces, which is issue #22 - and it exercises the z-order rule but
 * not one line of WebOSModalView. The dialog's own behaviours need a second state that the
 * key burst cannot reach, because rn-host delivers a whole --type burst in one synchronous
 * loop and React never re-renders between two of its keys. They live in
 * examples/conformance/dialog, which the same CI job runs with a burst of its own.
 *
 * THE Z-ORDER CHECKS NEED FIVE MORE KEYS, and the smoke job sends them:
 *
 *     --type "{play}{up}{down}{left}{right}{enter}" --type-after 2000
 *
 * They are the only assertions here that depend on WHEN something happens, so the ordering
 * is built rather than timed. `overlay` is mounted by the unmount check's own resolution -
 * not by a timer - so the covering screen is guaranteed to be up before the keys arrive at
 * two seconds, and every focus assertion before it is guaranteed to have been made while
 * nothing covered the screen. The keys are sent as one burst, so by the time a press has
 * been recorded all four arrows have already been offered and refused.
 */
import React from 'react';
import {
  FlatList,
  Pressable,
  ScrollView,
  StyleSheet,
  Switch,
  Text,
  TextInput,
  View,
  useTVEventHandler,
} from 'react-native';

import {check, eventually, is, near, report} from './harness';

export default function App() {
  const seen = React.useRef({focus: [], keys: [], presses: [], clicks: [], scroll: 0, layouts: {}});
  const input = React.useRef(null);
  const list = React.useRef(null);
  const target = React.useRef(null);
  const middleRow = React.useRef(null);
  const [started, setStarted] = React.useState(false);
  // The three rows the unmount check deletes the middle of, and the covering screen it
  // raises afterwards. Both are state rather than props so that the checks below can drive
  // them, which is what makes their ordering a fact rather than a hope.
  const [rows, setRows] = React.useState(['rowA', 'rowB', 'rowC']);
  // The right-to-left row, mounted late so that it takes focus at a moment the chain below
  // chooses rather than competing with everything else for it on mount.
  const [rtlRow, setRtlRow] = React.useState(false);
  const [overlay, setOverlay] = React.useState(false);

  useTVEventHandler(event => {
    // The fork's own hook, imported from 'react-native' rather than from this platform's
    // module - which is the import an app written for a TV fork actually uses.
    seen.current.keys.push(event.eventType);
  });

  const noteFocus = name => () => seen.current.focus.push(name);
  const notePress = name => () => seen.current.presses.push(name);
  // Pointer presses are recorded APART from OK presses. The check below asserts that
  // 'everything OK pressed' is exactly 'overlay', and a click that deliberately reaches a
  // covered control would otherwise appear in that list and make the two checks contradict
  // each other - one of them describing a defect, the other the fixture that proves it.
  const noteClick = name => () => seen.current.clicks.push(name);
  const lastFocus = () => seen.current.focus[seen.current.focus.length - 1];
  const noteLayout = name => event => {
    seen.current.layouts[name] = event.nativeEvent.layout;
  };

  React.useEffect(() => {
    // Everything below waits for the tree to have laid out at least once.
    check('layout arrives', () =>
      eventually(() => seen.current.layouts.oneLine, {what: 'the first onLayout'}).then(
        l => `${Math.round(l.width)}x${Math.round(l.height)}`,
      ),
    );

    check('a newline breaks a line', () =>
      eventually(() => seen.current.layouts.twoLines && seen.current.layouts.oneLine, {
        what: 'both text blocks to lay out',
      }).then(() => {
        const one = seen.current.layouts.oneLine.height;
        const two = seen.current.layouts.twoLines.height;
        if (two < one * 1.6) {
          throw new Error(`two lines measured ${two}, barely more than one line's ${one}`);
        }
        return `${Math.round(one)} -> ${Math.round(two)}`;
      }),
    );

    check('lineHeight changes the measured height', () =>
      eventually(() => seen.current.layouts.tallLine && seen.current.layouts.oneLine, {
        what: 'the lineHeight block to lay out',
      }).then(() => near(seen.current.layouts.tallLine.height, 90, 4, 'height at lineHeight 90')),
    );

    // hasTVPreferredFocus on a CONTAINER: focus must start on the switch inside it rather
    // than on the button above it, which is what reading order would choose.
    check('preferred focus reaches inside a container', () =>
      eventually(() => seen.current.focus.length > 0, {what: 'anything to take focus'}).then(() =>
        is(seen.current.focus[0], 'preferred', 'the first focused view'),
      ),
    );

    // EVERYTHING THAT MOVES FOCUS RUNS IN ONE CHAIN, and that is not tidiness. These used
    // to be independent promises that each polled for a ref and then took focus, so which
    // of them acted last was decided by the poller's 50 ms tick - harmless while they only
    // asserted "this view reported focus at some point", and not harmless at all for the
    // checks below, which assert what holds focus RIGHT NOW. Written side by side, the
    // unmount check watched rowB take focus and then lose it again to a requestTVFocus
    // that had been racing it, and failed on a bug that was not there.
    const inputFocused = eventually(() => input.current, {what: 'the input ref'})
      .then(() => {
        input.current.focus();
        return eventually(() => seen.current.focus.includes('input'), {
          what: 'the input to report focus',
        });
      })
      .then(() => 'focused');

    check('TextInput can be focused by ref', () => inputFocused);

    const targetFocused = inputFocused
      // A failure upstream must not turn every check after it into a timeout as well: the
      // chain is about ORDER, and a rejected link has still finished moving focus.
      .catch(() => {})
      .then(() => eventually(() => target.current, {what: 'the target ref'}))
      .then(() => {
        target.current.requestTVFocus();
        return eventually(() => seen.current.focus.includes('target'), {
          what: 'the target to report focus',
        });
      })
      .then(() => 'focused');

    check('requestTVFocus moves focus', () => targetFocused);

    // FOCUS AND Z-ORDER. Four checks, in a chain rather than side by side, because two of
    // them are about what focus does NEXT and that cannot be asserted while something else
    // is still moving it.
    //
    // First: deleting the view that holds focus must hand it to the NEIGHBOUR. rowB is
    // given focus by ref and then removed; the row that slides up into its rectangle is
    // rowC, and reading order - the old behaviour - would have answered 'button', the
    // topmost focusable on the screen. Asserting the exact name is what tells those two
    // apart; asserting merely "something took focus" would pass either way.
    const unmounted = targetFocused
      .catch(() => {})
      .then(() => eventually(() => middleRow.current, {what: 'the middle row'}))
      .then(() => {
        middleRow.current.requestTVFocus();
        return eventually(() => lastFocus() === 'rowB', {what: 'rowB to take focus'});
      })
      .then(() => {
        setRows(previous => previous.filter(name => name !== 'rowB'));
        return eventually(() => lastFocus() !== 'rowB', {what: 'focus to move off rowB'});
      })
      .then(() => is(lastFocus(), 'rowC', 'where focus went when rowB was deleted'));

    check('deleting the focused view re-targets its neighbour', () => unmounted);

    // WHICH END OF AN RTL ROW FOCUS STARTS AT, which is issue #34 and was measured before
    // it was fixed: a row of one/two/three under `direction: 'rtl'` opened on `three`.
    //
    // Asked through autoFocus rather than by ref, and that is the whole point of the
    // fixture. requestTVFocus moves focus to a view that is already focusable, so it can
    // never exercise the question; autoFocus names a CONTAINER and leaves the choice of
    // what inside it to focus to findFirstFocusable -> firstInReadingOrder(branch), which
    // is the function the issue is about. Nothing else in this suite reaches that call with
    // more than one candidate to choose between.
    //
    // The row is absolutely positioned so that mounting it moves nothing else: every other
    // assertion here depends on the flow layout - the pointer check is aimed at a control
    // by NUMBER - and a fixture that shifted the page would break them for a reason that
    // has nothing to do with what it tests. It is also mounted only once the unmount check
    // has resolved, so it does not exist while findNearest is looking for rowB's
    // neighbour and cannot be mistaken for one.
    //
    // Asserting the NAME is what tells the fix from the bug: both answers are a focusable
    // view inside the row, and "something in the row took focus" passes either way.
    // `rtlOne` is the item Yoga lays out at the RIGHT end, because that is where a
    // right-to-left reader starts.
    const rtl = unmounted
      .catch(() => {})
      .then(() => {
        setRtlRow(true);
        return eventually(() => String(lastFocus()).startsWith('rtl'), {
          what: 'the rtl row to take focus',
        });
      })
      .then(() => is(lastFocus(), 'rtlOne', 'where focus starts inside a direction:rtl row'));

    check('focus starts at the reading-order end of an rtl row', () => rtl);

    // Raising the covering screen is the LAST thing that chain does, whether it passed or
    // failed, so the three checks below always get their turn and always get it after
    // every focus assertion above has been made. A timer here would be a race with them.
    rtl.then(
      () => setOverlay(true),
      () => setOverlay(true),
    );

    // The covering screen must take focus. This is the placement half of the rule, and it
    // was the half that already worked - it is here so that a failure below can be told
    // apart from focus never having got onto the overlay at all.
    check('a screen that covers the television takes focus', () =>
      eventually(() => seen.current.focus.includes('overlay'), {
        timeout: 8000,
        what: 'the covering screen to take focus',
      }).then(() => 'focused'),
    );

    // The two that stand for the bug. --type sends four arrows and then Enter; the arrows
    // have nowhere to go on the overlay, which holds exactly one control, so focus must
    // still be on it when the press lands - and the press must be on it too.
    //
    // This one waits on the KEYS rather than on the press, and the difference matters when
    // it fails. useTVEventHandler is told about every key whether focus consumed it or
    // not, so six of them - playPause and the five below - means the whole burst has been
    // dispatched and focus has finished moving. Waiting on the press instead made a
    // regression report "timed out waiting for OK to press something", because the control
    // the arrows had wandered onto might be a <TextInput> or a bare focusable <View> with
    // no onPress to fire; this reports the NAME of what the arrows reached.
    check('an arrow key cannot reach a control on a covered screen', () =>
      eventually(() => seen.current.keys.length >= 6, {
        timeout: 12000,
        what: 'every key from --type',
      }).then(() => is(lastFocus(), 'overlay', 'what holds focus after four arrow keys')),
    );

    check('OK cannot press a control on a covered screen', () =>
      eventually(() => seen.current.presses.length > 0, {
        timeout: 12000,
        what: 'OK to press something',
      }).then(() => is(seen.current.presses.join(','), 'overlay', 'everything OK pressed')),
    );

    // THE SAME RULE, THROUGH THE OTHER INPUT. On LG hardware the pointing remote is the
    // flagship input, and focus placement by pointer is a separate entry point from the
    // arrow keys - it was added for issue #23 and did not consult the z-order rule, so a
    // click that passed through the overlay moved the highlight onto a control the viewer
    // could not see. What made that worse than the arrow-key version is where it left the
    // remote: focus sat on an invisible control, and no arrow key could move it off,
    // because the search scores only candidates in front of the frontmost screen and there
    // were none in any direction. A dead remote, reached by clicking.
    //
    // Asserting the click LANDED is what stops this passing vacuously. If the press never
    // reached the covered control - because the overlay swallowed it, or because the
    // coordinates missed - then focus would not have moved either and the check would go
    // green over a fixture that tested nothing. Both halves are needed: the click arrived,
    // AND the highlight stayed where the viewer could see it.
    check('a pointer click cannot move focus to a control on a covered screen', () =>
      eventually(() => seen.current.clicks.includes('covered'), {
        timeout: 12000,
        what: 'the click to reach the covered control',
      }).then(() => is(lastFocus(), 'overlay', 'what holds focus after clicking behind the overlay')),
    );

    check('a list can be scrolled by command', () =>
      eventually(() => list.current, {what: 'the list ref'})
        .then(() => {
          list.current.scrollToOffset({offset: 1200, animated: false});
          return eventually(() => seen.current.scroll > 0, {what: 'the list to report a scroll'});
        })
        .then(() => near(seen.current.scroll, 1200, 2, 'offset after scrollToOffset(1200)')),
    );

    // 170 and not 51: three rows of text are 51 tall, so this fails if the list shrink-wraps
    // them and passes only if it took the box. That distinction is the entire check - see
    // the roll-call above for why a longer list could not make it.
    check('a list with height 100% fills its container', () =>
      eventually(() => seen.current.layouts.filledList, {what: "the height: '100%' list to lay out"}).then(l =>
        near(l.height, 170, 2, "height of a height: '100%' list in a 170 box"),
      ),
    );

    check('useTVEventHandler receives keys', () =>
      eventually(() => seen.current.keys.length > 0, {
        timeout: 8000,
        what: 'a key from --type',
      }).then(keys => `saw ${seen.current.keys.join(',')}`),
    );

    // Unicode. Nothing below renders anything - these read Hermes' platform_unicode layer
    // directly, and each one is an answer the lite stub got wrong. \u00e9 is e-acute,
    // \u00c9 E-acute, \u00df sharp s, \u00e4 a-umlaut, \ufb01 the fi ligature and
    // \u0301 a combining acute.
    //
    // EVERY COMPARISON BELOW GOES THROUGH is(), AND THAT IS LOAD-BEARING. Metro's minifier
    // evaluates String methods on string LITERALS while it bundles - on the build machine,
    // with Node's ICU - and then deletes any branch it can decide from the result. So
    //
    //     const upper = '\u00e9'.toUpperCase();
    //     if (upper !== '\u00c9') { throw new Error(...); }
    //
    // reaches the television as the call and nothing else: the throw is gone, and the check
    // can never fail however broken the engine is. That was not hypothetical - the collation
    // check below was written that way first and passed against a deliberately lite build.
    // is() is imported from another module, which the minifier bundles separately and cannot
    // see into, so a comparison made inside it is made at RUNTIME on the device. The one
    // exception is the date check, whose operand is a Date rather than a literal and so
    // cannot be folded; it was confirmed to fail under the lite build all the same.

    // convertToCase, the locale-INDEPENDENT arm (QLocale::c()). Lite's body is empty, so it
    // returns its input; Hermes' own ASCII fast path is why this has to use a letter that is
    // not ASCII to reach the platform at all. Both directions, because ToUpper and ToLower
    // are separate calls.
    check('toUpperCase maps a letter outside ASCII', () => {
      is('\u00e9'.toUpperCase(), '\u00c9', 'e-acute upcased');
      return is('\u00c9'.toLowerCase(), '\u00e9', 'E-acute downcased');
    });

    // The reason the implementation calls QLocale::toUpper rather than QString::toUpper:
    // this port's renderer maps case per character (platform/TextSupport.cpp mapCase), which
    // cannot change a string's length, and String.prototype.toUpperCase requires that it can.
    // A per-character implementation passes the check above and fails this one.
    check('toUpperCase can change a string length', () =>
      is('\u00df'.toUpperCase(), 'SS', 'sharp s upcased'),
    );

    // convertToCase's other arm, useCurrentLocale = true (QLocale() rather than QLocale::c()).
    // A different call into Qt, so a different thing that can be missing.
    check('toLocaleUpperCase takes the locale-sensitive path', () =>
      is('\u00e9'.toLocaleUpperCase(), '\u00c9', 'e-acute upcased for the locale'),
    );

    // normalize, whose lite body is also empty. Two forms, because they are opposite
    // directions through the same function: NFKC folds a compatibility ligature to two
    // ordinary letters...
    check('normalize NFKC folds a compatibility ligature', () =>
      is('\ufb01'.normalize('NFKC'), 'fi', 'fi-ligature under NFKC'),
    );

    // ...and NFD splits one composed letter into a base and a combining mark, which NFC then
    // puts back. An implementation that returns its input passes neither.
    check('normalize NFD decomposes and NFC recomposes', () => {
      const d = '\u00e9'.normalize('NFD');
      is(d.length, 2, 'e-acute under NFD, in code units');
      is(d.charCodeAt(1), 0x0301, 'the combining mark NFD produced');
      return is(d.normalize('NFC'), '\u00e9', 'NFD then NFC');
    });

    // localeCompare. Lite compares UTF-16 code units, which puts a-umlaut (U+00E4) after
    // every ASCII letter - so every accented word sorted after 'z'.
    //
    // Through is() and not a hand-written `if`, for the reason in the note above. Written as
    // `const order = '\u00e4'.localeCompare('b'); if (order !== -1) throw ...` this check
    // passed under the lite build, because the minifier had already deleted the throw.
    check('localeCompare collates rather than comparing code units', () =>
      is(
        '\u00e4'.localeCompare('b'),
        -1,
        'a-umlaut against b (1 is the code-unit answer, and also the C locale\'s)',
      ),
    );

    // The same fault as a user would meet it. A pairwise compare can be right by accident;
    // an ordering cannot. Plain .sort() gives banana,zebra,apfel here, so this also proves
    // the comparator did the work.
    check('a sort by localeCompare puts an accent in the alphabet', () =>
      is(
        ['zebra', '\u00e4pfel', 'banana'].sort((a, b) => a.localeCompare(b)).join(','),
        '\u00e4pfel,banana,zebra',
        'collated order',
      ),
    );

    // dateFormat, which under lite writes the literal "dateFormat not implemented" WITH A
    // TRAILING NUL - so a plain !== against that text passes while the bug is present, and
    // the substring search below is not fastidiousness. Neither the exact string nor a
    // locale's date pattern is asserted, because both differ by locale (en_US 5/17/24, C
    // 17 May 2024, ja 2024/05/17): what every locale must contain is the day and the year,
    // and what no fixed string can do is differ between two dates. Noon UTC so that the
    // calendar day is the same in every timezone a build machine is plausibly in.
    check('toLocaleDateString formats the date it was given', () => {
      const may = new Date(Date.UTC(2024, 4, 17, 12)).toLocaleDateString();
      const nov = new Date(Date.UTC(1999, 10, 3, 12)).toLocaleDateString();
      if (may.indexOf('not implemented') !== -1) {
        throw new Error(`platform_unicode is the stub: toLocaleDateString said "${may}"`);
      }
      if (may.indexOf('17') === -1 || may.indexOf('24') === -1) {
        throw new Error(`17 May 2024 rendered as "${may}", with no day or year in it`);
      }
      if (may === nov) {
        throw new Error(`two different dates both rendered as "${may}"`);
      }
      return `${may} / ${nov}`;
    });

    // Networking. Both of these stand for a measured bug in platform/Networking.cpp; the
    // note at the top of this file says why neither needs a server.

    // #12. The third element of didCompleteNetworkResponse is XHR's timeOutError
    // argument, and it used to be computed as `error.empty() ? false : true` - the same
    // expression as the error itself - so EVERY failure was a timeout. XMLHttpRequest
    // then dispatches 'timeout' rather than 'error', and whatwg-fetch turns that into
    // `TypeError: Network request timed out`.
    //
    // Port 1 because only root can bind it, so a connect there is refused immediately and
    // deterministically, on any runner, with no server and no waiting. The status is
    // asserted alongside because the same fix stopped the C++ side reporting 200 for a
    // request that never reached a server.
    check('a refused connection is not reported as a timeout', () => {
      const settled = new Promise(resolve => {
        const request = new XMLHttpRequest();
        // Which terminal event fired, rather than xhr._timedOut: the private field is what
        // the port sets, and the event is what an app actually sees.
        for (const name of ['load', 'error', 'timeout', 'abort']) {
          request.addEventListener(name, () => resolve({event: name, status: request.status}));
        }
        request.open('GET', 'http://127.0.0.1:1/');
        request.send();
      });
      return settled.then(r => {
        is(r.event, 'error', 'the event a refused connection fires');
        return is(r.status, 0, 'xhr.status after a refused connection');
      });
    });

    // #13. The characters are the ones from the issue: e-diaeresis, an em dash, e-acute
    // and a check mark, which between them cover the two-, three- and one-byte cases.
    // Written as \u escapes for the same reason the Unicode checks above are - a tool
    // that normalises this file would otherwise rewrite the very bytes under test.
    //
    // Both the length AND the string are asserted. A Latin-1 decode of this body yields 18
    // characters where 12 were sent, and the length is the assertion that says WHY when it
    // fails; the string is the one that cannot pass by accident.
    check('a response body decodes as UTF-8 rather than Latin-1', () => {
      const sent = 'Zo\u00eb \u2014 caf\u00e9 \u2713';
      // JSON.stringify rather than a literal, so that what is decoded is a real body
      // rather than something the minifier could fold: Metro evaluates String methods on
      // literals at build time, which is the trap the note above the Unicode checks
      // records. new Blob() and new Response() are opaque to it.
      return new Response(new Blob([JSON.stringify({name: sent})]))
        .json()
        .then(parsed => {
          is(parsed.name.length, sent.length, 'characters in the decoded name');
          return is(parsed.name, sent, 'the decoded name');
        });
    });

    setStarted(true);
    report();
  }, []);

  return (
    // A FRAGMENT rather than one root view, so that `overlay` below is a child of the
    // surface root and StyleSheet.absoluteFill really does mean the whole television.
    // Inside the padded view it would have been inset by that padding - Yoga positions an
    // absolute child against its parent's padding box - and a screen that covers all but a
    // twenty pixel border is not a covered screen at all, so the check would have gone
    // green while proving nothing.
    <>
    <View style={{flex: 1, backgroundColor: '#111111', padding: 20}}>
      <Text onLayout={noteLayout('oneLine')} style={{color: '#ffffff', fontSize: 30}}>
        one line
      </Text>
      <Text onLayout={noteLayout('twoLines')} style={{color: '#ffffff', fontSize: 30}}>
        {'first line\nsecond line'}
      </Text>
      <Text onLayout={noteLayout('tallLine')} style={{color: '#ffffff', fontSize: 30, lineHeight: 90}}>
        tall line
      </Text>

      {/* onPress on the controls the overlay COVERS, so that a regression of the z-order
          rule fails with the name of what OK pressed rather than with a timeout. Nothing
          presses these when the rule holds, which is the whole assertion. */}
      <Pressable
        onFocus={noteFocus('button')}
        onPress={notePress('button')}
        style={{height: 50}}>
        <Text style={{color: '#ffffff'}}>a button, above the preferred one</Text>
      </Pressable>

      {/* The container form: <Switch> has no hasTVPreferredFocus of its own. */}
      <View accessible hasTVPreferredFocus onFocus={noteFocus('preferred')}>
        <Switch value onValueChange={() => {}} />
      </View>

      <TextInput
        ref={input}
        onFocus={noteFocus('input')}
        style={{height: 50, color: '#ffffff', borderWidth: 1, borderColor: '#555555'}}
      />

      <Pressable
        ref={target}
        onFocus={noteFocus('target')}
        onPress={notePress('target')}
        style={{height: 50}}>
        <Text style={{color: '#ffffff'}}>a target for requestTVFocus</Text>
      </Pressable>

      {started ? (
        <FlatList
          ref={list}
          style={{height: 200}}
          data={Array.from({length: 200}, (_, i) => i)}
          keyExtractor={i => String(i)}
          getItemLayout={(_, index) => ({length: 40, offset: 40 * index, index})}
          scrollEventThrottle={16}
          onScroll={e => {
            seen.current.scroll = e.nativeEvent.contentOffset.y;
          }}
          renderItem={({item}) => (
            <View style={{height: 40}}>
              <Text style={{color: '#ffffff'}}>row {item}</Text>
            </View>
          )}
        />
      ) : null}

      {/* The rows the unmount check deletes the middle of. Below the preferred switch and
          above nothing, so that reading order's answer ('button', at the top of the
          screen) and the neighbour's answer ('rowC') are different names. */}
      {rows.map((name, index) => (
        <Pressable
          key={name}
          ref={name === 'rowB' ? middleRow : null}
          onFocus={noteFocus(name)}
          onPress={notePress(name)}
          style={{height: 40, backgroundColor: index % 2 ? '#1b1b1b' : '#222222'}}>
          <Text style={{color: '#ffffff'}}>{name}</Text>
        </Pressable>
      ))}

      {/* The rtl row. `direction` is a per-node style and Yoga resolves it down the subtree
          on its own, so this works even though the surface itself is pinned left-to-right
          (platform/ReactHost.cpp) - which is also why it needs no I18nManager, a module
          this port does not register at all (issue #41). At 920,80 on the television, clear
          of the pointer check's target below and of everything in the flow. */}
      {rtlRow ? (
        <View
          autoFocus
          style={{
            position: 'absolute',
            left: 900,
            top: 60,
            width: 300,
            height: 40,
            flexDirection: 'row',
            direction: 'rtl',
          }}>
          {['rtlOne', 'rtlTwo', 'rtlThree'].map(name => (
            <Pressable
              key={name}
              onFocus={noteFocus(name)}
              style={{width: 90, height: 40, backgroundColor: '#222222'}}>
              <Text style={{color: '#ffffff'}}>{name}</Text>
            </Pressable>
          ))}
        </View>
      ) : null}

      {/* The filling list and its box. ABSOLUTELY POSITIONED, and that is not decoration:
          every focus assertion above depends on what is in the flow and where, and a 170
          tall box added to a column that already nearly fills the television would move
          rows the arrow-key checks reach for. Out of the flow it disturbs nothing, and a
          definite 300x170 is still a definite container - which is all the assertion needs,
          since a list that fills it measures 170, one that shrink-wraps three rows measures
          51 and one that collapses measures 1. At 900,140 it sits under the rtl row and
          well clear of the pointer target below.

          `rows` is reused as the data, and its three entries are what make the assertion
          sharp - and also what makes it stable, since the unmount check deletes one of them
          partway through. onLayout fires again at two rows and would still be nowhere near
          170, so the check cannot pass on a shrink-wrap whichever layout it reads.

          WHY THE STYLE IS SPELT THIS WAY, since every shorter spelling is wrong. All of
          these were measured on this host with three rows in this same 300x170 box, beside
          a bare <ScrollView> control carrying the identical style, which reported 170 in
          every row:

              {height: '100%'}                170   fills
              {flexGrow: 1, height: '100%'}   170   the flexGrow adds nothing
              {flex: 1, height: '100%'}         1   the height does NOT rescue flex: 1
              {flexGrow: 1}                    90   shrink-wraps to its rows
              {flex: 1}                         1   the collapse
              {height: 200}                   200   overflows the 170 box

          `flexBasis: 0` is the trigger, on its own and with nothing else set. `flex: 1` is
          shorthand that expands to include it, which is the whole reason `flex: 1` fails
          and `flexGrow: 1` does not - and why a broken list has to have `flex: 1` REMOVED
          rather than a height added beside it, which measures no better and reads like the
          workaround not working.

          `flexGrow: 1` looks like the answer and is not: it stops the collapse without
          ever filling anything. That is genuinely hard to see, because a content-sized
          wrapper holding more rows than fit reports the box's height exactly as a filled
          one does - so it measured 170 here AND on an Android TV emulator, and was
          believed on both, until a fixture with three rows in it came back 90.

          The outer <View> is the other half. The wrapper's flexShrink: 0 cannot be reached
          from the list at all, because the list's `style` lands on the <ScrollView> INSIDE
          the wrapper rather than on the wrapper outside it - so a list under a 40px header
          in a 170 box stays 170 and overflows by exactly the header, under every spelling
          above. A flex-sized view of the app's own negotiates what the wrapper will not.

          None of this is webOS, and that is why it is worked around rather than fixed. The
          wrapper is upstream JavaScript that Android TV runs unchanged, and it reproduces
          there identically - measured on an emulator against the same stock
          react-native-tvos@0.86.2-0, down to a hand-built <TVFocusGuideView> around a plain
          <ScrollView> with no list in it. A patch correcting it here was written and then
          reverted: it also moved the `{height: 200}` case from 200 to 342, so an app laid
          out correctly on Android TV would have rendered differently on a television
          running this port, which is a worse failure than the bug because nobody sees it
          until they compare two screens. A Storybook maintainer reached the same
          `height: '100%'` against the same wrapper in 2024 (storybookjs/react-native#568). */}
      <View style={{position: 'absolute', left: 900, top: 140, width: 300, height: 170}}>
        <FlatList
          style={{height: '100%'}}
          data={rows}
          keyExtractor={name => name}
          renderItem={({item}) => <Text style={{color: '#8a8a8a'}}>{item}</Text>}
          onLayout={noteLayout('filledList')}
        />
      </View>

      {/* The pointer check's target, absolutely positioned so that --click can be aimed at
          it by number. Yoga positions an absolute child against its parent's PADDING box,
          so this sits at 420,420 on a 1280x720 screen and the click below is at 500,450.
          It records into `clicks` rather than `presses` - see noteClick. */}
      <Pressable
        onFocus={noteFocus('covered')}
        onPress={noteClick('covered')}
        style={{position: 'absolute', left: 400, top: 400, width: 200, height: 60}}>
        <Text style={{color: '#ffffff'}}>a control the overlay covers</Text>
      </Pressable>

      <ScrollView style={{height: 80}}>
        <Text style={{color: '#8a8a8a'}}>scroll</Text>
      </ScrollView>
    </View>

    {/* The covered screen, made real. collapsable={false} so React keeps a native view for
        it - an app rolling its own overlay writes exactly that - and an opaque background
        so it hides what it covers. Its one control sits in the MIDDLE, so that every one of
        the four arrow keys has something on the screen behind it to find if the rule ever
        stops being applied to the search as well as to placement. */}
    {overlay ? (
      <View
        collapsable={false}
        // WITHOUT THIS THE POINTER CHECK BELOW WOULD PASS VACUOUSLY. Qt hit-tests by
        // stacking order, so an overlay with the default `auto` accepts the press itself
        // and nothing behind it is ever reached - the click would land on the overlay, the
        // highlight would not move, and the check would go green having tested nothing.
        // `box-none` is the shape that makes the hole real, and it is a shape apps write:
        // an overlay wrapper whose children are meant to be clickable and whose own
        // background is not.
        pointerEvents="box-none"
        style={[
          StyleSheet.absoluteFill,
          {backgroundColor: '#101820', alignItems: 'center', justifyContent: 'center'},
        ]}>
        <Pressable
          onFocus={noteFocus('overlay')}
          onPress={notePress('overlay')}
          style={{width: 300, height: 80, backgroundColor: '#2a2a2a'}}>
          <Text style={{color: '#ffffff'}}>the only reachable control</Text>
        </Pressable>
      </View>
    ) : null}
    </>
  );
}
