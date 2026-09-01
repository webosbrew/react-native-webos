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
 */
import React from 'react';
import {
  FlatList,
  Pressable,
  ScrollView,
  Switch,
  Text,
  TextInput,
  View,
  useTVEventHandler,
} from 'react-native';

import {check, eventually, is, near, report} from './harness';

export default function App() {
  const seen = React.useRef({focus: [], keys: [], scroll: 0, layouts: {}});
  const input = React.useRef(null);
  const list = React.useRef(null);
  const target = React.useRef(null);
  const [started, setStarted] = React.useState(false);

  useTVEventHandler(event => {
    // The fork's own hook, imported from 'react-native' rather than from this platform's
    // module - which is the import an app written for a TV fork actually uses.
    seen.current.keys.push(event.eventType);
  });

  const noteFocus = name => () => seen.current.focus.push(name);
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

    check('TextInput can be focused by ref', () =>
      eventually(() => input.current, {what: 'the input ref'})
        .then(() => {
          input.current.focus();
          return eventually(() => seen.current.focus.includes('input'), {
            what: 'the input to report focus',
          });
        })
        .then(() => 'focused'),
    );

    check('requestTVFocus moves focus', () =>
      eventually(() => target.current, {what: 'the target ref'})
        .then(() => {
          target.current.requestTVFocus();
          return eventually(() => seen.current.focus.includes('target'), {
            what: 'the target to report focus',
          });
        })
        .then(() => 'focused'),
    );

    check('a list can be scrolled by command', () =>
      eventually(() => list.current, {what: 'the list ref'})
        .then(() => {
          list.current.scrollToOffset({offset: 1200, animated: false});
          return eventually(() => seen.current.scroll > 0, {what: 'the list to report a scroll'});
        })
        .then(() => near(seen.current.scroll, 1200, 2, 'offset after scrollToOffset(1200)')),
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

      <Pressable onFocus={noteFocus('button')} style={{height: 50}}>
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

      <Pressable ref={target} onFocus={noteFocus('target')} style={{height: 50}}>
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

      <ScrollView style={{height: 80}}>
        <Text style={{color: '#8a8a8a'}}>scroll</Text>
      </ScrollView>
    </View>
  );
}
