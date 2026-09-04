# apps/basic

The example the build packages as `rn-example`, so the one that has to keep working.

The smallest React Native app - one `<View>` with three coloured children - and the
scaffolding used to find out what React Native demands of a platform before it will
render.

The app's own bundle is built by the build - `cmake --build build --target rn-example-ipk`
leaves it in `build/bundle/example/`. The probe below is a separate thing, built by hand
because it is an instrument rather than something shipped:

```sh
npx react-native bundle --platform webos --dev false \
    --entry-file examples/apps/basic/index.js --bundle-output /tmp/example.bundle.js

cat examples/apps/basic/prelude.js /tmp/example.bundle.js examples/apps/basic/epilogue.js > /tmp/probe-bundle.js
ares-push -d <tv> /tmp/probe-bundle.js /media/developer/temp/hermes/probe-bundle.js
ares-do -d <tv> exec 'cd /media/developer/temp/hermes && LD_LIBRARY_PATH=$PWD/lib ./hermes -w probe-bundle.js'
```

`prelude.js` is a hand-written stand-in for the runtime: the globals `ReactInstance`,
`TurboModuleBinding`, `UIManagerBinding` and `NativeComponentRegistryBinding` install on a
real platform, each one logging what React asks of it. `epilogue.js` then does what a
platform does after evaluating a bundle - `AppRegistry.runApplication` with a Fabric
surface - and drains the microtask queue React renders in.

It is a measuring instrument, not a runtime. What it measured is the startup contract this
platform now implements:

**Globals, before a bundle will run.** `global` (Hermes has only `globalThis`, and every
`global.X` read in React Native's JavaScript fails without the alias), `RN$Bridgeless = true`
and `RN$registerCallableModule` (without which AppRegistry and the event emitters are never
reachable), `__turboModuleProxy`, `nativeFabricUIManager`,
`__nativeComponentRegistry__hasComponent`, and `console`, `setTimeout` and `queueMicrotask` -
React 19 renders *inside* a microtask, so a stubbed `queueMicrotask` means nothing ever
renders at all.

**The five TurboModules the bundle touches before it renders**, all of them C++ ones that
ship with ReactCommon: `NativePerformanceCxx`, `NativeReactNativeFeatureFlagsCxx`,
`NativeMicrotasksCxx`, `NativeDOMCxx` and `ExceptionsManager`.

**The Fabric binding, in call order**: `registerEventHandler`, `createNode`, `appendChild`,
`createChildSet`, `appendChildToSet`, `completeRoot`, plus the `cloneNode*` family for
updates.
