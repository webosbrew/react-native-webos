# react-native-webos

React Native as an [out-of-tree platform](https://reactnative.dev/docs/out-of-tree-platforms)
for LG webOS TVs: Hermes and Fabric cross-compiled for the armv7 userland those TVs run,
with no Android underneath.

**Status: React Native's own new-app screen runs.** JSX, bundled by Metro, running through
Hermes and React 19, mounted as QQuickItems on a 65UP7560 (webOS 6.5.2), with text measured
and drawn by Qt, and arrow keys moving focus between `<Pressable>`s that fire `onPress` -
none of which the app's JSX knows is happening on a television. The test of that is not a sample written to
flatter it but `@react-native/new-app-screen` - what `react-native init` generates -
rendering unmodified, images and scrolling included, navigable by remote. What exists is
`<View>`, `<Text>`, `<Image>`, `<ScrollView>`, focus and press. What does not: images, scrolling, real focus handling,
and every native module beyond the C++ defaults. [docs/PORTING.md](docs/PORTING.md) is the
honest ledger of which is which.

## What is proven

| | verified on hardware |
|---|---|
| C++20 with a shipped libstdc++ | threads, exceptions, RTTI, filesystem, charconv |
| Hermes for armv7-webos | 5.6 MB, ~37 ms VM start, async/await and spread, `.hbc` bytecode |
| JSI both directions | HostFunction, HostObject, C++ calling JS |
| Fabric | props parsed, shadow tree built, Yoga laying it out |
| React Native end to end | JSX -> Metro -> Hermes -> React 19 -> Fabric -> mutations |
| Mounted, on a screen | views as QQuickItems, painting through Qt's scene graph |
| Text | measured with QTextLayout, drawn through the scene graph |
| Remote control | arrows move focus, OK presses - `<Pressable>` works unchanged |
| The official screen | `@react-native/new-app-screen`, unmodified, driven by a remote |
| `fetch` | http and https, over the TV's own Qt network stack |
| `WebSocket` | RFC 6455 over QSslSocket, because a TV has no Qt WebSockets |
| `<TextInput>` | LG's on-screen keyboard, raised by focus rather than a tap |
| luna-service | every webOS API, called from JavaScript, through libhelpers |
| `AppState`, `Linking` | SAM's lifecycle, both interface versions, and the TV's browser |
| `WebSocket`, to the letter | all 247 Autobahn conformance cases pass |
| Fast Refresh | an edit patches the running app, no restart |
| `BackHandler` | the remote's Back pops a screen, then leaves |
| `Animated` | both drivers, the native one in C++ |
| **react-navigation** | unmodified, navigated by remote |
| Focus that settles | a pushed screen is usable without an arrow key first |
| `console` | in the TV's log, where a failure can be read |
| Measured, not assumed | 228 ms to first frame, 60 fps, 34 MB |
| `<Video>` | decoded onto the hardware plane, positioned by layout |
| React Native's own C++ tests | 146 of them, run on the TV - see docs/PORTING.md |

```jsx
<View style={{flex: 1, backgroundColor: '#101418'}}>
    {['#41cd52', '#1c242c', '#1c242c'].map((color, index) => (
        <View key={index} style={{width: 620, height: 96, marginLeft: 90,
                                  marginTop: index === 0 ? 470 : 20,
                                  backgroundColor: color}} />
    ))}
</View>
```

That is `example/index.js`, and it draws on a television: three rectangles at 90,470,
620x96, spaced 20 pixels apart.

```sh
cmake --build build --target rn-example-install   # bundles, compiles, packages, installs
ares-do -d <tv> launch org.webosbrew.rn.example
ares-do -d <tv> screenshot shot.png               # did it draw?
```

The build runs Metro itself and writes to `build/bundle/`, the way React Native's own
Gradle plugin and Xcode build phase do. There is no bundle to build by hand and none in
the source tree, because one that is built by hand is one that can be packaged stale -
which is how `example-official` once shipped a bundle sixteen hours out of date and the
new-app screen's cards quietly stopped answering the remote.

Or serve the bundle from Metro, and edit while it runs:

```sh
npx react-native start
ares-do -d <tv> launch org.webosbrew.rn.example \
    -p devServer=<host>:8081 -p fastRefresh=true
```

Saving `example/App.js` then changes the television without restarting the app. The entry
point is one line for that reason: a module that calls `AppRegistry.registerComponent` is
not a refresh boundary, and editing it reloads everything.

Getting there meant fixing Hermes: v0.17 corrupts its own GC metadata on any 32-bit target,
which surfaces as a jump to an address made of ASCII bytes.
[patches/](patches/) has the one-line fix and the reasoning.

## Getting it building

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
cmake --build build
```

To run a probe on a TV:

```sh
scripts/ship-libs.sh /tmp/stage                     # libstdc++, libhermesvm
ares-push -d <tv> build/probes/p4-fabric-layout /media/developer/temp/rnw/p4
ares-do -d <tv> exec 'cd /media/developer/temp/rnw && ./p4'
```

`libstdc++` is not optional. The NDK's GCC 14 emits calls tagged `GLIBCXX_3.4.29` and
`.31`, the newest a TV has is 6.0.25, and the loader checks version tags eagerly - so
without it the app does not start at all. Shipping the newer one is safe in the other
direction, and a TV's own Qt keeps working against it (measured, not assumed).

## Using it in an app

The package is published to **GitHub Packages** as `@webosbrew/react-native-webos`, which
serves one registry per organisation and asks for a token even when a package is public.
So an app needs an `.npmrc` beside its package.json:

```
@webosbrew:registry=https://npm.pkg.github.com
//npm.pkg.github.com/:_authToken=${GITHUB_TOKEN}
```

with `GITHUB_TOKEN` a personal access token carrying `read:packages`. Then:

```sh
npm install @webosbrew/react-native-webos
```

The JavaScript half of the platform is then a normal dependency. An app needs two files:

```js
// metro.config.js
const {getDefaultConfig} = require('@react-native/metro-config');
const {withWebOS} = require('@webosbrew/react-native-webos/metro-config');

module.exports = withWebOS(getDefaultConfig(__dirname));
```

`withWebOS` adds `webos` to Metro's platform list and answers for the per-platform modules
React Native imports by relative path - `Platform`, `Image`, `RCTNetworking`, `TextInput`,
`Alert`, `BackHandler` and the rest - plus the two packages that are shimmed rather than
ported. An existing `resolveRequest` is kept and called for anything it does not answer.

The app registers under `WebOSExample`, which is the name the shell starts:

```js
// index.js
import '@webosbrew/react-native-webos/js/setup';
import {AppRegistry} from 'react-native';
import App from './App';

AppRegistry.registerComponent('WebOSExample', () => App);
```

Alongside the usual React Native app tooling:

```sh
npm install -D @react-native-community/cli @react-native/metro-config @react-native/babel-preset
```

### Packaging it

```sh
npx react-native package-webos --id org.example.app --title "My App"
```

That is the whole build. **No NDK, no CMake, no Hermes**: the package carries a prebuilt
`runtime/` - the application binary and its three libraries - and every React Native app on
this platform uses the same one, because nothing about an app is compiled in. `rn-example`
and `rn-official` in this repository are byte-identical after strip, which is what makes
the runtime a thing that can be shipped rather than built.

The command bundles with Metro, compiles the bundle to bytecode with the `hermesc` that
`react-native` already depends on through `hermes-compiler` - prebuilt for linux64, macOS
and win64 - writes an `appinfo.json`, and calls `ares-package`. `--entry`, `--out`,
`--version`, `--icon` and `--color` are there when the defaults do not fit; `--dev`
bundles in development mode. `ares-package` from ares-cli has to be on PATH.

### Two runtimes: `--runtime full` and `--runtime lean`

The package carries the engine twice, and the difference is whether Hermes has its
compiler in it:

| | `full` (default) | `lean` |
|---|---|---|
| Hermes | `libhermesvm.so` | `libhermesvmlean.so` |
| runtime on disk | 9.8 MB | **8.1 MB** |
| example ipk | 4.57 MB | **3.92 MB** |
| resident | 29 MB | **25 MB** |
| first mounted frame | 162 ms | **154 ms** |
| runs a dev-server bundle | yes | **no** |
| `eval` / `new Function` | yes | **no** |

`lean` is Hermes without its parser, Sema, optimiser and bytecode backend - so it can only
run bytecode that was compiled ahead of time. Point it at JavaScript source and it says so
plainly, rather than misbehaving:

```
Non-JS exception: Compiling JS failed: Lean VM does not support bytecode generation
```

Which one an app gets is settled when its binary is linked, not when it runs - the two
libraries have different SONAMEs - which is why there are two prebuilt runtimes rather
than a switch. Develop against `full`, because that is the one that can talk to Metro;
ship `lean` when you are done, unless something in your bundle needs `eval`.

Then, as for any webOS app:

```sh
ares-install -d <tv> dist/org.example.app_1.0.0_arm.ipk
ares-do -d <tv> launch org.example.app
```

The app's own output lands in `/tmp/rn-app.log` on the television.

**What is not there yet.** A native module, or any third-party package with a native
component, still needs this repository and the NDK - `react_codegen_rncore` is generated
from JavaScript specs and the component registry is a link-time closure, so a JavaScript-only
app is free and anything else is a rebuild.

## Developing the renderer, without a television

Most of what this project is - the views, text layout, focus, mounting, networking - is Qt
and ReactCommon with nothing webOS about it. Of the 22 sources in `platform/`, exactly one
mentions the service bus. So there is a second target that builds the same renderer for
this machine:

```sh
cmake -B build-host -G Ninja -DRN_WEBOS_HOST=ON
cmake --build build-host --target rn-host
./build-host/host/rn-host --bundle build/bundle/example/bundle.webos.js
```

or `--dev-server 127.0.0.1:8081` to load from Metro. `--size 1280x720` sets the window,
because layout depends on it and a bug that only appears at one size is worth reaching.

It is a window, a bundle, and the remote's keys mapped to the arrow keys and Enter. There
is no lifecycle, no shell surface, no ipk, no `<Video>` - that one needs the TV's hardware
plane, and Qt Multimedia is optional here for the same reason. `platform/LunaService.host.cpp`
answers for the service bus by reporting every call rather than dropping it, because a
renderer bug and a missing luna reply should not look alike.

**The host target does not get a vote.** This desktop's Qt is 5.15 and the television's is
5.12.3, so an API that arrived in between compiles cleanly here and fails against the
firmware symbol table on the target - which is exactly what `qt5/` exists to catch. Build
the real target before believing anything.

## Layout

```
app/            main.cpp            the app shell, packaged as two ipks
example/                            a TV list - focus, press, text
example-official/                   React Native's own new-app screen, as a test
example-rntester/                   React Native's own gallery, 22 components + 40 APIs
metro-config.js                     the platform's Metro resolution, for apps to use
qt5/            CMakeLists.txt      the TV's own Qt: upstream headers, firmware symbols
cmake/          react-native.cmake  where RN is, and its two helper modules
                third-party.cmake   folly and friends, using RN's own recipes
                reactcommon.cmake   the ReactCommon subdirectory list, minus Android
                hermes.cmake        our VM, as the hermes-engine::hermesvm target
                flags.cmake         what glibc 2.12 and GCC-not-clang need
compat/         webos_compat.h      sendmmsg, MADV_HUGEPAGE - glibc 2.12's gaps
                glog_init.cpp       the Android-only target ReactCommon links anyway
patches/        hermes-*.patch      fixes to Hermes itself, applied to a fresh checkout
platform/       ReactHost           a React instance wired to a Qt window
                WebOSView           one React view, as a QQuickItem
                WebOSTextView       a <Text>, glyphs over that view
                TextLayoutManager   text measurement, replacing RN's stub
                TextSupport         AttributedString -> QTextLayout, shared by both
                KeyInput            the remote, as named keys
                Networking          fetch and XMLHttpRequest, over QNetworkAccessManager
                WebSocketModule     RFC 6455, spoken over a socket
                WebOSTextInputView  a <TextInput>, and LG's keyboard behind it
                LunaService         webOS' service bus, via the NDK's libhelpers
                ImageLoader         decoding off the thread that draws
                FocusManager        which view the remote points at
                MountingManager     mutations -> the item tree
                QtEventLoop.h       Qt's event loop as RN's message queue and timers
                ExceptionsManager   where JavaScript errors go, so failures are visible
probes/         the record of what has run on a TV, kept building so it stays true
tests/          React Native's own gtest suites, wired up for this target
scripts/        fetch-third-party, build-hermes, ship-libs, run-tests-on-tv
docs/           PORTING.md - findings, measurements, and what is still unknown
```

## Where it is going

Views are mounted as **QQuickItems**, and there is no QML engine involved: Fabric hands
over a tree of shadow views with layout already resolved, and each becomes a `QQuickItem`
painting through the scene graph from C++. Qt is on every webOS TV - LSM is itself a Qt
Quick compositor - so the renderer costs nothing to ship, while Skia would have added 15 MB
to a package that is 4.6 MB today.

Video decodes onto the hardware plane, positioned by React layout. What is left is
written down in docs/PORTING.md, honestly and in order of what it would buy.

## What this is not

Not a fork of React Native: everything above builds React Native's own sources with React
Native's own build files, and the patch surface is six items, all documented. Two packages
outside React Native are shimmed rather than ported - `react-native-screens`, which hands
routes to a native container this platform does not have, and
`react-native-safe-area-context`, whose insets on a television are genuinely zero. Both are
in `js/`, and both say why.

See [docs/PORTING.md](docs/PORTING.md) for what is measured, what is shimmed, and what is
still open.

## Releasing

The runtime cannot be built by CI - a hosted runner has neither the buildroot NDK nor a
cross-built Hermes - so a release is made by whoever has them:

```sh
cmake -B build -DRN_WEBOS_HERMES_LEAN=OFF
cmake --build build --target rn-runtime      # build/runtime
cmake -B build -DRN_WEBOS_HERMES_LEAN=ON
cmake --build build --target rn-runtime      # build/runtime-lean
scripts/pack-runtime.sh                      # dist/runtime-<version>.tar.gz, ~7 MB
gh release create v<version> dist/runtime-<version>.tar.gz
```

Switching that option changes only what the executable links, so the second build relinks
rather than recompiling - a few seconds, not another full build.

Publishing the release runs `.github/workflows/publish.yml`, which checks that the tag and
package.json agree, bundles an example to prove the resolver still works, unpacks that
runtime into the tarball, and publishes to GitHub Packages. A release without a runtime
attached fails rather than publishing a package that cannot package anything.

## License

Apache-2.0, matching React Native.
