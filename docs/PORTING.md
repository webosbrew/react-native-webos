# Porting notes

What has been measured, what it cost, and what is still unknown. Everything marked
*verified* was run on a 65UP7560 (webOS 6.5.2, starfish 6.5.2) in August 2026.

## The hardware and the toolchain

| | |
|---|---|
| CPU | ARMv7 (`armv7l`, CPU architecture 7), NEON, 4 cores, **32-bit** |
| RAM | 1363 MB, ~500 MB free; no per-app cgroup limit |
| TV's libstdc++ | 6.0.25 (webOS 6); 6.0.16 on webOS 1, 6.0.32 on webOS 11 |
| TV's glibc | 2.28 on webOS 6 |
| NDK targets | **glibc 2.12.2**, libstdc++ **6.0.33** (GCC 14.2) |

The NDK's ancient glibc is deliberate and is why binaries run on every webOS release back
to 1.2. It makes glibc a *build-time* constraint rather than a runtime one - things fail
to compile rather than failing on a TV.

## Verified

**C++20 runs, if libstdc++ ships with the app.** GCC 14 emits calls tagged
`GLIBCXX_3.4.29` (`std::to_chars(double)`, GCC 11) and `GLIBCXX_3.4.31`
(`_M_replace_cold`, GCC 12). Version tags are checked **eagerly** by the loader, so
without the newer runtime the app does not start:

```
./p1: /usr/lib/libstdc++.so.6: version `GLIBCXX_3.4.29' not found (required by ./p1)
```

Ship `libstdc++.so.6.0.33` as `lib/libstdc++.so.6` with `RPATH=$ORIGIN/lib`. It is
backward compatible, so this is safe in the direction we need it: a process that also
loads the TV's Qt (built against 6.0.25) binds Qt to our newer copy and works. Verified by
mapping both into one process:

```
/var/palm/jail/<appid>/…/lib/libstdc++.so.6   (2,444,280 bytes - ours, 6.0.33)
/var/palm/jail/<appid>/usr/lib/libQt5Core.so.5.12.3
```

Prefer this to `-static-libstdc++`, which would put two C++ runtimes in one process.

**Hermes cross-builds and runs.** 5.6 MB binary, ~37 ms from exec to finished script,
`.hbc` bytecode compiled on the build machine. `async`/`await`, object spread and optional
chaining all work - none of which the TV's own JS engine (V4, in libQt5Qml) can parse.
Three patches, all in `scripts/build-hermes.sh`:

| failure | cause | fix |
|---|---|---|
| `MADV_HUGEPAGE was not declared` | glibc 2.12 predates Linux 2.6.38 | define it (kernel 4.4 has the syscall) |
| `undefined reference to dlopen` | glibc folded libdl into libc only in 2.34 | `-ldl` |
| same, in `hermes_napi.cpp` | NAPI module loader; RN does not use it | `HERMES_ENABLE_NAPI=OFF` |

plus `HERMESVM_HEAP_HV_MODE=HEAP_HV_PREFER32`, which is Hermes' own mode for 32-bit
systems, and `HERMES_ALLOW_BOOST_CONTEXT=0` because the NDK has no libboost_context.

**JSI works both ways.** HostFunction called from JS, HostObject property reads, and C++
calling a JS function with arguments and a return value. This is the primitive RN's entire
native module system rides on.

**ReactCommon cross-compiles - 251 objects.** The whole Fabric chain, cxxreact,
jsiexecutor, react/runtime, the inspector. The reason it works at all is that RN's own
CMake anticipates non-Android platforms: `react_native_android_selector()` picks
`platform/cxx` sources whenever `ANDROID` is off, and such a fallback exists for graphics,
utils, components/view, components/text, components/scrollview, components/modal,
imagemanager and **textlayoutmanager**.

The entire patch surface:

1. `-Wno-error` - RN compiles with `-Werror` calibrated for clang. Every module includes
   `react-native-flags.cmake` itself, so overriding the function from a parent scope does
   not stick; `fetch-third-party.sh` deletes the flag from that file.
2. `-include cstdint` for C++ TUs. RN uses `uint8_t` and friends without including
   `<cstdint>`, which works only because libc++ leaks it transitively. A genuine upstream
   portability bug, not a toolchain quirk.
3. folly: a `sendmmsg` shim over the syscall (glibc grew the wrapper in 2.14), plus
   `_GNU_SOURCE` so `struct mmsghdr` is visible, plus `-Wno-error=class-memaccess` for
   F14's memcpy of non-trivial iterators.
4. `add_library(yoga ALIAS yogacore)` and a `glog_init` stub - **both targets exist only
   under `if(ANDROID)`** while ReactCommon links them unconditionally. Two real
   off-Android gaps in RN's build files.
5. Include roots Android gets via target dependencies: `ReactCommon`, `callinvoker`,
   `jsitooling`, `yoga`, and each module's `platform/cxx`.
6. Link `pthread`, `atomic` (armv7 64-bit atomics), `oscompat`, `jsinspector*`.

**Fabric lays out a tree on the TV.** `p4-fabric-layout` parses props through `RawProps`,
builds a shadow tree from `ComponentDescriptor`s and runs Yoga:

```
[fabric] descriptors: RootView, View
[fabric] root frame:  0,0 1920x1080
[fabric] child frame: 90,470 620x96
```

**Codegen runs for a `webos` platform.** `scripts/run-codegen.js` builds a schema from
RN's JS specs with `--platform webos` - 76 specs - and calls `RNCodegen.generate()`
directly, because RN's own wrapper is hardcoded to android and ios. One wrinkle: the
shadow-node generators exist only inside the `componentsAndroid` and `componentsIOS`
bundles, with no neutral equivalent, while `ComponentDescriptors.h` includes
`ShadowNodes.h` - so `componentsAndroid` is what gets asked for. It is a superset of the
four neutral bundles, and the only Android-specific output is a handful of .java
view-manager delegates that nothing here compiles.

With that in place `react_codegen_rncore` builds, and with it the scheduler, the uimanager
and the components that have JS specs. 322 objects.

**Fabric emits mounting instructions on the TV.** `p5-mounting` commits a tree through a
`ShadowTree` with a delegate and pulls the transaction the way a platform layer would:

```
[fabric] commit finished
[fabric] mutations in transaction 0:
  Update RootView tag 1     0,0 1920x1080
  Create View     tag 100   90,470 620x96
  Create View     tag 101   90,586 620x96
  Create View     tag 102   90,702 620x96
  Insert View     tag 100   90,470 620x96
  ...
