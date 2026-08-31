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
