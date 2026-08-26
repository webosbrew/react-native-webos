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
npx react-native bundle --platform webos --dev false \
    --entry-file example/index.js --bundle-output example/bundle.webos.js
cmake --build build --target rn-example-install
ares-do -d <tv> launch org.webosbrew.rn.example
ares-do -d <tv> screenshot shot.png          # did it draw?
```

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

## Layout

```
app/            main.cpp            the app shell, packaged as two ipks
example/                            a TV list - focus, press, text
example-official/                   React Native's own new-app screen, as a test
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
to a package that is 4.8 MB today.

Next: video, the remaining components, and measurements.

## What this is not

Not a fork of React Native: everything above builds React Native's own sources with React
Native's own build files, and the patch surface is six items, all documented. Two packages
outside React Native are shimmed rather than ported - `react-native-screens`, which hands
routes to a native container this platform does not have, and
`react-native-safe-area-context`, whose insets on a television are genuinely zero. Both are
in `js/`, and both say why.

Still missing: video, which is the reason TV apps exist; the components an app assumes are
there beyond `<View>`, `<Text>`, `<Image>`, `<ScrollView>` and `<TextInput>`; and any
measurement of how fast this is. See [docs/PORTING.md](docs/PORTING.md).

## License

Apache-2.0, matching React Native.
