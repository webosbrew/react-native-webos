# react-native-webos

React Native as an [out-of-tree platform](https://reactnative.dev/docs/out-of-tree-platforms)
for LG webOS TVs: Hermes and Fabric cross-compiled for the armv7 userland those TVs run,
with no Android underneath.

**Status: a set of probes, not a platform.** The engine runs, the renderer lays out, and
the dependency wall cross-compiles - all verified on a 65UP7560 (webOS 6.5.2). What does
not exist yet is the platform layer: mounting, text measurement, native modules, and a
Metro bundle that starts. [docs/PORTING.md](docs/PORTING.md) is the honest ledger of which
is which.

## What is proven

| | verified on hardware |
|---|---|
| C++20 with a shipped libstdc++ | threads, exceptions, RTTI, filesystem, charconv |
| Hermes for armv7-webos | 5.6 MB, ~37 ms VM start, async/await and spread, `.hbc` bytecode |
| JSI both directions | HostFunction, HostObject, C++ calling JS |
| Fabric | props parsed, shadow tree built, Yoga laying it out |

```
$ ./p4-fabric-layout
[fabric] descriptors: RootView, View
[fabric] root frame:  0,0 1920x1080
[fabric] child frame: 90,470 620x96
```

That last one is React Native's own renderer, running on a television, with no JavaScript
involved.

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
cmake/          react-native.cmake  where RN is, and its two helper modules
                third-party.cmake   folly and friends, using RN's own recipes
                reactcommon.cmake   the ReactCommon subdirectory list, minus Android
                hermes.cmake        our VM, as the hermes-engine::hermesvm target
                flags.cmake         what glibc 2.12 and GCC-not-clang need
compat/         webos_compat.h      sendmmsg, MADV_HUGEPAGE - glibc 2.12's gaps
                glog_init.cpp       the Android-only target ReactCommon links anyway
probes/         the record of what has run on a TV, kept building so it stays true
scripts/        fetch-third-party, build-hermes, ship-libs
docs/           PORTING.md - findings, measurements, and what is still unknown
```

## Where it is going

Mutations will be mounted as **QQuickItems**: Qt is already on every webOS TV, so it costs
nothing to ship, while Skia would add 15 MB to a package that is 12-14 MB today. No QML
engine is involved - Fabric hands over a tree of shadow views, and each becomes a
`QQuickItem` painting through the scene graph from C++. `docs/PORTING.md` has the
reasoning.

## What this is not

Not React Native rendering to a screen - see PORTING.md for the distance still to cover.
Not a fork of React Native: everything above builds React Native's own sources with React
Native's own build files, and the patch surface is six items, all documented.

## License

Apache-2.0, matching React Native.
