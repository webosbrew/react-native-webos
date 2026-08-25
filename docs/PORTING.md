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

**React Native's JavaScript runs, and renders.** Metro bundles for `--platform webos`, and
the bundle drives a full React render on the TV under bare Hermes:

```
[fabric] createNode tag=2  RCTView {"width":620,"height":96,"marginLeft":90,"marginTop":470,"backgroundColor":4282502482}
[fabric] createNode tag=8  RCTView {"flex":1,"backgroundColor":4279243800}
[fabric] appendChild 2 -> 8
[fabric] createChildSet   appendChildToSet 10   completeRoot root=1 children=1
```

`4282502482` is `0xFF41CD52` - the green from the JSX. `example/prelude.js` stands in for
the runtime while this is measured, so the list below is the platform surface, found one
error at a time.

### What the JavaScript demands at startup

| global | provided on a real platform by | what happens without it |
|---|---|---|
| `global` (alias for `globalThis`) | `ReactInstance` | every `global.X` read in RN's JS fails; Hermes has only `globalThis` |
| `RN$Bridgeless = true` | `ReactInstance` | falls back to the legacy bridge, dies on `__fbBatchedBridgeConfig` |
| `__turboModuleProxy` | `TurboModuleBinding` | returning null for a module also falls back to the bridge |
| `RN$registerCallableModule` | `ReactInstance` | AppRegistry and the event emitters are never reachable |
| `nativeFabricUIManager` | `UIManagerBinding` | `createNode` of undefined, once React starts rendering |
| `__nativeComponentRegistry__hasComponent` | `NativeComponentRegistryBinding.cpp` | `unstable_hasComponent`: "Global function is not registered" |
| `console`, `setTimeout`, `queueMicrotask` | the platform | error reporting binds to console; React 19 renders **inside a microtask**, so a stubbed `queueMicrotask` means nothing ever renders |

The TurboModules the bundle touches before it will render: `NativePerformanceCxx`,
`NativeReactNativeFeatureFlagsCxx`, `NativeMicrotasksCxx`, `NativeDOMCxx` and
`ExceptionsManager`. All five are C++ TurboModules that ship with ReactCommon.

And the Fabric binding contract, in call order: `registerEventHandler`, `createNode`,
`appendChild`, `createChildSet`, `appendChildToSet`, `completeRoot` - plus the `cloneNode*`
family for updates.

### What the platform must supply in JavaScript

React Native resolves a few modules per platform, by way of a file that imports itself:
`Platform.js` is `export default from './Platform'`, which becomes `Platform.android.js`
on Android and, with no `.webos.js`, resolves to itself and leaves the export undefined.
An out-of-tree platform fills those in. So far:

| module | why |
|---|---|
| `js/Platform.webos.js` | `Platform.select` is the first thing an app touches; `isTV` changes RN's behaviour throughout |
| `js/BaseViewConfig.webos.js` | `createViewConfig` reads `.bubblingEventTypes` off it for every host component |
| `js/setup.js` | calls `NativeComponentRegistry.setRuntimeConfigProvider` - React Native exports it for platforms and calls it from nowhere itself; without it every component is resolved by native reflection through a UIManager a bridgeless platform does not answer |

`metro.config.js` redirects React Native's relative imports to those files, which is how a
package outside React Native can supply them without patching it.

Dev bundles need one more (`ReactDevToolsSettingsManager`), so `--dev false` for now.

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

## Open: Hermes v0.17 crashes on armv7 when built with GCC

React Native 0.86 pins Hermes **v0.17.0** (`sdks/.hermesversion`), and building against
anything else is not an option: 0.86's `HermesInstance` sets a runtime option that newer
Hermes has removed, and says so at startup - *"MicrotaskQueue must be enabled. Setting it
to false is no longer supported."*

But v0.17 built with the NDK's GCC 14 dies inside `makeHermesRuntime()` on the TV, before
any application JavaScript exists:

```
[p7] creating runtime
SIGBUS
Unhandled prefetch abort: unknown 1 (0x001) at 0x79532072      (dmesg)
```

A *prefetch* abort means the CPU jumped to 0x79532072 and found no code there - and those
four bytes are ASCII ("r Sy"), so the target came from string data. The address is
identical on every run and every build, so it is deterministic, not a race.

What is known:

* Hermes' **compiler** half is fine: `hermes --version` works on the TV and `-emit-binary`
  compiles JavaScript to bytecode there. Only VM creation crashes, which is where Hermes
  runs its own internal bytecode for the first time.
* Hermes from **main** did *not* crash - it ran async/await and a 3M-iteration loop (see
  above). Only the pinned v0.17 does.
* Ruled out by rebuilding: `HERMESVM_INDIRECT_THREADING` (the computed-goto interpreter),
  `HERMESVM_ALLOW_INLINE_ASM`, and the heap size (`-gc-max-heap` from 64M to 512M).
* Ruled out as a *cause* but fixed anyway: two JSI implementations in one process. Hermes
  vendors its own copy of JSI, React Native compiles `ReactCommon/jsi`, and the two are
  not guaranteed identical. `-DJSI_DIR` points Hermes at React Native's copy so there is
  exactly one.
* Also fixed along the way, and necessary regardless: a consumer must compile with the
  same `HERMESVM_*` macros Hermes was built with - `GC_HADES`, `ALLOW_CONCURRENT_GC`,
  `HEAP_SEGMENT_SIZE_KB` and friends change the layout of `RuntimeConfig` and `GCConfig`,
  the very structs a caller passes in. `cmake/hermes.cmake` reads them back out of the
  Hermes build so they cannot drift.

