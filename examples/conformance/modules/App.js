/**
 * That a native module an app ships as a .so is loaded, checked, and reachable from
 * JavaScript - and that the ones which must not load, do not.
 *
 * WHAT THE MEASUREMENT IS, AND WHY IT IS NOT A CONSTANT. `whoAnswered()` returns the path of
 * the file the code answering it lives in, which the module obtains by asking dladdr about
 * the address of the function that is running (probes/module-probe.cpp). A method returning
 * 42 would prove nothing: a stub compiled into rn-app, a JavaScript shim, or the loader
 * answering on the module's behalf would all return 42 just as convincingly. A path ending
 * in `probe.so` can only be produced by code the dynamic loader mapped out of probe.so,
 * because dladdr resolves an address against the segments that are actually loaded.
 *
 * That is also the only end-to-end test of the EXPORT SURFACE, which is the part of this
 * design most likely to be wrong. React Native's TurboModule core is a CMake OBJECT library,
 * so TurboModule's constructor is linked into rn-app and exists in no shared library at all -
 * `nm -D probe.so` lists exactly one undefined React Native symbol and that is it. If the
 * executable is linked without --export-dynamic, dlopen fails with an undefined reference to
 * a function that is demonstrably inside the binary doing the loading, and every check below
 * fails at once. See cmake/NativeModule.cmake.
 *
 * THE INSTRUMENTS (probes/CMakeLists.txt). The first three are one source built three times,
 * because what differs between them is a name and a sidecar and not any code:
 *
 *   probe.so    honest sidecar, ordinary name           must load and answer
 *   stale.so    sidecar claiming react-native 0.72.0    must be refused BEFORE dlopen
 *   shadow.so   honest sidecar, claims WebOSNetInfo     must load and be refused the name
 *   base.so     written against the base class          must load, convert, and resolve
 *
 * The two refusals are the half that a mechanism usually gets wrong, because a refusal path
 * that has never been taken is a refusal path that does not work. stale.so exercises the
 * check that matters most: dlopen runs a module's static constructors before it returns, so
 * the sidecar - read first, off the filesystem - is the ONLY check that can decline without
 * having executed the module's code. shadow.so exercises the other kind: a module that is
 * perfectly compatible and simply must not be allowed to be NetInfo.
 *
 * base.so is a different question, and the last three checks below are it: not whether the
 * loader works, which the first three instruments settle, but whether
 * include/react-native-webos/Module.h is enough to write a module WITH. Arguments and a
 * return value converted by react/bridging, a property that is a value, and a promise
 * resolved from a worker thread - which is also the only end-to-end check that
 * cmake/module-exports.map exports what AsyncPromise reaches.
 *
 * AND THAT THE APP STARTS ANYWAY. Two of the four modules are refused during startup, and
 * the suite running at all is the assertion: if a refusal aborted the load, nothing here
 * would print. The explicit check below says so out loud so that the property is named
 * rather than inferred from the absence of a crash.
 *
 * Run with the modules directory pointed at, which is what an ipk's lib/modules/ would be:
 *
 *   cmake --build build-host --target rn-host rn-module-probes
 *   npx metro build examples/conformance/modules/index.js --platform webos \
 *       --out /tmp/modules.js --dev true
 *   QT_QPA_PLATFORM=offscreen ./build-host/host/rn-host \
 *       --modules build-host/modules --bundle /tmp/modules.js --smoke 8000
 */
import React from 'react';
import {Text, View} from 'react-native';
import {TurboModuleRegistry} from 'react-native';
import {check, is, report} from '../behaviour/harness';

// What the loader is expected to have registered, and what it is expected to have refused.
const PROBE = 'RNWebOSModuleProbe';
// The one written against include/react-native-webos/Module.h rather than against a raw
// methodMap_ - probes/module-base.cpp, which is also the shape a module author is offered.
const BASE = 'RNWebOSModuleBase';
const STALE = 'RNWebOSModuleStale';
// platform/NetInfo.h's own name, because shadowing an invented name would test nothing.
const NETINFO = 'WebOSNetInfo';

