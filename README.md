# react-native-webos

React Native as an [out-of-tree platform](https://reactnative.dev/docs/out-of-tree-platforms)
for LG webOS TVs: Hermes and Fabric cross-compiled for the armv7 userland those TVs run,
drawing through the television's own Qt, with no Android underneath.

**Status: React Native's own new-app screen runs.** Not a sample written to flatter the
port but `@react-native/new-app-screen` - what `react-native init` generates - rendering
unmodified on a 65UP7560 (webOS 6.5.2) and navigable by remote. The same binary runs on a
2016 UH6100 on webOS 3.4.0. What is not here is any native module beyond the C++ defaults;
those need this repository and the NDK rather than the published package, and which are
missing is tracked as [issues](https://github.com/webosbrew/react-native-webos/issues).

## What is proven

| | verified on hardware, not inferred |
|---|---|
| React Native end to end | JSX -> Metro -> Hermes -> React 19 -> Fabric -> mutations |
| Mounted, on a screen | views as QQuickItems through Qt's scene graph, text measured by QTextLayout |
| The official screen | `@react-native/new-app-screen`, unmodified, driven by a remote |
| Remote control | arrows move focus, OK presses - `<Pressable>` works unchanged |
| `<Image>` `<ScrollView>` `<TextInput>` `<Video>` | decoding off the drawing thread, LG's keyboard, the hardware video plane |
| `fetch`, `WebSocket` | the TV's own Qt network stack; all 247 Autobahn cases pass |
| `Animated`, `AppState`, `Linking`, `BackHandler` | both animation drivers, SAM's lifecycle in both interface versions |
| luna-service | every webOS API, called from JavaScript, through libhelpers |
| **react-navigation** | unmodified, navigated by remote |
| Fast Refresh | an edit patches the running app, no restart |
| Measured, not assumed | startup, frame rate and footprint - `probes/` are the programs that measure them |
| React Native's own C++ tests | 146 of them, run on the TV - see `tests/` |
| **A second television** | webOS 3.4.0, five years older: renders, animates, takes the remote |

## Using it in an app

Published to **GitHub Packages**, which serves one registry per organisation and asks for a
token even when a package is public. So an app needs an `.npmrc` beside its package.json,
`GITHUB_TOKEN` being a personal access token with `read:packages`:

```
@webosbrew:registry=https://npm.pkg.github.com
//npm.pkg.github.com/:_authToken=${GITHUB_TOKEN}
```

React Native has to be **react-native-tvos**, aliased to the `react-native` name so that
every `react-native/Libraries/...` import still resolves. Not a preference: the TV focus
props this platform's native half compiles against exist only on the fork.

```json
"dependencies": {
  "@webosbrew/react-native-webos": "*",
  "react-native": "npm:react-native-tvos@0.86.2-0"
}
```

npm will then also install a *second*, stock react-native nested inside the first, and an
app with two of them dies on its first line of text. An `overrides` block prevents it, and
[scripts/check-react-native-install.js](scripts/check-react-native-install.js) prints it.

Two files of your own:

```js
// metro.config.js
const {getDefaultConfig} = require('@react-native/metro-config');
const {withWebOS} = require('@webosbrew/react-native-webos/metro-config');
module.exports = withWebOS(getDefaultConfig(__dirname));

// index.js
import '@webosbrew/react-native-webos/js/setup';
import {AppRegistry} from 'react-native';
import App from './App';
AppRegistry.registerComponent('MyApp', () => App);
```

Then package and install. **No NDK, no CMake, no Hermes**: the package carries prebuilt
runtimes, and every React Native app on this platform uses the same one.

```sh
npx react-native package-webos --id org.example.app --title "My App" --component MyApp
ares-install -d <tv> dist/org.example.app_1.0.0_arm.ipk
ares-do -d <tv> launch org.example.app
```

`--component` must match what `registerComponent` was given. `--runtime` chooses among four
prebuilt runtimes - Hermes with or without its compiler, standard or `compat`, the latter
reaching webOS 1 at the cost of `<Video>`; the trade is in
[scripts/package-webos.js](scripts/package-webos.js).

Or serve the bundle from Metro and edit while it runs:

```sh
npx react-native start
ares-do -d <tv> launch org.example.app -p devServer=<host>:8081 -p fastRefresh=true
```

`devServer` is honoured only by a developer-mode install, deliberately - see
[platform/DevServer.h](platform/DevServer.h). Every other launch parameter is the app's:
webOS deep links carry named values rather than a URL, and
[js/LaunchParameters.webos.js](js/LaunchParameters.webos.js) is how to read them.

## Building from source

Needs the [openlgtv buildroot NDK](https://github.com/openlgtv/buildroot-nc4) at
`/opt/arm-webos-linux-gnueabi_sdk-buildroot` (or set `WEBOS_SDK`), Node 20+, and CMake.

```sh
npm install            # React Native itself, and React
npm run third-party    # folly, glog, double-conversion, fmt, fast_float
npm run codegen        # the C++ React Native generates from its JavaScript specs
npm run hermes         # host compilers, then the armv7 VM (~10 minutes)

cmake -B build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=/opt/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build --target rn-example-install   # bundles, compiles, packages, installs
```

Metro runs as a build step, so no bundle is kept in the tree and none can be packaged
stale. Releases are cut with [scripts/pack-runtime.sh](scripts/pack-runtime.sh); CI is four
workflows, each saying at the top of its own file what question it answers.

Most of this project is Qt and ReactCommon with nothing webOS about it, so the same
renderer also builds for the desktop - a window, a bundle, and the remote's keys. It does
not get a vote on what works on a set; [host/main.cpp](host/main.cpp) says why.

```sh
cmake -B build-host -G Ninja -DRN_WEBOS_HOST=ON
cmake --build build-host --target rn-host
./build-host/host/rn-host --bundle build/bundle/example/bundle.webos.js
```

## Layout

```
app/         the app shell: main.cpp, and compat.cpp choosing a Qt ABI at startup
platform/    the renderer - views, text, focus, mounting, networking, luna
js/          the JavaScript half: React Native's per-platform modules, and two shims
cmake/       React Native, third-party, Hermes and packaging, as CMake
qt5/         the television's own Qt: upstream headers against firmware symbols
host/        the same renderer, on a desktop
examples/    an app per question, grouped by what they answer - see examples/README.md
probes/      what has run on a TV, kept building so it stays true
tests/       React Native's own gtest suites, wired up for this target
patches/     fixes to Hermes itself; scripts/ builds it, packages, and runs the tests
```

Not a fork of React Native: it builds React Native's own sources with React Native's own
build files, and `patches/` plus `scripts/patch-react-native.sh` are the whole patch
surface.

## License

MIT, matching React Native. See [LICENSE](LICENSE).

[NOTICE](NOTICE) is the inventory of what a shipped runtime redistributes - folly, glog,
double-conversion, fmt, fast_float, Hermes, and the NDK's `libstdc++.so.6` and
`libatomic.so.1` under GPL-3.0-or-later with the GCC Runtime Library Exception. It is
staged into every ipk, because that is where the obligation lands. Qt is not: the runtime
links against the television's own.