**It is not the compiler.** Hermes was rebuilt with Clang - `cmake/webos-clang-toolchain.cmake`,
matching the NDK's ARM ABI exactly (`-mcpu=cortex-a9 -mfloat-abi=softfp -mfpu=neon-fp16
-marm`, softfp being the one that must not be guessed) - and it crashes identically.

**Where it crashes.** A `SA_SIGINFO` handler printing the register state, plus the library
mappings, plus `addr2line`:

```
pc = 0x6f206570                      jumped to ASCII bytes, "pe o"
lr = libhermesvm.so + 0x45178
   -> hermes::vm::Interpreter::interpretFunction<false, false>(Runtime&, InterpreterState&)
```

So the VM dies inside the bytecode interpreter, executing the first bytecode it ever runs:
Hermes' own `InternalBytecode`, during runtime initialisation, before any application
JavaScript exists. That also explains why the Hermes CLI can compile JavaScript on the TV
but cannot run it.

Two candidates remain, and they are cheap to separate:

1. **The embedded bytecode.** `InternalBytecode` is generated at build time by the *host*
   `hermesc`, which was configured with Hermes' defaults, while the target VM was
   configured with several overrides. Building both halves with identical flags is the
   next experiment.
2. **The interpreter on armv7 in this version.** Hermes from main runs here; v0.17 does
   not. React Native 0.86 still lists `armeabi-v7a` among its Android ABIs, so upstream
   does build this version for 32-bit ARM - which argues for a configuration difference
   rather than a broken target.

A third option sidesteps both: **use Hermes from main**, which was measured working on
this TV. React Native 0.86 rejects it only through `HermesInstance`, which sets a runtime
option newer Hermes removed - and this port already replaces `HermesInstance` with its own
`JSRuntime` factory, for the 3 GB heap reason. That makes the incompatibility moot, at the
cost of running React Native against a Hermes it does not pin.

## Not yet answered

**The two halves have not been joined.** The C++ side drives Fabric and produces mounting
instructions; the JavaScript side renders and calls `nativeFabricUIManager`. What does not
exist yet is the runtime that connects them - a `ReactInstance` with a real
`UIManagerBinding`, `TurboModuleBinding` and `RuntimeScheduler`, so that React's
`createNode` becomes a shadow node and `completeRoot` becomes a commit. Both ends are
proven; the wiring is the next piece of work, and the first that is a port rather than a
probe.

**Whether the runtime runs.** `p6-react-instance` is written and builds: a `ReactInstance`
holding Hermes, with `UIManagerBinding`, `TurboModuleBinding` over `DefaultTurboModules`,
`NativeComponentRegistryBinding`, a `RuntimeScheduler`, a `TimerManager` and a `Scheduler`
whose delegate logs mutations. It cannot be run until Hermes stops crashing.

One thing it already establishes: React Native's own `HermesInstance::createJSRuntime`
asks for a **3 GB** max heap (`withMaxHeapSize(3072 << 20)`, which overflows `int` on the
way there). Harmless on 64-bit Android, impossible in a 32-bit process on a television.
`JSRuntime` is a two-method interface, so the platform supplies its own factory with a
256 MB heap - which is exactly the kind of thing a platform is for.

**A platform layer, once mutations arrive.** Mounting them as QQuickItems or Skia draw
calls, text measurement through `TextLayoutManager`, remote-control input as RN events.

**Everything below webOS 6.** Only the 65UP7560 has run any of this.

**Everything below webOS 6.** Only the 65UP7560 has run any of this.

## Decided: the mounting backend is Qt

Mutations become **QQuickItems**, not Skia draw calls. The deciding argument is size.
What an app already carries:

| | |
|---|---|
| `libstdc++.so.6` | 2.4 MB |
| `libhermesvm.so` | 4.6 MB |
| the JS bundle | 0.8 MB |
| our own React Native libraries | ~4-6 MB linked |
| **Qt** | **0 bytes - every webOS release ships it** |

That is 12-14 MB before drawing a single pixel. Skia for armv7 would add 15 MB or more and
roughly double the package, to reimplement compositing and text that the TV already has.

What this buys beyond size:

* **No QML engine is needed.** Fabric hands us a tree of `ShadowView`s, not markup, so
  each one becomes a `QQuickItem` subclass written in C++, painting through the scene
  graph directly - `QSGSimpleRectNode` for a view's background and borders, a texture node
  for images. `QQmlComponent` and the 24 µs-per-item measurement from the Qt samples are
  the *QML* path, and this does not need it.
* **Text is measured and painted by the same engine.** `TextLayoutManager` is the platform
  hook Fabric calls to measure an attributed string, and `QTextLayout` can answer it -
  then paint the same layout. When measurement and painting come from different engines
  they disagree at the margins, and that class of bug disappears here by construction.
* **The TV's own compositing.** Scrolling, opacity and transforms are what Qt Quick's
  scene graph does on the GPU already.

The cost is a version floor: the app links the Qt the TV has, which is 5.12 from webOS 6
and 5.6 on webOS 4. That is no worse than the floor React Native itself imposes, and
`samples/qt/libqt5` in the sibling repo already has the machinery - link stubs generated
from firmware symbol dumps, so the linker refuses anything newer than the floor.

## The other half: registering the platform

`react-native.config.js` registers `webos` so Metro resolves `.webos.js` files and
`--platform webos` means something. Per the docs the package must be named
`react-native-webos`, `@org/react-native-webos` or `@react-native-webos/…`. RN 0.86 adds
platforms as entries in a `platforms` map, with `projectConfig`/`dependencyConfig` coming
from a CLI platform package - neither is implemented here yet, so Metro resolution works
and the CLI's build/run commands do not.
