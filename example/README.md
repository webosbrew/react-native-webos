# example

The smallest React Native app - one `<View>` with three coloured children - and the
scaffolding used to find out what React Native demands of a platform before it will
render.

```sh
npx react-native bundle --platform webos --dev false \
    --entry-file example/index.js --bundle-output example/bundle.webos.js

cat example/prelude.js example/bundle.webos.js example/epilogue.js > example/probe-bundle.js
ares-push -d <tv> example/probe-bundle.js /media/developer/temp/hermes/probe-bundle.js
ares-do -d <tv> exec 'cd /media/developer/temp/hermes && LD_LIBRARY_PATH=$PWD/lib ./hermes -w probe-bundle.js'
```

`prelude.js` is a hand-written stand-in for the runtime: the globals `ReactInstance`,
`TurboModuleBinding`, `UIManagerBinding` and `NativeComponentRegistryBinding` install on a
real platform, each one logging what React asks of it. `epilogue.js` then does what a
platform does after evaluating a bundle - `AppRegistry.runApplication` with a Fabric
surface - and drains the microtask queue React renders in.

It is a measuring instrument, not a runtime. What it measured is written down in
[../docs/PORTING.md](../docs/PORTING.md).
