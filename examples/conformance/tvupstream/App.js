/**
 * react-native-tvos' OWN TV examples, run against this platform.
 *
 * These are upstream's conformance tests for exactly the props this port implements, written
 * by people who have never seen it. That is the whole point: examples/focus/tvapi was written
 * by the same hand as the implementation, which is the weakest kind of test - it can only
 * check what its author already thought of. These can fail in ways nobody here anticipated.
 *
 * They live in the fork's monorepo rather than on npm, so they come from a checkout outside
 * this tree, resolved through the `rn-tester` alias in metro.config.js - the same route
 * examples/conformance/rntester takes. Point RN_TESTER_PATH at a checkout of
 * react-native-tvos' packages/rn-tester:
 *
 *   git clone --depth 1 --branch v0.86.2-0 --filter=blob:none --sparse \
 *       https://github.com/react-native-tvos/react-native-tvos.git tvos-src
 *   cd tvos-src && git sparse-checkout set packages/rn-tester      # 24 MB
 *
 *   RN_TESTER_PATH=.../tvos-src/packages/rn-tester npx react-native bundle \
 *       --platform webos --entry-file examples/conformance/tvupstream/index.js \
 *       --dev false --bundle-output /tmp/t.js
 *
 * NOT the whole RNTester shell, which is what examples/conformance/rntester bundles and what
 * ci.yml skips. That needs a RNTesterList.webos.js: the example registry is platform-forked
 * into .android.js and .ios.js, so a new platform has no list and the app does not resolve
 * at all. The TV examples do not need the shell - each is a plain module exporting
 * `examples: [{title, render}]` - so this renders one of them directly.
 *
 * SIX, not the seven the fork has. FocusEnterLeaveExample exists only as
 * FocusEventsExample.android.js, so there is nothing for webos to resolve; running it would
 * mean copying it, and a copy is no longer upstream's test.
 *
 * WHAT THIS FOUND, first time it was run: `import {useTVEventHandler} from 'react-native'` -
 * the canonical spelling, the one react-native-tvos documents - threw "undefined is not a
 * function". metro-config.js points Libraries/Components/TV/TVEventHandler at
 * js/TVEventHandler.webos.js, whose default export is a class with no static addListener,
 * and three modules inside the fork call it as one. This port's own examples import
 * useTVEventHandler from js/TVEventHandler.webos directly, so they exercised the named
 * export and never the module everyone else imports. That is precisely the blind spot a
 * test written by the implementation's own author cannot have.
 *
 * Each is registered as its own AppRegistry component, so a run names one with the flag
 * that already exists for choosing a surface:
 *
 *   ./build-host/host/rn-host --bundle /tmp/t.js --component TVFocusGuide --smoke 4000
 *
 * The names are the keys below. WebOSExample is registered too, at the first of them, so
 * the example still starts with no flag like every other example here.
 */
import React from 'react';
import {ScrollView, Text, View} from 'react-native';

// Required rather than imported, so that one example failing to resolve does not stop the
// others from being run at all - which is exactly the situation this is here to survey.
const EXAMPLES = {
  focusguide: () => require('rn-tester/js/examples/TVFocusGuide/TVFocusGuideExample'),
  autofocus: () => require('rn-tester/js/examples/TVFocusGuide/TVFocusGuideAutoFocusExample'),
  nextfocus: () =>
    require('rn-tester/js/examples/DirectionalNextFocus/DirectionalNextFocusExample'),
  dynamicnextfocus: () =>
    require('rn-tester/js/examples/DirectionalNextFocus/DynamicDirectionalNextFocusExample'),
  tvevent: () => require('rn-tester/js/examples/TVEventHandler/TVEventHandlerExample'),
  textscroll: () =>
    require('rn-tester/js/examples/TVTextScrollView/TVTextScrollViewExample'),
};

export {EXAMPLES};

// A failure to LOAD is reported on screen and in the log rather than thrown, because a
// module that will not resolve is a finding rather than a crash - the whole reason to run
// these is to learn which of them this platform cannot answer.
export function exampleComponent(name) {
  return function UpstreamExample() {
    let module_;
    try {
      module_ = EXAMPLES[name]();
    } catch (error) {
      const message = String(error && error.message ? error.message : error);
      console.error(`[tvupstream] ${name} did not load: ${message}`);
      return (
        <View style={{flex: 1, backgroundColor: '#111', padding: 40}}>
          <Text style={{color: '#ff6b6b', fontSize: 28}}>{name} did not load</Text>
          <Text style={{color: '#b3b3b3', fontSize: 22, marginTop: 16}}>{message}</Text>
        </View>
      );
    }

    const examples = module_.examples || [];
    return (
      <ScrollView style={{flex: 1, backgroundColor: '#111'}}>
        <Text style={{color: '#ffffff', fontSize: 30, margin: 20}}>
          {module_.title} — {examples.length} example(s)
        </Text>
        {examples.map((example, index) => (
          <View key={index} style={{margin: 20}}>
            <Text style={{color: '#8a8a8a', fontSize: 22, marginBottom: 8}}>
              {example.title}
            </Text>
            {example.render()}
          </View>
        ))}
      </ScrollView>
    );
  };
}

export default exampleComponent('focusguide');