export default function App() {
  React.useEffect(() => {
    const probe = TurboModuleRegistry.get(PROBE);

    check('a module shipped as a .so is registered', () => {
      if (!probe) {
        throw new Error(
          `TurboModuleRegistry.get('${PROBE}') is null - was rn-host given --modules, ` +
            'and did the .so load? A dlopen refusal is logged as [modules] refusing.',
        );
      }
      return `${PROBE} answers`;
    });

    // The one that cannot have come from anywhere else.
    check('the call reached code inside the .so', () => {
      const answer = probe.whoAnswered();
      if (typeof answer !== 'string') {
        throw new Error(`whoAnswered() returned ${typeof answer}, not a string`);
      }
      // `<path>/probe.so#<n>+teardown`. The path is dladdr's, the counter is state the
      // module owns, and the suffix says RNRegistrar::onRuntimeTeardown took a callback.
      const [file, rest] = answer.split('#');
      if (!file.endsWith('/probe.so')) {
        throw new Error(
          `the code that answered lives in ${file}, not in a probe.so - so the method ` +
            'did not cross the plugin boundary',
        );
      }
      if (!rest.startsWith('1')) {
        throw new Error(`first call reported call number ${rest}, expected 1`);
      }
      if (!rest.includes('+teardown')) {
        throw new Error('the module was never offered onRuntimeTeardown');
      }
      return answer;
    });

    // The same object twice, not a fresh one per lookup. That is the defect c153bb3 fixed
    // for the runtime's own modules, and a plugin has to inherit the fix rather than
    // rediscover it - a module that lost its state between calls would be useless for
    // exactly the things a native module is written for.
    check('the runtime keeps one instance of the module', () => {
      const again = TurboModuleRegistry.get(PROBE).whoAnswered();
      const count = again.split('#')[1];
      if (!count.startsWith('2')) {
        throw new Error(
          `the second call reported call number ${count}; a new instance per lookup would ` +
            'report 1 for ever',
        );
      }
      return again;
    });

    // RNRegistrar::appDir, which is how a module finds the files it ships beside the app.
    check('the registrar handed the module the app directory', () => {
      const dir = probe.appDir();
      if (typeof dir !== 'string' || dir.length === 0) {
        throw new Error(`appDir() returned ${JSON.stringify(dir)}`);
      }
      return dir;
    });

    // REFUSAL 1: the sidecar. stale.so is byte for byte probe.so; only its .json differs,
    // and it claims a React Native this runtime is not. It must never have been opened.
    check('a module whose sidecar names another React Native is refused', () => {
      const stale = TurboModuleRegistry.get(STALE);
      if (stale) {
        throw new Error(
          `${STALE} registered despite a sidecar claiming react-native 0.72.0 - the check ` +
            'that runs before dlopen did not run, or did not refuse',
        );
      }
      return `${STALE} is absent, as it must be`;
    });

    // REFUSAL 2: the name. shadow.so is compatible and loads; what it must not do is
    // become NetInfo. The discriminator is behavioural rather than a log line: the real
    // module has getStatus, the instrument has whoAnswered, and neither has the other's.
    check('a module may not take a name the runtime serves', () => {
      const netInfo = TurboModuleRegistry.get(NETINFO);
      if (!netInfo) {
        throw new Error(`${NETINFO} is missing entirely - the shadow module displaced it`);
      }
      if (typeof netInfo.whoAnswered !== 'undefined') {
        throw new Error(
          `${NETINFO} answers whoAnswered(), so the plugin shadowed the platform's own ` +
            'module rather than being refused',
        );
      }
      if (typeof netInfo.getStatus !== 'function') {
        throw new Error(`${NETINFO} has no getStatus - this is not platform/NetInfo.cpp`);
      }
      return 'the platform module kept its name';
    });

    // --- the base class ---------------------------------------------------------------
    //
    // A module written as a class, with react/bridging converting what crosses. The three
    // checks below are the three things a raw methodMap_ module cannot show: that an
    // argument arrives converted, that a value property is a value, and that a promise
    // resolved from another thread reaches JavaScript.

    const base = TurboModuleRegistry.get(BASE);

    // ARGUMENTS AND A RETURN VALUE. Nothing in probes/module-base.cpp reads a jsi::Value or
    // builds a jsi::String: it takes (std::string, double) and returns std::string, and the
    // conversion in both directions is the base class's. A wrong count, a wrong order or a
    // wrong type would show up here as the wrong string rather than as a crash.
    check('a base-class method converts its arguments and its result', () => {
      if (!base) {
        throw new Error(
          `TurboModuleRegistry.get('${BASE}') is null - build rn-module-base and point ` +
            'rn-host at the directory it staged base.so in',
        );
      }
      const answer = base.repeat('ab', 3);
      const [text, file] = String(answer).split('@');
      if (text !== 'ababab') {
        throw new Error(`repeat('ab', 3) returned ${JSON.stringify(text)}, not 'ababab'`);
      }
      // The second parameter is a std::optional, so leaving it out is legal rather than a
      // thrown "Expected argument in position 1 to be passed" - which is what a generated
      // spec does, and what this deliberately does not.
      const once = String(base.repeat('ab')).split('@')[0];
      if (once !== 'ab') {
        throw new Error(`repeat('ab') returned ${JSON.stringify(once)}, not 'ab'`);
      }
      // The same proof the probe uses: this can only have been produced inside base.so.
      if (!file || !file.endsWith('/base.so')) {
        throw new Error(`repeat answered from ${file}, not from a base.so`);
      }
      return answer;
    });

    // A VALUE, NOT A FUNCTION. platform/NetInfo.cpp's `subscribed` needs this and is read
    // exactly this way - `!Native.subscribed` - so a property that came back as a function
    // would be truthy and the JavaScript would silently take the wrong branch.
    check('a base-class property reads as a value', () => {
      if (typeof base.base === 'function') {
        throw new Error('the property came back as a function, so it was registered as one');
      }
      if (typeof base.base !== 'string' || !base.base.endsWith('/base.so')) {
        throw new Error(`the property is ${JSON.stringify(base.base)}`);
      }
      return base.base;
    });

    // A PROMISE RESOLVED FROM A WORKER THREAD, which is the shape of every module that does
    // real work, and the only end-to-end check of whether cmake/module-exports.map covers
    // AsyncPromise: it reaches LongLivedObjectCollection, which lives in the executable, and
    // a missing pattern there is a dlopen failure rather than a wrong answer.
    check('a base-class promise resolves from another thread', () =>
      base.answerLater('later').then(answer => {
        const [text, file] = String(answer).split('@');
        if (text !== 'later') {
          throw new Error(`answerLater resolved with ${JSON.stringify(text)}`);
        }
        if (!file || !file.endsWith('/base.so')) {
          throw new Error(`answerLater answered from ${file}, not from a base.so`);
        }
        return answer;
      }),
    );

    // Named rather than inferred: two of the three modules were refused during startup, and
    // the app is running. A loader that treated a bad module as fatal would have taken the
    // whole app down before React ever rendered, and no check above would have printed.
    check('two refusals did not stop the app starting', () =>
      is(typeof probe.whoAnswered, 'function', 'the app is running and JavaScript works'),
    );

    report();
  }, []);

  return (
    <View style={{flex: 1, backgroundColor: '#101014', padding: 40}}>
      <Text style={{color: '#e6e6e6', fontSize: 32}}>native modules</Text>
    </View>
  );
}
