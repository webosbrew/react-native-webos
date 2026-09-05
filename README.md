# react-native-webos

React Native as an [out-of-tree platform](https://reactnative.dev/docs/out-of-tree-platforms)
for LG webOS TVs: Hermes and Fabric cross-compiled for the armv7 userland those TVs run,
with no Android underneath.

**Status: React Native's own new-app screen runs.** JSX, bundled by Metro, running through
Hermes and React 19, mounted as QQuickItems on a 65UP7560 (webOS 6.5.2), with text measured
and drawn by Qt, and arrow keys moving focus between `<Pressable>`s that fire `onPress` -
none of which the app's JSX knows is happening on a television. The same binary also runs
on a 2016 UH6100 on webOS 3.4.0, which is what the compatibility work below is for. The test of that is not a sample written to
flatter it but `@react-native/new-app-screen` - what `react-native init` generates -
rendering unmodified, images and scrolling included, navigable by remote. What exists is
`<View>`, `<Text>`, `<Image>`, `<ScrollView>`, focus and press. What does not: images, scrolling, real focus handling,
and every native module beyond the C++ defaults. Which is which is tracked as
[issues](https://github.com/webosbrew/react-native-webos/issues), where a gap can be closed
when it is closed rather than going stale in a document.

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
| React Native's own C++ tests | 146 of them, run on the TV - see `tests/` |
| **A second television** | webOS 3.4.0, five years older: renders, animates, takes the remote |

```jsx
<View style={{flex: 1, backgroundColor: '#101418'}}>
    {['#41cd52', '#1c242c', '#1c242c'].map((color, index) => (
        <View key={index} style={{width: 620, height: 96, marginLeft: 90,
                                  marginTop: index === 0 ? 470 : 20,
                                  backgroundColor: color}} />
    ))}
</View>
```

That is `examples/apps/basic/index.js`, and it draws on a television: three rectangles at 90,470,
620x96, spaced 20 pixels apart.

```sh
cmake --build build --target rn-example-install   # bundles, compiles, packages, installs
ares-do -d <tv> launch org.webosbrew.rn.example
ares-do -d <tv> screenshot shot.png               # did it draw?
```

The build runs Metro itself and writes to `build/bundle/`, the way React Native's own
Gradle plugin and Xcode build phase do. There is no bundle to build by hand and none in
the source tree, because one that is built by hand is one that can be packaged stale -
which is how `examples/apps/official` once shipped a bundle sixteen hours out of date and the
new-app screen's cards quietly stopped answering the remote.

Or serve the bundle from Metro, and edit while it runs:

```sh
npx react-native start
ares-do -d <tv> launch org.webosbrew.rn.example \
    -p devServer=<host>:8081 -p fastRefresh=true
```

`devServer` is honoured only by a developer-mode install - one under
`/media/developer/apps`, which is where `ares-install` puts an ipk. A store or preloaded
app ignores the parameter and loads its packaged bundle, because anything on a set that
can drive SAM could otherwise name a host and have its JavaScript run with the whole
platform behind it (issue #55). `RN_WEBOS_DEV_SERVER` in the environment is not gated:
nothing can put a variable into another app's environment.

Saving `examples/apps/basic/App.js` then changes the television without restarting the app. The entry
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
npm install '@webosbrew/react-native-webos'
```

**React Native has to be react-native-tvos**, installed under the `react-native` name:

```json
{
  "dependencies": {
    "react-native": "npm:react-native-tvos@0.86.2-0"
  }
}
```

This is the fork's own documented usage, and it is an alias rather than a rename: every
`react-native/Libraries/...` import, every Metro redirect and every CMake path keeps
working, because what lands in `node_modules/react-native` really is called that.

It is not optional, and it is not a preference. The TV props an app writes on a
television - `nextFocusUp` and its three siblings, `hasTVPreferredFocus`, `trapFocus*`,
`isTVSelectable`, and the ScrollView focus-scroll props - live on the fork's copy of
ReactCommon's prop structs and nowhere else. Without them this platform's native half does
not compile, so `peerDependencies` names the fork exactly: an install against stock
react-native is refused with ERESOLVE rather than accepted and then failing at build time.

The version is pinned rather than ranged on purpose. Every release the fork publishes is a
semver prerelease (`-0`, `-1`, `-0rc3`), which no caret or `>=` range matches in a way
anyone can predict from reading it; and the version decides which Hermes this port builds,
because the bytecode the prebuilt compiler emits and the bytecode the VM reads have to be
the same.

One more entry is needed, and leaving it out breaks the app at runtime rather than at
install:

```json
{
  "overrides": {
    "react-native": "npm:react-native-tvos@0.86.2-0",
    "@react-native-tvos/virtualized-lists": {
      "react-native": "npm:react-native-tvos@0.86.2-0"
    }
  }
}
```

The fork's own `@react-native-tvos/virtualized-lists` peer-depends on **stock**
`react-native@0.86.2`, which the fork installed above can never satisfy - a prerelease does
not match a plain version. npm resolves that the way it resolves any unsatisfiable peer: it
installs a second, stock react-native nested inside the first. Both copies then load, and
React Native's view-config registry exists twice - `<Text>` registers `RCTText` into one
copy while the renderer looks it up in the other, and the app dies on its first line of
text with "View config getter callback for component `RCTText` must be a function
(received `undefined`)". Nothing in that message points at a duplicated package.

The override is what keeps there being one react-native. After changing it, delete
`node_modules` and `package-lock.json` and install again - npm does not prune a nested copy
it has already placed, so an incremental install will leave the problem in place and the
error with it.

You do not have to remember any of this. `withWebOS` checks the installed tree every time
Metro starts, and the packager checks again before it writes an ipk; either will print what
is wrong, which copy is the extra one, and the exact `overrides` block to paste. It warns
rather than refuses - an unusual but correct layout, a monorepo or pnpm, should not be
stopped from bundling by a guess made from a directory tree.

`Platform` answers two flags here: **`Platform.isTV`** is true, because this is a ten-foot
device driven by a remote and a great deal of React Native's own JavaScript branches on it,
and **`Platform.isWebOS`** is true for the narrower questions where the make of the
television actually matters - a luna call, an LG key code, a Qt-version workaround.

There is deliberately no `Platform.isTVOS`, even though react-native-tvos defines it and an
app ported from Apple TV may check it. This is not tvOS, and answering true would buy a few
working branches before sending the app down a path that expects UIKit, Apple's focus
engine and Apple's parallax - none of which exist here, and all of which fail further from
the cause than an honest `undefined` does. An app that means "a television" wants `isTV`;
one that means "an Apple TV" is asking something whose right answer is no.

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

The app registers under whatever name it likes, and tells the packager that name with
`--component`, which writes it into appinfo.json as `rnComponent` for the runtime to start:

```js
// index.js
import '@webosbrew/react-native-webos/js/setup';
import {AppRegistry} from 'react-native';
import App from './App';

AppRegistry.registerComponent('MyApp', () => App);
```

Alongside the usual React Native app tooling:

```sh
npm install -D @react-native-community/cli @react-native/metro-config @react-native/babel-preset
```

### Deep linking: what a launch carries

A television app is launched with parameters far more often than it is opened from its own
tile - from the launcher, from a voice command, from a notification, from another app. The
application manager carries them as a JSON object, and the way to send one by hand is
`-p`:

```sh
ares-launch -d <tv> org.example.app -p contentId=12345 -p mode=play
```

(`ares-do -d <tv> launch org.example.app -p contentId=12345` is the same thing through the
other tool.) React Native's usual answer for this, `Linking.getInitialURL()`, is not the
answer here: webOS carries named parameters rather than a URL, and inventing a URL to wrap
them in would only mean taking it apart again. The object arrives as it was sent.

There are two ways to read it, because apps are written both ways.

**As props on the root component**, which the platform sets before the surface starts -
the same thing Android does with `getLaunchOptions` and iOS with `initialProperties`, so an
app that already reads its root props needs nothing from this platform:

```js
// index.js
AppRegistry.registerComponent('MyApp', () => App);

// App.js
export default function App({contentId, mode}) {
    // contentId === '12345' for the launch above, and undefined for a launch that carried
    // nothing. `rootTag` is React Native's own and is always there.
}
```

**Or imperatively**, for the far more common app whose root component takes no props and
whose navigation decision is made five files away:

```js
import {
    getLaunchParameters,
    addRelaunchListener,
} from '@webosbrew/react-native-webos/js/LaunchParameters.webos';

const {contentId} = getLaunchParameters();
```

`getLaunchParameters()` answers `{}` when the launch carried nothing - never null, so
reading a key off it needs no guard.

**Types are the launcher's, not the platform's.** Nothing coerces on the way in, so
`ares-launch -p contentId=12345` arrives as the string `'12345'` - `-p` encodes strings -
while a launch made through luna with real JSON types keeps them:

```sh
ares-do -d <tv> luna 'luna://com.webos.applicationManager/launch' \
    '{"id":"org.example.app","params":{"contentId":12345,"ready":true}}'
```

reaches JavaScript as `12345` and `true`. Measured on a webOS 3.4.0 set. If the same deep
link can arrive from both, compare loosely or coerce.

An app that is **already running** is not started again for a second deep link: the
application manager wakes it and says what it was asked for. That arrives as a relaunch,
which the same module wraps, with a subscription shaped like every other React Native event
API:

```js
useEffect(() => addRelaunchListener(({contentId}) => {
    if (contentId != null) {
        navigate(contentId);
    }
}).remove, []);
```

The listener is called for every relaunch, with `{}` when that relaunch carried no
parameters - being brought back to the foreground is a thing an app may want to know about
on its own. Parameters that do arrive replace what `getLaunchParameters()` answers; ones
that do not, do not, because "nothing was said" is not "forget what was said". The root
component's props are the ones the app was *launched* with and are left alone, as initial
props are on every other platform.

Three names in that object belong to the development loop rather than to the app -
`devServer`, `bundleEntry` and `fastRefresh`, which decide where the bundle comes from -
so an app is better off not using those three names for its own purposes. Everything else is
the app's.

Off a television, `rn-host` can invent a launch:

```sh
./build-host/host/rn-host --bundle build/bundle/example/bundle.webos.js \
    --launch-param contentId=12345 --launch-param mode=play
```

`--launch-params '<json>'` passes a whole payload verbatim instead, which is how the flat
shape older firmware sends can be exercised on a desktop - webOS 3 puts the parameters
beside the application manager's own fields rather than nesting them under `parameters`,
and the runtime normalises both to the same object.

### Packaging it

```sh
npx react-native package-webos --id org.example.app --title "My App" --component MyApp
```

`--component` must match the name passed to `registerComponent`. It defaults to
`WebOSExample`, which is this repository's example - so an app that registers under its own
name and omits the flag starts nothing, and says so:

```
"WebOSExample" has not been registered.
This runtime starts the component named by "rnComponent" in appinfo.json, which
package-webos writes from --component (default "WebOSExample").
Registered in this bundle: "MyApp".
Either repackage with --component MyApp, or register "WebOSExample".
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

The app's own output goes to the television's system log, the same place every other
webOS component logs, under the msgid of the source file that wrote it:

```sh
ares-shell -d <tv> -r "grep rn-app /var/log/messages"
```

Set `RN_WEBOS_LOG=<path>` if you would rather have the whole stream in a file to pull off
the set; nothing is written to `/tmp` unless you ask for it.

**What is not there yet.** A native module, or any third-party package with a native
component, still needs this repository and the NDK - `react_codegen_rncore` is generated
from JavaScript specs and the component registry is a link-time closure, so a JavaScript-only
app is free and anything else is a rebuild.

### And two more: `--runtime compat`

The other axis is which televisions, and it exists because of one library.

| | standard | `compat` |
|---|---|---|
| runs on | webOS 2.2.3 and up | **webOS 1 and up** |
| `<Video>` | yes | **no** |
| runtime on disk | 10 MB (`lean` 8.3 MB) | 11 MB (`compat-lean` 9.0 MB) |

webOS 1 runs a Qt built with `qreal=float` and everything since runs `qreal=double`, which
changes the size of `QRectF`, `QPointF` and `QSizeF`. That is an ABI rather than an API, so
one compilation cannot serve both: the compat runtime carries the Qt-facing layer twice,
sealed so neither copy can see the other's symbols, and picks at startup by asking the
installed libQt5Quick which it is. `app/compat.cpp` is that decision, and its header
comment is the long version: the probe reads `QQuickItem::setX`'s mangled name, where `d` is
double and `f` is float, because that is the fact itself rather than a guess from `qVersion()`
about how each vendor configured each build.

`<Video>` is the price, and not a choice. An executable has one `DT_NEEDED` list, it is
resolved before the program starts, and webOS 1 ships no `libQt5Multimedia` - so a binary
that names it cannot start there at all. An app built on the compat runtime sees
`__webosCapabilities.video === false`, and `<Video>` keeps its place in the layout and calls
`onError` once rather than leaving a blank rectangle.

Most apps want the standard runtime. Reach for `compat` when 2014-2015 sets matter more
than video.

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
examples/       apps/               whole apps: basic, navigation, official
                focus/              the remote: nextFocus*, trapFocus*, hasTVPreferredFocus
                rendering/          blend, blur, border, clip, iso, outline
                defaults/           what a control looks like unstyled: bare, alert, compare
                conformance/        surface (RN's public API), rntester (RN's own gallery)
                text/  media/       richtext; video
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
```

## Where it is going

Views are mounted as **QQuickItems**, and there is no QML engine involved: Fabric hands
over a tree of shadow views with layout already resolved, and each becomes a `QQuickItem`
painting through the scene graph from C++. Qt is on every webOS TV - LSM is itself a Qt
Quick compositor - so the renderer costs nothing to ship, while Skia would have added 15 MB
to a package that is 4.6 MB today.

Video decodes onto the hardware plane, positioned by React layout. What is left is
[filed](https://github.com/webosbrew/react-native-webos/issues), each with what it would buy
and what it would cost.

## What this is not

Not a fork of React Native: everything above builds React Native's own sources with React
Native's own build files, and the patch surface is six items, all documented. Two packages
outside React Native are shimmed rather than ported - `react-native-screens`, which hands
routes to a native container this platform does not have, and
`react-native-safe-area-context`, whose insets on a television are genuinely zero. Both are
in `js/`, and both say why.

It is also not a place where React Native's bugs get fixed behind React Native's back.
`VirtualizedList` wraps its scroll component in a `<TVFocusGuideView>` on every TV
platform, and that wrapper is content-sized - `{minWidth: 1, minHeight: 1}`, no flex, and
so it neither grows nor shrinks. A `<FlatList style={{flex: 1}}>` therefore lays out one
pixel tall, and a `<FlatList style={{height: 200}}>` overflows a shorter parent instead of
clamping to it. It was measured here, and then measured again on an Android TV emulator
running the same stock `react-native-tvos@0.86.2-0`, where it reproduces identically:
300x1 for `flex: 1` where a bare `<ScrollView>` carrying the same style is 300x170, and
the same numbers again from a hand-built `<TVFocusGuideView><ScrollView/></TVFocusGuideView>`
with no list in it at all. The wrapper is the whole cause; nothing on Android compensates.

A patch that corrected it here was written, verified against a conformance check, and then
reverted deliberately. Fixing it locally also moved the explicit-height case from 200 to
342, which means an app laid out correctly on Android TV would have rendered differently
on a television running this - a deviation that is worse than the bug, because it is
invisible until somebody compares two screens. A port whose lists lay out better than
every other TV platform's is a port that is lying about what it is. The fix belongs
upstream in react-native-tvos; until it lands, this behaves the way every other TV
platform behaves.

What an app should write instead was measured the same way, and the obvious answer is a
trap. `flexBasis: 0` is the actual trigger - `flex: 1` is shorthand that expands to include
it, which is why `flex: 1` collapses and why `flexGrow: 1` does not - but `flexGrow: 1`
only stops the collapse, it never fills anything. The wrapper is content-sized, and a
content-sized box holding more rows than it has room for reports its parent's height for
the same reason a filled one does. In a 170 box, a `flexGrow: 1` list measures 170 with
twenty rows in it and 90 with three, while the bare `<ScrollView>` control is 170 both
times: it is right for exactly as long as the list is longer than the screen. That is also
how the trap survived being measured on two platforms - both runs used a list taller than
its box, so both saw the collapse and neither saw the difference between filling and
shrink-wrapping. `height: '100%'` measures 170 either way, which is what `flex: 1` was
asking for, and is what a Storybook maintainer arrived at independently against this same
wrapper in 2024 (storybookjs/react-native#568).

`flex: 1` has to be REMOVED rather than supplemented, which is the trap inside the trap:
`{flex: 1, height: '100%'}` measures 1 in that same box, because the height does not
override the `flexBasis: 0` the shorthand brought with it. So the repair to a list that is
already broken is a substitution, not an addition - and anyone who tries it the other way
round measures no improvement and concludes the workaround does not work. `flexGrow: 1`
alongside the height is merely redundant: `{flexGrow: 1, height: '100%'}` measures 170,
exactly as the height does on its own.

The other half of the wrapper is its `flexShrink: 0`, and nothing written on the list can
reach it, because the list's `style` prop lands on the `<ScrollView>` inside the wrapper
rather than on the wrapper outside it. A list under a 40px header in a 170 box therefore
stays 170 and overflows by exactly the header, under every spelling - which is the same
defect as the `height: 200` one above, seen from the other side. What an app can write is
its own flex-sized view around the list, which negotiates with the header the way the
wrapper will not; the list then fills that view and measures 130 whether it holds three
rows or twenty. So the shape that survives both halves is a `flex: 1` view of your own with
`height: '100%'` on the list inside it, and it needs nothing from this platform - the cause
is upstream JavaScript that Android TV runs unchanged.

`examples/conformance/behaviour` holds that as an assertion, with three rows rather than
thirty deliberately: a list long enough to overflow its box passes under `flexGrow: 1` too,
so a check written the comfortable way would have gone green over the trap. It asserts the
workaround and not the defect, so the day react-native-tvos fixes the wrapper it stays
true rather than becoming a test that demands the bug back.

What is measured and what is shimmed is said in the code that does it; what is still open
is an [issue](https://github.com/webosbrew/react-native-webos/issues).

## Releasing

A release is made by whoever has the NDK and a cross-built Hermes. CI can build both now -
see below - but the runtime that ships is built here, so that what is published is what was
tested rather than something a runner assembled from a different clang:

```sh
cmake -B build -DRN_WEBOS_HERMES_LEAN=OFF
cmake --build build --target rn-runtime rn-runtime-compat
cmake -B build -DRN_WEBOS_HERMES_LEAN=ON
cmake --build build --target rn-runtime rn-runtime-compat
scripts/pack-runtime.sh                      # dist/runtime-<version>.tar.gz, ~16 MB
gh release create v<version> dist/runtime-<version>.tar.gz
```

Four runtimes: full and lean, each standard and compat. `pack-runtime.sh` refuses to pack
unless all four are there and no two are the same binary - a lean configure that did not
take used to be invisible until an app was 1.8 MB larger than it should be. It also
assembles each one into an ipk the way a consumer would and verifies it against LG's
firmware dumps, so a runtime that cannot start on the televisions it claims never leaves
this machine.

Switching that option changes only what the executable links, so the second build relinks
rather than recompiling - a few seconds, not another full build.

Publishing the release runs `.github/workflows/publish.yml`, which checks that the tag and
package.json agree, bundles an example to prove the resolver still works, unpacks that
runtime into the tarball, verifies every runtime in it against the firmware dumps, and
publishes to GitHub Packages. A release without a runtime attached fails rather than
publishing a package that cannot package anything.

## Continuous integration

Three workflows, split by what they can answer and what it costs:

| | when | what it proves |
|---|---|---|
| `ci.yml` | every push, ~2 min | the platform still resolves, every example still bundles, the release tooling still parses |
| `build.yml` | every push | the native half cross-compiles, and both products can start on the televisions they claim |
| `publish.yml` | a release | what is about to be published can start on them too |

`build.yml` is the one that matters and the one that costs: it cross-compiles ReactCommon,
Hermes and three copies of the Qt layer, then runs the same `-verify` targets this
repository runs locally, against LG's firmware symbol dumps. A commit that reaches for a Qt
symbol newer than the floor, or that breaks the sealing between the two ABI halves, fails on
the commit that did it rather than at release. It ends by packaging what a *consumer*
assembles and verifying that too - the runtime and this repository's own ipks are not the
same file, and the difference is where a missing `libatomic.so.1` hid for as long as the
runtime existed.

Nothing expensive is rebuilt without reason: the NDK is cached on its release tag, Hermes on
the script and patches that produce it, the C++ on ccache. Each is saved the moment it
exists rather than at the end of the job, because a job that fails saves nothing - which
cost two Hermes builds before it was noticed.

`ci.yml` also carries a weekly job that verifies the *published* runtimes against today's
dumps. It is the only check here that can go red without a change to this repository: LG
ships a webOS release, the toolbox gains a dump for it, and a binary that was fine against
every set that existed may need something the new one does not export.

To run any of them locally instead of pushing:

```sh
gh extension install nektos/gh-act
gh act -l                       # what would run
gh act -n -j native             # dry run: wiring, not work
gh act -j javascript            # actually run the fast one
```

## License

MIT, matching React Native - which has been MIT since Meta relicensed it from BSD+Patents
in 2017. See [LICENSE](LICENSE).

The runtime shipped in an ipk carries other people's code, and [NOTICE](NOTICE) is the
inventory: folly under Apache-2.0, glog and double-conversion under BSD-3-Clause, fmt and
fast_float under MIT, React Native and Hermes under MIT, and the NDK's `libstdc++.so.6` and
`libatomic.so.1` under GPL-3.0-or-later with the GCC Runtime Library Exception. NOTICE is
staged into every ipk, because that is where the obligation actually lands - Apache-2.0
4(a) is about whoever receives the binary, not whoever reads this file. Qt is not in there:
the runtime links against the television's own.