```

That list - Create, Insert, Update, Remove, Delete, each with a `ShadowView` carrying
props and layout metrics - is the entire contract a platform layer has to implement.
Whether those become QQuickItems or Skia draw calls is now an implementation choice
rather than an open question.

## Measured, and worth knowing

**Hermes is not faster than the TV's own engine.** Same 3-million-iteration loop:

| | |
|---|---|
| Hermes (interpreter, no JIT) | 982 ms |
| V4 (Qt 5.12.3, with a JIT) | 950 ms |

One integer-loop microbenchmark, so not the last word - React's actual work is object
churn and property access - but the case for this port is the **ecosystem and the
development ergonomics**, not speed. If speed were the goal, this measurement says don't
bother.

**There is no JIT on this hardware, and there cannot be.** `lib/VM/JIT/` in Hermes
contains exactly one backend, `arm64`, and `include/hermes/VM/JIT/Config.h` gates it on
`__aarch64__`. The TVs are 32-bit.

**Static Hermes can compile JS to C**, which is the interesting substitute: `shermes
-emit-c` turned a 1 KB script into 21 KB of C that cross-compiles with the NDK (Hermes
even has an ARM32 VFP fast path, `vcvt.s32.f64`). It stops at link time on two pieces of
configuration - the generated code references a VM "model" symbol that must match the
target VM's heap configuration, and shermes' console runtime. Unfinished, and probably
worth its own probe before anyone banks on it.

## Not yet answered

**Whether RN's JavaScript will start.** Everything above drives Fabric from C++. The
remaining question is what the JS side demands before it will render: `UIManagerBinding`
installing `nativeFabricUIManager`, a `RuntimeScheduler`, a `TurboModuleManager` that can
answer for whatever modules the bundle touches at startup, and a Metro bundle built with
`--platform webos`. That is the next probe, and the first one whose failures will be about
React Native's expectations rather than about this toolchain.

**Everything below webOS 6.** Only the 65UP7560 has run any of this.

**The mounting backend.** Two candidates, and P5's output is agnostic between them:

* **QQuickItem**, reusing the TV's Qt - measured at ~24 µs per item created from a cached
  `QQmlComponent`, ~3 µs per property write, and text layout comes free via `QTextLayout`.
  Ties the app to the TV's Qt version.
* **Skia over SDL/EGL** - exact RN visual semantics, no Qt in the process at all, at the
  cost of owning every pixel and all text measurement.

## The other half: registering the platform

`react-native.config.js` registers `webos` so Metro resolves `.webos.js` files and
`--platform webos` means something. Per the docs the package must be named
`react-native-webos`, `@org/react-native-webos` or `@react-native-webos/…`. RN 0.86 adds
platforms as entries in a `platforms` map, with `projectConfig`/`dependencyConfig` coming
from a CLI platform package - neither is implemented here yet, so Metro resolution works
and the CLI's build/run commands do not.
