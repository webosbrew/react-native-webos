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

`4282502482` is `0xFF41CD52` - the green from the JSX. `examples/apps/basic/prelude.js` stands in for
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
| `js/Platform.webos.js` | `Platform.select` is the first thing an app touches; `isTV` changes RN's behaviour throughout, and `isWebOS` answers the narrower "which television" (there is deliberately no `isTVOS`) |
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

## Solved: Hermes corrupts its GC metadata on 32-bit

React Native 0.86 pins Hermes **v0.17.0** (`sdks/.hermesversion`), and that version died
inside `makeHermesRuntime()` on the TV, before any application JavaScript existed. The
kernel's report was the only clue for a long time:

```
Unhandled prefetch abort: ... at 0x6f206570
```

That address is not an address. `70 65 20 6f` is `"pe o"` - the middle of a string. The VM
was calling through a pointer that pointed at text.

What it took to find, in order:

1. **Rebuild with Clang.** Hermes is developed with Clang, so miscompilation by GCC 14 was
   the obvious suspect. `cmake/webos-clang-toolchain.cmake` does it, matching the NDK's ARM
   ABI exactly. It crashed identically, which ruled the compiler out and left a working
   Clang cross-toolchain behind.
2. **Find the frame.** A `SA_SIGINFO` handler printing registers and `/proc/self/maps`,
   plus `addr2line`, put the fault in `Interpreter::interpretFunction` - inside the
   bytecode interpreter, running Hermes' own `InternalBytecode` during startup.
3. **Read the call site.** Disassembling backwards from the link register:

   ```
   ldr r3, [pc, r3]          @ a global in .bss
   ldr r1, [r3, r1, lsl #2]  @ indexed by a small integer
   ldr r6, [r1, #56]         @ a function pointer at +0x38
   blx r6
   ```

   A global table, indexed, calling through a member of what it returns.
4. **Turn the assertions back on.** `-DCMAKE_BUILD_TYPE=RelWithDebInfo` with
   `CMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1 -g"` - no `NDEBUG` - and Hermes named it itself:

   ```
   lib/VM/Metadata.cpp:35: Assertion `i <= kMaxNumFields && "Number of fields exceeds max."'
   ```

`Metadata::metadataTable` is that global: `std::array<Metadata, kNumCellKinds>`, one entry
per cell kind, each holding a `VTable*` and a fixed `std::array<offset_t, 8>` of field
offsets. A cell kind with a ninth field writes past that array into `Metadata::names`,
which holds `const char*` string literals, and on into the next kind's entry. The `VTable*`
read back from the damaged entry points at a string. Hence `0x6f206570`.

Why nine fields here and eight on every 64-bit build is `JSObject::numOverlapSlots()`:

```cpp
auto aligned = llvh::alignTo<sizeof(GCSmallHermesValue)>(sizeof(Derived));
auto excess = (aligned - directPropsOffset()) / sizeof(GCSmallHermesValue);
```

Subclass fields overlap JSObject's five direct property slots, and this counts how many so
`JSObjectBuildMeta` can skip them - three JSObject fields plus five direct props is exactly
eight. It divides by `sizeof(GCSmallHermesValue)`, which is 4 when pointers are compressed
and 8 when they are not. Compressed pointers require a 64-bit build (`SegmentInfo.h` gates
them on `LLVM_PTR_SIZE == 8`), so on 32-bit the divisor doubles while the `GCPointer`s
being overlapped stay 4 bytes wide, and the count comes out at half the real overlap.

The header says what to do about it - *"Bump this if asserts start failing and more fields
are needed"* - and `kMaxNumFields` appears in no other file.
`patches/hermes-metadata-max-fields.patch` raises it to 12 on 32-bit targets, and
`scripts/build-hermes.sh` applies `patches/hermes-*.patch` to a fresh checkout.

With that, v0.17 runs on the TV - and runs with assertions enabled, so no other cell kind
overflows either. Two conclusions worth keeping:

- **A release build of Hermes hides this.** The assertion is the only thing that reports
  it; without `NDEBUG` removed, the failure is a wild jump thousands of instructions later.
- **This is not webOS-specific.** Any 32-bit Hermes has it. React Native 0.86 still lists
  `armeabi-v7a` in `reactNativeArchitectures()`, so the same corruption is reachable on
  32-bit Android.

## The Hermes pin, and the compiler nobody should build

React Native 0.86 records **two** Hermes versions, and which one this port follows decides
whether anyone downstream has to build a compiler.

| | | |
|---|---|---|
| `sdks/.hermesversion` | `hermes-v0.17.0` | bytecode 96 |
| `sdks/.hermesv1version` | `hermes-v250829098.0.17` | bytecode 98 |

The second is the exact version of the **`hermes-compiler` npm package React Native depends
on**, which ships `hermesc` prebuilt for linux64, macOS and win64. Hermes checks the
bytecode version on load and refuses a mismatch, so building the VM from the first pin
means that prebuilt compiler is useless here - the television says so plainly:

```
Non-JS exception: Compiling JS failed:
Wrong bytecode version. Expected 96 but got 98
```

and every consumer of this platform would need a `hermesc` built for their own host. Built
from the second pin, the prebuilt one is not merely compatible: the locally built `hermesc`
at that tag and the npm binary produce **byte-identical** bytecode for the same bundle.
`cmake/hermes.cmake` therefore defaults `HERMESC` to the npm binary and keeps the local
build only as a fallback for a host npm has no binary for. This is the same division
react-native-tvos makes - it forks the engine and takes the compiler from npm.

Two things came with the newer tag, neither of them free:

**It carries Static Hermes.** `-DSTATIC_HERMES -DHERMES_USE_BOOST_CONTEXT=1`, and with it a
vendored `boost::context` whose stack switching is hand-written assembly per architecture.
Nothing in this project had ever compiled a `.S` file, and `cmake/webos-clang-toolchain.cmake`
set a target triple for C and C++ but never declared ASM at all - so the ARM sources were
handed a host assembler, which fails on the first line of the file:

```
make_arm_aapcs_elf_gas.S:46:1: error: unknown directive
.syntax unified
```

`CMAKE_ASM_COMPILER`, `CMAKE_ASM_COMPILER_TARGET` and `CMAKE_ASM_FLAGS_INIT` fix it, and
would have been needed by anything else that ever brought assembly with it.

**The 32-bit metadata patch had to be rebased.** Upstream raised `kMaxNumFields` from 8 to
10 on its own account. 10 may well be enough for a 32-bit target - the analysis above says
kinds needing 8 on 64-bit need 9 here - but the failure is silent memory corruption rather
than an assert, so the patch now reads `sizeof(void *) == 8 ? 10 : 12` and leaves the
64-bit value alone.

### The compiler in the engine, and shipping without it

`libhermesvm.so` carries the whole Hermes compiler - parser, Sema, optimiser, bytecode
backend - alongside the VM, which is why the application can fall back to a source bundle
and why the dev server works at all. Upstream also builds `hermesvmlean`, the same VM with
that front end left out.

The only exports lean loses are incidental libstdc++ template instantiations that nothing
here links, so the application binary links against either without a line changing. What
it loses is the ability to compile JavaScript at run time, and it says so exactly:

```
Non-JS exception: Compiling JS failed: Lean VM does not support bytecode generation
```

Measured on the same 65UP7560, three launches each, median:

| | full | lean |
|---|---|---|
| `libhermesvm*.so`, stripped | 3.91 MiB | **2.21 MiB** |
| runtime on disk | 9.8 MB | **8.1 MB** |
| ipk | 4.57 MB | **3.92 MB** |
| resident | 29 MB | **25 MB** |
| first mounted frame | 162 ms | **154 ms** |
| dev server, `eval` | yes | no |

**Which VM is a link-time choice, not a run-time one**, and that is worth understanding
before reaching for it. The two libraries have different SONAMEs, so the decision is
written into the executable's `DT_NEEDED`. A first attempt built a second executable
against a second imported target and produced a binary that needed *both*: ReactCommon
names `hermes-engine::hermesvm` in three of its own CMakeLists - `hermes/executor`,
`hermes/inspector-modern` and `react/runtime/hermes` - so the full library came back in
transitively however the top-level link list was rewritten. What works is one imported
target whose location an option chooses, `RN_WEBOS_HERMES_LEAN`; since nothing but the
link changes, switching it relinks rather than rebuilds.

### What it costs and what it buys

Measured on the same 65UP7560, same session, three launches each, median:

| | v0.17.0 (HBC 96) | v250829098.0.17 (HBC 98) |
|---|---|---|
| first mounted frame | 179 ms | **164 ms** |
| bundle, bytecode | 1.25 MiB | **1.16 MiB** |
| `libhermesvm.so`, stripped | 3.01 MiB | **3.91 MiB** |
| frame rate | 60 fps | 60 fps |
| resident memory | - | 29 MB |

So about 900 KiB more engine for 90 KiB less bytecode and 15 ms off the first frame. The
size trade is the wrong way round on its own; what pays for it is that no compiler has to
be built, shipped, or matched to a host architecture ever again.

## Verified: React Native renders, on the television

`p6-react-instance` joins the two halves - a `ReactInstance` holding Hermes, with
`UIManagerBinding`, `TurboModuleBinding` over `DefaultTurboModules`,
`NativeComponentRegistryBinding`, a `RuntimeScheduler`, a `TimerManager` and a `Scheduler`
whose delegate logs what it is handed. Given the example app - one `<View>` with three
coloured children - it produces this on a 65UP7560:

```
Create View tag 8   0,0 1920x1080
Create View tag 2   90,470 620x96
Create View tag 4   90,586 620x96
Create View tag 6   90,702 620x96
Insert View tag 2   90,470 620x96
```

That is JSX, through Metro, through Hermes, through React 19, through Fabric and Yoga, to
mounting instructions with the geometry the app asked for. Everything above the platform
layer works.

### What a platform must provide, found one crash at a time

None of this is written down anywhere; each item is what stood between the probe and a
rendered frame.

**The RuntimeScheduler goes in the ContextContainer.** `Scheduler`'s constructor looks it
up by `RuntimeSchedulerKey` rather than taking it as an argument. Miss it and the
`react_native_assert` that would say so is compiled out of a release build; what reaches
the TV is `std::bad_optional_access` from a constructor.

**The EventBeat factory may not return null.** Fabric batches events and flushes them on a
beat - the moment the host is about to draw. The base class already routes a beat through
the RuntimeScheduler, so a platform can start with `EventBeat` itself and beat from the
compositor's frame callback later. Returning `nullptr` segfaults in `setBeatCallback`.

**A surface is what starts the app.** `SurfaceHandler` plus `Scheduler::registerSurface`
and `start()` - that is what calls `AppRegistry.runApplication` on the JavaScript side,
with a shadow tree behind it for the commit to land in. Calling `runApplication` directly
runs the component and discards it: React renders into a root the C++ side never
registered, and no mutation ever arrives.

**Something has to drive the run loop.** Expired scheduler tasks, then the microtasks their
continuations queue - React 19 renders inside one - then timers that came due. Each pass
schedules the next, so one pass is not enough.

**ExceptionsManager is not optional.** React Native's error path ends at
`TurboModuleRegistry.getEnforcing('ExceptionsManager')`, and `getEnforcing` throws when the
module is missing - *while reporting another error*. The original error is lost and nothing
is printed. A platform without it debugs blind: React throws, the report throws, the screen
stays empty. `platform/ExceptionsManager.cpp` implements the codegen spec and writes to
stderr, which is where `/var/log/messages` picks it up.

**`style` is a nested attribute, not a spread.** In `BaseViewConfig`, `style` is one prop
whose value is the `ReactNativeStyleAttributes` map, and React walks that map to diff it.
Spreading those keys at the top level - which looks equivalent - leaves `style` without an
entry of its own, so React drops the entire prop. The tree still arrives in C++, complete
and correctly nested, and Yoga lays out a stack of zero-height boxes:

```
View tag 2  0,0 1920x0        <- style dropped
View tag 2  90,470 620x96     <- style: ReactNativeStyleAttributes
```

One more thing this establishes: React Native's own `HermesInstance::createJSRuntime` asks
for a **3 GB** max heap (`withMaxHeapSize(3072 << 20)`, which overflows `int` on the way
there). Harmless on 64-bit Android, impossible in a 32-bit process on a television.
`JSRuntime` is a two-method interface, so the platform supplies its own factory with a
256 MB heap - which is exactly the kind of thing a platform is for.

## Verified: it draws

`app/` is the example app as an ipk, and on a 65UP7560 it renders its JSX: three
rectangles at 90,470, 620x96, spaced 20 pixels apart, in the colours the styles name. It
registers as the foreground app and stays running.

The pieces, in `platform/`:

| | |
|---|---|
| `WebOSView` | one React view, as a `QQuickItem` painting a rectangle node |
| `WebOSTextView` | a `<Text>`, drawing glyphs as a texture over that rectangle |
| `TextSupport` | AttributedString -> QTextLayout, shared by measuring and drawing |
| `TextLayoutManager` | text measurement, replacing React Native's stub |
| `KeyInput` | the remote's keys, as Qt events turned into names |
| `WebOSScrollView` | a `<ScrollView>`, scrolled by focus rather than by a finger |
| `WebOSImageView` | an `<Image>`, decoded by Qt |
| `FocusManager` | which view the remote points at, and what OK does to it |
| `WebOSEventBeat` | the beat Fabric flushes events on, which the platform owes it |
| `MountingManager` | Create/Insert/Update/Remove/Delete, applied to the item tree |
| `ReactHost` | the React instance, the scheduler, the surface - all of the above wired up |
| `QtEventLoop.h` | Qt's event loop as React Native's message queue and timer registry |

**No QML engine, and no QML file.** Qt Quick's item tree and scene graph are C++ APIs;
`Rectangle` is only a QML name for what `updatePaintNode` does. This matters beyond taste:
Fabric hands over a tree with Yoga's layout already resolved, and putting a second
declarative layout system underneath it would mean two engines disagreeing about the same
pixels.

**JavaScript runs on the Qt main thread.** React Native normally runs JS on its own thread
and marshals mounting back to the UI thread. Here `QtMessageQueueThread` posts to the Qt
event loop, so the JS thread and the mounting thread are the same thread, and mounting
needs no marshalling at all. On a television - one window, one surface, nothing else
competing - that is the simple trade. `platform/QtEventLoop.h` is the file that changes if
a JS thread is ever wanted.

**The platform drives React, once a frame.** A `QTimer` at 16 ms calls
`callExpiredTasks` and then `drainMicrotasks`. Without it the bundle evaluates, AppRegistry
prints `Running "WebOSExample"`, and nothing renders - React's work is queued and nobody
asks for it.

### What the build taught

**The assembler is not a compiler.** `cmake/flags.cmake` adds `-include webos_compat.h`
globally, which reached the `.S` link stubs and made the assembler try to assemble
`<sys/socket.h>`. Every flag there is now guarded with `$<COMPILE_LANGUAGE:C,CXX>`.

**Object files do not propagate through an INTERFACE target.** ReactCommon's link closure
is sixty-odd OBJECT libraries, and collecting them behind an `add_library(... INTERFACE)`
compiles, links, and fails with undefined references to the sources it just built: CMake
adds an object library's files only to a target that links it *directly*. The closure is a
variable, `RN_WEBOS_LIBS`, for that reason.

**A native app has no console.** SAM sends stdout and stderr nowhere, so an app that fails
at startup fails silently. `app/main.cpp` reopens both onto `/tmp/rn-example.log`.

### Text: measured and drawn by the same code

Fabric measures text *during layout* - Yoga asks the paragraph how big it wants to be - so
a platform that cannot measure glyphs cannot lay out a screen. React Native ships an
implementation per platform for this, and the one that is neither Android nor Apple
(`platform/cxx`) returns the constraint's **minimum** size, so every string measures as
nothing and every `<Text>` is zero pixels tall. `cmake/platform.cmake` swaps our file into
React Native's own target rather than forking it - the rest of what that target compiles is
cross-platform and wanted:

```cmake
get_target_property(_srcs react_renderer_textlayoutmanager SOURCES)
list(FILTER _srcs EXCLUDE REGEX "platform/cxx/.*/TextLayoutManager\\.cpp$")
```

Measuring and drawing go through the same `TextSupport`, deliberately: two code paths that
disagree by a pixel lay a paragraph out to one size and paint it at another.

Glyphs reach the screen as a **texture** - painted into a QImage with QPainter and
uploaded - not as glyph nodes. QQuickText does the latter through QtQuick's private
headers, and this port compiles against public API only, so that it keeps working across
the Qt versions the TVs actually ship (5.0.0 on webOS 1 to 5.12.12 on webOS 11).

`<Text>` is **three** components, not one: `Paragraph` for the block, `Text` for nesting,
`RawText` for the string itself. Registering only Paragraph renders an empty box, because
its children have nowhere to go.

### Focus: what a television is

A phone has a pointer; a television has four arrow keys and an OK button. React Native has
no model for that - `focusable` and `nextFocusDown` are Android's, react-native-tvos keeps
its own - so a webOS platform decides two things for itself.

**What can be focused: a view whose `accessible` prop is true.** That is React Native's
cross-platform "this is an element a user interacts with", and `<Pressable>` and every
`Touchable*` set it by default. The consequence is the point: the components an app already
uses for tappable things become the things a remote can land on, and the example app's JSX
has nothing webOS-specific in it.

**Where a key goes: geometry.** From the focused rectangle, candidates strictly in the
direction pressed, scored by distance along that axis plus a penalty for being off to the
side. The alternative - an explicit `nextFocusUp/Down` graph - makes every app describe its
own layout twice and gets a list that reorders at runtime wrong.

**Focus remembers where it was.** Geometry alone is not enough: leaving a rail at its fifth
tile and coming back should return to the fifth tile, not to whichever one sits nearest the
place focus came from. Every television interface behaves this way and one that does not
feels broken immediately. Each scrolling container remembers the last thing focused inside
it, and focus entering *from outside* is redirected there - entering only, because
redirecting a move *within* a container would pin focus in place.

**OK becomes a touch**, down and up at the middle of the focused view, because React
Native's press handling is the touch responder system. That is the whole reason a
`<Pressable>` written for a finger works from a remote.

The focus ring is drawn by the platform, not left to the app: a viewer three metres from
the screen needs to see where they are even when an app forgets to style it.

### The beat, which is easy to owe and never pay

`EventBeat::request()` delivers nothing - it raises a flag. `induce()` is what turns that
into a scheduled callback, and it is *protected*, because the platform is expected to call
it at the one moment it knows about: as a frame is about to be drawn. iOS does it before
the run loop sleeps, Android from Choreographer, and this port does it from the same
per-frame tick that drives React.

Using the base `EventBeat` directly compiles, runs, and silently delivers nothing. `onFocus`
never fires and the app looks like it ignored the remote. Nothing is logged.

### Input: five keys and a Back button

A television is focus-driven - no pointer, no touch - and React Native has no standard for
that. react-native-tvos routes TV keys through a handler of its own; core React Native has
nothing. So keys go out through `RCTDeviceEventEmitter`, the one channel an app can listen
on without a custom native module:

```js
DeviceEventEmitter.addListener('webosKey', ({key, pressed, target, consumed}) => ...)
```

Names follow the web's `KeyboardEvent.key` where one exists - `ArrowUp`, `Enter` - because
that is what a JavaScript developer will guess.

**Every key reaches this channel, including the ones focus consumes**, which is Android's
model and deliberately not tvOS'. It was not always so - this paragraph used to say the
opposite - and the change is what lets an app run its own focus engine while the platform
still moves the highlight. `consumed` says whether the focus manager acted, and an app that
does not care can ignore it.

`target` is the tag of the view that held focus WHEN THE KEY WAS PRESSED, not the one it
moved to. Android samples the same instant: `ReactRootView.dispatchKeyEvent` reaches
`ReactAndroidHWInputDeviceHelper` while the old view still holds focus, and the focus search
runs afterwards on whatever the hierarchy did not consume. A handler asking "was this key
aimed at me" is asking about the row the viewer was sitting on, so it has to be the source
of a move and not its destination - which also means a key-down and its matching key-up can
name different views, because the highlight moved between them.

**The view config must declare touch events.** Without `topTouchStart` and its three
siblings in `BaseViewConfig.webos.js`, React answers a synthesized press with
`Unsupported top level event type "topTouchStart" dispatched` - which arrives on the C++
side as an unhandled error and takes the app down. The first OK press crashed it.

Keys arrive as ordinary Qt key events, which is what LG's QPA plugin makes of the remote's
evdev codes - but only for the keys the shell surface's key mask admits, which is why
`app/main.cpp` sets it. The filter does **not** accept the events: swallowing Back would
leave no way out of the app.

## Verified: React Native's own new-app screen

`@react-native/new-app-screen` is what `react-native init` generates. It is packaged here
as a second app, `org.webosbrew.rn.official`, not as a sample but as a test: a platform can
always pass a demo written to flatter it, and this one was written by somebody else.

It renders - React logo from a bundled asset, version, Hermes engine string, the whole
Learn & Explore grid - and arrow keys move focus across that grid. Four things it needed:

**`<Image>` does not exist cross-platform.** `Libraries/Image/Image.js` is a one-line
`import Image from './Image'`, resolved by haste extension to `.android` or `.ios`; on a
platform with neither it resolves to itself and exports `undefined`. React reports that
many frames later as *"Element type is invalid ... but got: undefined"*, naming nothing.
`js/Image.webos.js` is written from the shared pieces - `ImageViewNativeComponent` is
itself cross-platform, and the C++ reads exactly two props, `source` and `resizeMode`.

**`SourceCode`**, because `resolveAssetSource` resolves `require('./logo.png')` against the
bundle's own URL. A `file://` URL is what tells `AssetSourceResolver` that assets sit
beside the bundle - which is where `--assets-dest` puts them and where the ipk ships them.
Without the module, `getEnforcing` throws while a module is still being evaluated, and what
surfaces is `"WebOSExample" has not been registered`.

**`DeviceInfo` and `Appearance`**, for `useWindowDimensions` and `useColorScheme`: two
ordinary hooks that go straight to a native module. And `StatusBarManager`, which does
nothing on a television but has to exist, because `getEnforcing` throws rather than
degrades. A television reports 1920x1080 at scale 1 - lying about scale would make every
layout in every app wrong by the same factor.

**`<ScrollView>`, which on a TV is not a gesture.** There is no touch screen, so nothing is
dragged: the viewer moves focus and the container scrolls only as far as it must to keep
the focused thing visible. No velocity, no deceleration, no bounce. Fabric parents a scroll
view's children to the scroll view itself, and Qt has no scrolling item in its public API,
so they go into a content item the platform moves - which is what
`WebOSView::contentParent()` exists for.

One thing about the screen's own links, since it looks like a bug and is not: pressing a
card calls `openURLInBrowser`, which `fetch`es the dev server. A packaged app has no dev
server, so nothing happens and nothing is logged - the rejection is unhandled. The press
itself works, which a `TouchableHighlight` inside a `ScrollView` logging its own `onPress`
confirms.

## Styling, and where Qt's public API runs out

A view's background is a `QSGRectangleNode` while it is a plain colour, and becomes a
painted texture - QPainter into a QImage - as soon as it has a radius or a border. The
cheap case stays cheap, which matters on a list of a hundred rows; the expensive case is
correct, including elliptical per-corner radii and four differently coloured edges, because
`QPainterPath` draws exactly what CSS describes.

The node a view returns is a container with up to three children - background, the
subclass's content, the focus ring - rather than the background node itself. An earlier
version returned the background and had subclasses find their content by walking its
children, which stops meaning anything the moment two of them exist.

**`transform` does not arrive as a matrix.** `props.transform.matrix` is the identity even
when an app asked for a rotation: Fabric keeps the transform as a list of unresolved
operations, because `translateX: '50%'` cannot become a number until the view has a size.
`props.resolveTransform(layoutMetrics)` is what resolves them, and calling it is the
platform's job - the same shape as `resolveBorderMetrics`, and just as easy to miss, since
reading the matrix compiles and silently does nothing.

Three limits worth stating plainly:

- **A border radius does not clip children.** `QQuickItem::setClip` takes no shape, so
  clipping is rectangular. `overflow: hidden` works; a child overhanging a rounded corner
  squares it off.
- **Clipping a rotated view crashes Qt 5.12.3.** A non-axis-aligned clip takes the batch
  renderer down its stencil path and dies inside
  `QSGBatchRenderer::Renderer::updateStencilClip`. Clipping is therefore applied only when
  an app asks for `overflow: hidden`, never implied by a radius - which keeps that path
  rare, though an app that asks for both can still reach it.
- **Scale is uniform.** `QQuickItem` has one scale factor, so a transform scaling x and y
  differently gets the x factor and a line in the log. A skew or a real 3-D rotation needs
  `QQuickTransform`, which Qt keeps in its private headers.

### Virtualisation, and the two events it rests on

`<FlatList>` is JavaScript over `<ScrollView>`: it decides which rows exist from `onScroll`
and `onLayout`, so a platform that scrolls without reporting it renders one screenful and
then nothing, however far the viewer travels. Both now arrive, and a 200-row list scrolls
by focus with rows filling in behind it.

`onLayout` needed no work: `ShadowTree::emitLayoutEvents` already emits it for any view
whose `onLayout` prop is set, which is React Native's own code doing the right thing on a
platform it has never heard of. `onScroll` is the platform's - `WebOSScrollView` sends a
`ScrollEvent` whenever focus moves the content - with one thing to get right: React Native
reports a *content offset*, which grows as the viewer moves into the list, while the
content item moves in the opposite direction. The offset is the negation of the item's
position.

The content's size is measured from where its children reach, because Fabric never sizes
the content item - it only parents children into it.

## The network, over Qt's own stack

`fetch` works, http and https, and `XMLHttpRequest` beneath it: React Native implements
XHR in JavaScript and calls a native module to do the transfer, reporting progress back as
device events. `platform/Networking.cpp` is that module, over `QNetworkAccessManager` -
which every TV already has, reached through the same firmware-symbol stubs as the rest of
Qt, so TLS, redirects and the system's certificate store come with it and none of it is
shipped.

Two findings, and the first is the one that will bite anyone writing a C++ TurboModule:

**jsi arguments must be taken by value, not by const reference.** The generated spec passes
`args[3].asObject(rt).asArray(rt)`, and a delegate declared as

```cpp
void sendRequest(jsi::Runtime&, ..., const jsi::Array& headers, ...)   // wrong
```

compiles, runs, and dies on the first `headers.size(runtime)` - the object behind the
reference is already gone. Declared as `jsi::Array headers`, it is moved into the frame and
everything works. Nothing in the generated header says so.

**`responseType` decides the encoding, and fetch does not ask for text.** React Native's
fetch polyfill sets `responseType` to `blob` whenever `Blob` exists - it does - and the
JavaScript side then base64-decodes whatever arrives. Sending text produces
`Invalid string. Length must be a multiple of 4`, thrown from inside base64-js, several
layers from anything that mentions the network.

**`WebSocket`, spoken directly over a socket.** No release has `libQt5WebSockets` - the
firmware dumps say so - and the C `libwebsockets` that is there comes without headers. What
every TV does have is `QSslSocket`, which is a `QTcpSocket` that also speaks TLS, and
RFC 6455 on top of that is a handshake and a frame codec: about three hundred lines, and
smaller than the problem of shipping a library.

Two details the specification is emphatic about and servers enforce: client frames **must**
be masked, and the `Sec-WebSocket-Accept` the server returns has to be checked - it is what
distinguishes a WebSocket server from anything else that answered on that port.

#### Measured against the Autobahn testsuite: 247 of 247

Echoing a message back proves a transport, not a protocol, and a hand-written codec fails
where a well-behaved peer never looks - so the suite everyone else is measured against is
the only honest answer. `scripts/run-websocket-tests.sh` runs
`crossbario/autobahn-testsuite` in Docker, forwards 9001 to the TV, and drives the cases
through React Native's own `WebSocket` from JavaScript. Compression (12.x, 13.x) is excluded
because `permessage-deflate` is not implemented; 9.x is performance, not conformance.

The first run was **144 of 247**, and the shape of the failures was the point: framing 16/16
and close handling 34/34 passed from the start, while UTF-8 lost 75 cases, fragmentation 12,
reserved bits 6 and opcodes 6. Everything about *speaking* the protocol was right and
everything about *refusing* bad input was missing.

What that took: rejecting any RSV bit and any unassigned opcode; validating control frames
for length and FIN **before** reading the 126/127 length escapes, since for a control frame
those values are themselves the error; tracking fragmentation explicitly rather than
inferring it from a non-empty buffer, which an empty first fragment defeats; a UTF-8
validator that rejects overlong forms, surrogates and anything above U+10FFFF, applied when
FIN arrives rather than per frame, because a code point may straddle two of them; and close
codes checked against the receivable set, with the reason validated as UTF-8 too. A protocol
error now sends a Close frame carrying the right code - 1002 for framing, 1007 for bad
UTF-8 - before the connection goes.

The passing run is committed as `tests/websocket/baseline-before-validation.json`, so a
regression shows up as a diff rather than as a number nobody remembers.

The harness paid for itself before any of that: the first thing it reported was
`HTTP/1.1 400 missing port in HTTP Host header '127.0.0.1'`. The `Host:` header omitted the
port on anything but 80 and 443 - which is every dev server - and the failure was invisible
from JavaScript, because `setHMRUnavailableReason` gates its warning on having connected
once.

Not done: uploads other than a string body, incremental delivery (the whole response
arrives as one event), and cookies.

### Running the binary yourself

SAM gives a native app no console, which is why everything goes to `/tmp/<binary>.log`. To
watch it live instead, run the binary the way SAM would:

```sh
ares-do -d <tv> exec 'RN_WEBOS_LOG=- jailer -t native_devmode -i org.webosbrew.rn.example \
    -p /media/developer/apps/usr/palm/applications/org.webosbrew.rn.example \
    /media/developer/apps/usr/palm/applications/org.webosbrew.rn.example/rn-example'
```

`RN_WEBOS_LOG=-` keeps stdout; a path sends it elsewhere.

### Images, decoded somewhere else

Decoding a JPEG takes tens of milliseconds and a television draws a frame in sixteen, so
`platform/ImageLoader.cpp` decodes on a `QThreadPool` worker and delivers on the main
thread, posting the result back as an event. Remote images are fetched here too, over a
`QNetworkAccessManager` of their own rather than through the Networking module - that one
belongs to XMLHttpRequest and reports progress into the JavaScript event system, which an
`<Image>` has no use for.

Decoded images are cached, up to 48 MB, least-recently-asked-for dropped first. A grid of
artwork asks for the same picture repeatedly as focus moves through it, and a cache turns
the second request into a function call; an unbounded one on a device with a few hundred
megabytes free is a leak with a nicer name.

Views are watched, not captured: `QPointer` decides whether the callback runs, because on a
television a view is unmounted the moment its row scrolls away - often before its artwork
has finished decoding.

Two things this cost that are worth keeping:

**`data[0]` on a mutable `QByteArray` does not link.** Qt 5.15's headers turn `operator[]`
into a `QByteRef` whose deprecation warning calls
`QtPrivate::DeprecatedRefClassBehavior::warn`, which a TV's 5.12 does not export - so the
stub floor catches it at link time, which is exactly what it is for. `constData()` for
reading and `data()` for writing compile to the same thing and link everywhere. This comes
up wherever bytes are touched by index; the WebSocket frame masking hit it too.

**A Content-Type is not evidence.** `https://reactnative.dev/img/tiny_logo.png` answers
`200 image/png` with an ICO in the body - the first four bytes are `00 00 01 00`. Qt was
right to refuse it. The failure log prints the first four bytes for that reason: "could not
decode" alone reads like a bug in the decoder.

## Text entry, and LG's keyboard

`<TextInput>` works, and typing on it filters a list. What made it possible was one
environment variable:

```cpp
qputenv("QT_IM_MODULE", "wayland");
```

LG's on-screen keyboard is **MaliitServer**, which speaks the wayland text-input protocol,
and Qt reaches it through the platform input context plugin the TV ships at
`/usr/lib/plugins/platforminputcontexts`. Without `QT_IM_MODULE` naming that plugin, Qt
loads no input context at all and `QInputMethod::show()` is a **silent no-op** - the call
returns, nothing appears, nothing is logged, and `isVisible()` answers false. With it, an
item that has `ItemAcceptsInputMethod` and active focus raises the keyboard.

`isVisible()` still answers false immediately after `show()`; the keyboard arrives a moment
later. It is a request, not a command.

**The keyboard follows focus**, not a tap. A television has nothing to tap with, so an
input raises the keyboard the moment the remote lands on it - a deliberate difference from
a phone, and what makes a search field usable with five keys.

React Native has no cross-platform text input to build on: the renderer side is
`components/textinput/platform/{android,ios}` and `TextInput.js` branches on `Platform.OS`,
leaving its native component `undefined` for anything else. So webOS declares its own
component, `WebOSTextInput`, rather than borrowing Android's - which would bring a props
class full of things a television does not have and a shadow node that talks to Java. What
*is* borrowed is `BaseTextInputProps`, which sits in the shared part of that directory and
is genuinely cross-platform.

Not done at the time: selection and caret movement (the caret sat at the end),
`secureTextEntry` (it is a per-platform prop, not a shared one), multiline, and the
imperative `focus()`/`blur()` methods. All of those have since been done - see "A password
in plain text, and nineteen traits behind it" below for `secureTextEntry` and the rest of
what a per-platform props class turned out to be hiding.

### An oddity worth knowing: injected digits are not the digits

Keys injected with `ares-do key 9` arrive in Qt as `Qt::Key_8`, and `key 1` arrives as
`Qt::Key_Escape`. Arrows, OK and Back are unaffected, which is why nothing before this
noticed. Whether the skew is in the injection service or in the TV's keymap is not
established - but a test flow that types digits should verify what actually arrived.

## React Native's own tests, run on the television

ReactCommon ships thirty-six gtest suites and builds them with Buck, so the npm package
contains the sources and no way to build them. `tests/CMakeLists.txt` wires up the ones
this port rests on, and `scripts/run-tests-on-tv.sh` runs them on a device.

This is the difference between "the sample looked right" and evidence: the renderer is
being exercised on armv7, against a patched Hermes, with a folly built here rather than by
Meta's CI.

| suite | result on a 65UP7560 |
|---|---|
| mounting (Differentiator, ShadowTree lifecycle, stacking, state) | **55 passed** |
| core (layout, props, events, find-node-at-point) | 57 passed, 6 failed |
| graphics (colour, points, transforms) | **20 passed** |
| attributedstring | **5 passed** |
| uimanager (FabricUIManager, pointer events, find-by-tag) | **9 passed** |

The mounting suite is the one that matters most: its mutations are exactly what
`platform/MountingManager.cpp` consumes, so an error there would be wrong on every screen
in a way no screenshot would reveal. It includes `ShadowTreeLifecycleTest`, a randomised
stress test that runs for over two minutes on this hardware, and it passes.

**The six failures are all one thing, and it is not this platform.** `Sealable` is compiled
out of a release build:

```cpp
#ifndef REACT_NATIVE_DEBUG
class Sealable {
 public:
  inline bool getSealed() const { return true; }
```

`SealableTest`, `RawPropsTest` and `ShadowNodeTest` assert `getSealed() == false` and use
death tests that rely on assertions. A release build returns a literal `true` and does not
abort, so those tests cannot pass in release on *any* platform, Meta's own CI included.
Nothing about armv7 or webOS is involved.

**Each suite gets its own process**, which is why the runner is a script rather than one
command. Several fixtures override feature flags in their constructor, and React Native's
flag accessor throws if anything read a flag first - so one binary running several suites
fails every fixture after the first, with a message about flags rather than about ordering.
`FindShadowNodeByTagTest` looked like five failures until it was run alone, whereupon all
five passed, `ConcurrentFindAndCommitStress` included.

## AppState and Linking, and what "background" means on a television

`AppState` reports whether the app has the screen, and `Linking.openURL` hands a web
address to the TV's browser - both React Native's own APIs, with something webOS-shaped
underneath.

**A window's active state is the wrong source.** The obvious implementation watches
`QWindow::activeChanged`, and it never fires: LSM takes the surface away without the
compositor telling Qt the window stopped being active. An app that trusted it would keep
decoding video nobody can see. The right source is SAM, subscribed to:

```
luna://com.webos.applicationManager/getForegroundAppInfo   {"subscribe": true}
```

which is what added subscriptions to the luna layer - `HContext::multiple = 1` is the
entire difference between a call and a subscription.

**The key that backgrounds an app is META, not HOMEPAGE.** They are different buttons and
only one is an app switch: `LEFTMETA` (125, the launcher) backgrounds the app, while
`HOMEPAGE` (172) shows the home screen with SAM still reporting this app as foreground. A
lifecycle test built on HOMEPAGE proves nothing and looks like a bug in the app.

**An app must register for SAM's lifecycle, or it is killed and restarted on every
return.** This is the part worth getting right, and it took three wrong conclusions to
find.

Unregistered, SAM has no way to tell a running native app to come forward, so it launches a
fresh process - which for React Native means paying the whole startup cost again, bundle
evaluation included, and losing every piece of state the app held. **Registering is what
fixes that, and either interface version will do it**: measured on both, the process is
reused and the pid is unchanged across background and return.

**The version is the app's choice, and the platform reads it rather than deciding it.**
Some apps must use version 1. `appinfo.json` declares it, and webOS will say what an app
declared:

```
luna://com.webos.applicationManager/getAppInfo   {"id": "<appId>"}
   -> appInfo.nativeLifeCycleInterfaceVersion   (absent means 1)
```

That query is the right source, and SAM's launch arguments are not. SAM does name the
method in the JSON it passes as argv[1], but only when SAM is what started the app - run it
any other way and it would register with the wrong interface and hear nothing for the rest
of its life. `SDL-webOS` solved this first and asks `getAppInfo`; so does this.

The two interfaces differ in three ways, and a platform has to handle both:

| | version 1 | version 2 |
|---|---|---|
| register with | `registerNativeApp` | `registerApp` |
| event field | `message` | `event` |
| events | `registered`, `relaunch` | `registered`, `relaunch`, `pause`, `close` |

Registering with the wrong method is refused - `"wrong_version_interface_on_register"` in
`/var/log/messages` - and then nothing arrives and the restarts continue silently. Reading
only one of the two field names is the same failure with no log line at all.

Version 1 has no `pause`, which is why `AppState` is driven by the `getForegroundAppInfo`
subscription rather than by lifecycle events: that works under both, and an app under
version 1 still learns it lost the screen.

An app can ask which interface it is running under, because the two behave differently:

```js
NativeModules.LunaService.nativeLifeCycleInterfaceVersion   // 1 or 2
```

`webos_add_ipk(... LIFECYCLE_VERSION 1)` packages an app under the older one. Both are
exercised here rather than assumed: `rn-example` runs under 2 and `rn-official` under 1.

**Who the app is comes from the environment.** SAM sets `APPID` for every app it launches,
and that is the only source that is right for whichever binary is running - two apps built
from one `main.cpp` with a hard-coded id means one of them asking webOS about the other,
and getting the other's lifecycle interface back. That happened here.

**On relaunch the app must show its own window.** Nothing else will: under version 2 it was
paused rather than restarted, so the surface stays hidden and the viewer looks at the home
screen while a perfectly healthy process reports itself active. `showFullScreen()`,
`raise()` and `requestActivate()` on the relaunch event.

**Leave without unwinding.** `app.exec()` returns cleanly and then the destructors crash -
a ReactInstance holding a Hermes runtime that C++ still references, a Qt scene graph, a
thread pool, in an order nothing agrees on. On webOS that is not invisible: it is a fault
dialog in front of a viewer who just closed an app. `_exit()` after the loop, which is how
Android and iOS end a React Native process too. Verified: no fault report on close.

**libhelpers passes the `HContext`, not the userdata.** Its callbacks are declared
`(LSHandle*, LSMessage*, HContext*)` and the owner is read from `context->userdata`.
Casting that third argument straight to the owning struct appears to work whenever
`HContext` happens to be the struct's first member - which it was here, twice, until a
third callee stored something else in `userdata` and the same cast crashed at startup.

`Linking.openURL` asks the application manager to launch `com.webos.app.browser` with the
address as a parameter - there is no `xdg-open` on a television, and no way for an app to
draw someone else's page. `canOpenURL` answers true only for http and https, because
answering true for everything would let an app believe it can open a scheme this platform
has no handler for.

## Loading the bundle from Metro

`ares-do launch <appid> -p devServer=127.0.0.1:8081` makes the app fetch its bundle from
Metro instead of the ipk, which is verified working: the app renders, LogBox shows dev
warnings, and changing the JavaScript needs a relaunch rather than a rebuild-package-install
cycle.

Four things were needed, and three of them are the same shape as everything else on this
platform - a module React Native only ships per platform:

- **`DevSettings`**, asked for unconditionally under `__DEV__`. Its absence takes the app
  down at startup with `getEnforcing` before anything renders. `reload()` relaunches through
  SAM and leaves the process, because rebuilding a ReactInstance in place means tearing down
  a Hermes runtime everything still references.
- **`ReactDevToolsSettingsManager`**, which exists only as `.android.js` and `.ios.js`. This
  one is worth knowing because it fails *only in development*: the production bundle builds,
  the dev bundle does not resolve.
- **A root `index.js`**, since Metro serves `/index.bundle` from the project root and this
  repository's apps live in subdirectories.
- **A Metro `blockList`** for `build/`, `hermes/` and `third-party/`. Not an optimisation:
  `webos_add_ipk` deletes and recreates its staging directory on every package, Metro's
  watcher follows it, and the dev server dies with `ENOENT` on a directory that was there a
  moment ago.

**No inline source maps.** They take the dev bundle from 4 MB to 14 MB, and Metro still
serves the map separately at `/index.map` for anything that wants to symbolicate.

### Reaching the dev server from the TV

If the machine running Metro is a WSL2 VM, the television cannot open a connection to it -
outbound works, inbound to the VM does not. Rather than a firewall rule on the Windows host,
tunnel in the direction that does work:

```sh
ssh -N -R 8081:127.0.0.1:8081 root@<tv>
ares-do -d <tv> launch <appid> -p devServer=127.0.0.1:8081
```

The TV then talks to its own `127.0.0.1:8081`, forwarded back over the SSH connection this
machine opened.

### Fast Refresh, and the three faults behind one blank screen

It works: saving a component module changes the television with the process untouched.
`-p fastRefresh=true` turns it on, and `HMRClient.setup` has to be called by the platform -
nothing in React Native's JavaScript calls it, and Android and Apple call it from their own
dev support classes.

Getting there meant three faults, and the first one hid the other two.

**A dangling reference, which is why there was nothing to read.**
`ComponentDescriptorRegistry` holds a bare reference to the
`ComponentDescriptorProviderRegistry` that created it, and asks it for any component not in
its list. Ours was a local inside the `componentRegistryFactory` lambda, so it was destroyed
on the way out, and the first unregistered component called through a destroyed
`std::function`. The jump landed at `0x239e978` - inside no mapping in `/proc/self/maps` -
and the process was gone before anything it had printed was flushed. That is the whole
explanation for "alive process, blank screen, no error": the process was not alive, and the
log had been buffered away. Android keeps its provider registry on the registry holder for
exactly this reason; this one now lives on `ReactHost`.

Only development bundles reached it, because only they mount a component this platform did
not have.

**That component is `DebuggingOverlay`.** `AppContainer-dev` mounts it in every development
bundle whether an app asks for it or not, so it is not a debugging nicety - it decides
whether a dev bundle renders at all. It was already in our generated
`FBReactNativeSpec/ComponentDescriptors.h` and simply was not registered. It is now, and
`setComponentDescriptorProviderRequest` prints the name of any future one:

    [fabric] no component descriptor for <DebuggingOverlay>

which is the line that ended a day of guessing. Registering
`UnimplementedViewComponentDescriptor` as a fallback - what Android does - was tried first
and crashed inside the fallback itself; naming the real component was both cheaper and more
honest, since a fallback renders an empty box and explains nothing.

**`globalEvalWithSourceUrl` did not exist.** Metro hands every changed module to it, and the
only thing in React Native that installs it is `JSIExecutor` - the legacy bridge, which a
bridgeless app never constructs. Absent, `metro-runtime` falls back to a bare `eval()`,
which in Hermes evaluates in global scope and cannot see the bindings a module factory
closes over; the injection fails and metro asks for a full reload instead. `ReactHost`
installs it now.

Two smaller things came out of the same hunt. `wss` was the only scheme treated as secure,
and HMR opens `http://` - metro derives its socket URL from the dev server's own scheme and
never rewrites it - so an `https` dev server would have been spoken to in plaintext. And
`reload()` now says so before it `_exit()`s: a silent exit and a crash are the same thing in
a log, and Fast Refresh reaches that path whenever it cannot patch a module.

#### What a refresh boundary is, and why the entry point is one line

`examples/apps/basic/index.js` registers the app; `examples/apps/basic/App.js` is the component. A module that calls
`AppRegistry.registerComponent` is not a refresh boundary - React has no component there to
re-render - so editing it reloads the whole app, on every platform, correctly:

    [dev] reload: Fast Refresh - No root boundary <examples/apps/basic/index.js> <index.js>

Splitting the two is what makes an edit arrive without a restart, and it is the layout
`react-native init` generates for the same reason.

## The ecosystem test: react-navigation, unmodified

A sample written for this platform proves the platform can run that sample. The test that
means something is a library written for phones, by people who have never heard of webOS,
leaning on the parts of React Native a port is most likely to have faked. react-navigation
mounts, routes between screens, and pops on the remote's Back button, with no webOS in the
app's source - `examples/apps/navigation/` is what its own documentation would have you write.

Nothing about react-navigation was patched. Three things were needed underneath it.

**Gestures resolve themselves.** `@react-navigation/stack` ships `GestureHandler.js` beside
its `.android.js` and `.ios.js`, holding dummies over plain `<View>`. Metro finds the
neutral one for webos on its own, which is the right answer for a device with nothing to
swipe.

**react-native-screens is shimmed, not ported.** The package exists to hand each route to
the platform's own container - `UIViewController`, `Fragment` - so screens behind the top of
the stack can be detached. There is no such thing here, and the JavaScript stack already
copes with the package being absent by wrapping its `require` in a try/catch. What it cannot
cope with is Metro, which resolves imports while building the bundle rather than while
running it, and fails on the package's Apple-only files long before that catch could run.
`js/react-native-screens.webos.js` supplies what the JS stack uses. The native stack is
deliberately absent: there is nothing underneath it to be native.

**Safe-area insets are zero, and that is an answer.** The package exists for notches and
home indicators. A television window is entirely usable, and the panel is digital so nothing
is lost to overscan. A TV does have title-safe margins, around 5% in from each edge - but
that is a design decision an app makes with padding it can see, not an inset a platform
imposes, so it is not smuggled in.

Both are reached through `PLATFORM_PACKAGES` in `metro.config.js`, matched on the exact
module name - these are bare specifiers, and matching by suffix would catch every file in
the package.

### Back, and who owns it

react-navigation calls `BackHandler.addEventListener` the moment a navigator mounts, so Back
is the gate to the whole navigation ecosystem rather than a convenience. Four things had to
be true at once.

**The key has to be given to the app.** LSM answers Back itself - "Do you want to exit the
app?" - unless the surface says otherwise, and there are two mechanisms for saying so, only
one of which works. `wl_webos_shell`'s `set_key_mask` request is accepted, reports success,
and changes nothing; its own protocol description admits it "will eventually replace the
string property based key filtering". What works is the string property, set before the
surface is mapped:

    _WEBOS_ACCESS_POLICY_KEYS_BACK = "true"

which is what every shipping webOS app uses, SDL's own video driver included. Note also that
`KeyMaskDefault` (`0xFFFFFFF8`) *excludes* Home, Back and Exit - asking for the default is
asking not to have them.

**The key has the wrong name.** A television sends `Key_webOS_Back`, `0x01200003`, not
`Qt::Key_Back` - which is a browser's back button and never appears here. LG's codes are in
no header the NDK ships, but the TV states them itself, in the keymap its own compositor
loads:

    /usr/share/X11/xkb/symbols/lg_vndr/remotes
    key <IR_KEY_BACK>  { [ 0x01200003 ] };  // Qt::Key_webOS_Back

The rest of the remote is now named from the same source. `RN_WEBOS_KEYS=1` logs every key
with its code, so "the app never saw it" and "the app ignored it" can be told apart.

**The key has to be consumed**, or the shell acts on it as well. `KeyInput`'s handler returns
a bool for that. Only ever for a key the app asked for; Home is never taken.

**Something has to answer when no one claims it.** `BackHandler` is almost entirely
JavaScript - subscriptions called last-first, stopping at the first `true` - and the half
that is not is `DeviceEventManager.invokeDefaultBackPressHandler`. It asks SAM to close the
app rather than quitting outright, so the shutdown runs through the same `close` lifecycle
event a viewer pressing Home takes.

One trap comes with it, and it is an app's rather than a platform's: the handler must answer
*now*. Deciding inside a functional `setState` updater answers `false` every time, because
the updater has not run yet, and the app closes on the first Back press. react-navigation
keeps its stack outside React state for the same reason.

### Focus has to settle somewhere

Pushing a screen left nothing focused: the view holding the highlight went with the old
screen and nothing took its place, so the remote's OK did nothing until an arrow key woke
the focus model up. Focus is now settled once per mounting transaction - a screen arrives as
a batch, and choosing during one picks whichever view mounted first rather than whichever is
in front.

Deciding *where* is harder than it sounds, because the native tree does not look like the
React tree.

Asking whether the focused view still exists is not enough: the JavaScript stack only
detaches inactive screens on web, Android and Apple, so here the old screen stays mounted,
stays focusable, and is merely covered.

Asking for the frontmost root child with something focusable under it is right for the
navigator and wrong everywhere else, because React Native flattens views marked
`collapsable`. An ordinary app arrives with no container at all - `-p focusLog=1` says
`root children=13`, the buttons and LogBox's strip all siblings - and focus goes to LogBox,
which is genuinely last.

What works: restrict focus to the frontmost child that covers the **whole screen**, and only
when such a child exists. A navigator's top card is one; a flattened app has none, and
reading order over everything is then both the right answer and the only one available.

## Animated, and the frames it needs

React Native 0.86 ships a cross-platform C++ animated backend, so `useNativeDriver: true`
needs nothing webOS-specific - but it is off by default and needs two feature flags
(`cxxNativeAnimatedEnabled`, `useSharedAnimatedBackend`), set before anything reads one,
because the values cache on first use.

It also needs a clock. `SchedulerToolbox::animationChoreographer` is the animation half of
what `eventBeatFactory` is for events: React Native supplies the interface, the platform
supplies the frames. Leaving it null is not benign - `Scheduler`'s constructor calls
`setAnimationBackend` on it the moment the shared backend is enabled, and the fault lands at
address `0x4`. `WebOSAnimationChoreographer` rides `ReactHost::tick`, the frame already
running for React's own sake.

## console, and why every failure was silent

React Native's console polyfill replaces the runtime's console when and only when
`global.nativeLoggingHook` exists - checked once at bundle startup, which is why it has to
be installed before the bundle is evaluated rather than alongside the other modules.

Without it a `console.error` goes to LogBox and nowhere else, and LogBox is drawn by the
very tree that just failed to render: the app is blank, the log is empty, and the message
explaining why is sealed inside the thing that cannot draw it. Every silent failure in this
document was, in the end, found the hard way for want of one host function.

Fabric has an equivalent: `setComponentDescriptorProviderRequest` is consulted before the
registry gives up on a component, so a missing one now announces itself -

    [fabric] no component descriptor for <RNCSafeAreaProvider>

rather than arriving as a blank screen.

## Measured, on a 65UP7560

Numbers rather than adjectives. The app reports them itself - `platform/Startup.h` starts a
clock as `main`'s first statement - because timing a launch from outside measures the
launcher as much as the app.

### Start-up

|                      | source bundle | bytecode |
|----------------------|---------------|----------|
| read from disk       | 79 ms         | 77 ms    |
| evaluated            | 418 ms        | 95 ms    |
| first mounted frame  | 951 ms        | 228 ms   |
| resident memory      | 35 MB         | 34 MB    |

Parsing 830 KB of JavaScript is about 340 ms of a television's launch, and all of it goes
away: Hermes maps a `.hbc` and runs it. The bytecode is bigger on disk - 1.24 MB against
830 KB - which is a trade an app shipped in an ipk should always take, and `.hbc` is what
the build packages now.

"Evaluated" is measured by scheduling a task on the runtime executor immediately after
`loadScript`, not by timing the call: `loadScript` queues the evaluation, so timing it
measures the queueing. The first version of this table said 74 ms and was wrong.

### Frame rate

`-p fpsLog=1` counts `QQuickWindow::frameSwapped`, which is frames the scene graph actually
composited - a tick timer set to 16 ms proves only that a timer was set.

- **60 fps** steady with two `Animated` loops running, one on each driver.
- **60 fps** scrolling React Native's own new-app screen with the remote.

### Size

| | |
|---|---|
| ipk | 4.6 MB |
| installed | 11.0 MB |
| binary | 3.9 MB |
| libhermesvm.so | 3.9 MB |
| libstdc++.so.6 | 1.6 MB |
| libjsi.so | 400 KB |
| bundle, bytecode | 1.16 MB |

Everything shipped is **stripped on the way into the ipk** rather than at link time, so
build/ keeps the symbols and debug info that addr2line needs for a crash report - see
cmake/StripStaged.cmake. Unstripped, the same tree is 17.4 MB installed and 6.4 MB
packaged, which is to say that debug info was more than a third of what used to ship.

The source bundle is no longer packaged beside its own bytecode. The application reads the
.hbc whenever it is there, so the .js was 834 KB that was never read; it is still packaged
when no hermesc produced bytecode, which is the fallback rather than a choice.

For comparison, the reason Qt was chosen over Skia: Skia would have added about 15 MB to
that ipk, and every webOS television already has Qt because LSM is itself a Qt Quick
compositor.

### Memory

35 MB resident for the example in a release build, 78 MB with a development bundle - the
difference is LogBox, the HMR client, and the unminified source. 13 threads, most of them
Qt's and the image loader's pool.

## Video, and the one line that was missing

`<Video>` plays. The television decodes onto the plane behind the app, inside the rectangle
React laid out, with the UI composited around it - and the item itself draws nothing, so the
picture never enters Qt's scene graph.

What it needed, in the end, was two calls. One statement in `main`:

```cpp
app.setApplicationName(qgetenv("APPID"));
```

and `QVideoWindowControl::repaint()` after every `setDisplayRect()` - the backend does not
act on a new rectangle until it is asked to, so without it the plane keeps whatever geometry
it had, which at first is none.

Qt defaults the application name to the executable's - "rn-example", a string the television
has never heard of - and the media pipeline reads it when it builds a video connector. It
said so, clearly, hours before the penny dropped:

    avc.video VideoConnector  {"msg":"appId[undefined]"}
    avc.lsm   LSMConnector    {"msg":"windowId []"}
    avc.proxy checkValidation {"msg":"ERROR invalid parameters. windowId[]"}

With no app id there is nothing to attribute a video window to, so nothing is punched
through, and the picture is decoded into a plane nobody can see. Everything downstream of
that - the empty windowId, the refusal to take one afterwards, `windowType
[400:NormalWindow]` - was a consequence being read as the cause.

The lesson is worth more than the fix: **a pipeline that reaches the "play" state and
reports a position is a pipeline that works, and a missing picture is then a compositing
problem, not a playback one.** Every hour spent on load payloads after `mediaState: play`
first appeared was an hour spent in the wrong half of the system. LG's own QtQuick sample
sets the application name as its second statement, which is exactly the sort of line that
looks like boilerplate and is not.

### Nothing else in the code is left over

Both were found by bisection after the fact, and everything that turned out not to matter is
gone rather than left in place looking load-bearing: Eos.Items' `PunchThrough`,
`QDeclarativeVideoOutput`, the `wl_webos_foreign` binding in `qt5/`, the standalone video
probe, the dlopen machinery and the libdl link that went with them. The first bisection
disabled two things and removed a third by accident, which is how `repaint()` was found -
worth remembering that a bisection which changes two things proves nothing.

### What was ruled out on the way

Each of these was tried on hardware and changed nothing, which is worth recording so nobody
repeats them: `option.autoConnect`; `_WEBOS_WINDOW_CLASS = "1"`, which is what SDL's webOS
driver sets; `_WEBOS_WINDOW_TYPE = _WEBOS_WINDOW_TYPE_CARD`; re-issuing `play` after load
completes; `setWindowId` and `setAppId` as luna methods after load - too late, the sink is
built during load; `setWinId`; `setFullScreen`; Eos.Items' own `PunchThrough` item;
`QDeclarativeVideoOutput` attached to the player; and a reboot, in case six leaked pipelines
had wedged the plane. They had not.

### What did work, and how it was found

**The route decides the payload.** There are two ways into this pipeline and they disagree
about the payload's *type*. Feeding elementary streams through `StarfishMediaAPIs` - what
webosbrew/samples' `media/smp` does - hands over a **string** that starfish parses itself,
wrapped in a one-element `"args"` array. `com.webos.media` parses the payload **object**
instead and builds starfish's message from it. Send a string here and the load succeeds, the
pipeline reaches `play`, and the picture is decoded into no window at all, while starfish
complains a long way from the app that `"There is no appId"`.

**The keys came from the television.** `/usr/lib/qt5/plugins/mediaservice/libqtmultimedia_umedia.so`
is LG's own Qt backend for this service, driving it through `WebOSExported` - the same
approach - so its strings answer the questions: `option`, `appId`, `windowId`,
`videoDisplayMode`, `mediaTransportType`, `avSink`. It even carries the message for the case
this had to handle anyway: *"Window ID from LSM is not received yet! Will load media once
available"*.

The complete option schema is in starfish's own strings, and is worth knowing about:

    option.appId  option.windowId  option.windowType  option.avSink
    option.avSink.videoSink.type          main_video | sub_video
    option.avSink.videoSink.scalingQuality  high | medium
    option.avSink.videoSink.showPrerollFrame
    option.audioActivate  option.autoConnect
    option.subtitle.show | .uri | .languageCode
    option.adaptiveStreaming

**`avSink` is not optional.** Without it the connector reports `sinkInfo is empty` and never
connects - which looks like a video that will not play rather than one that was never wired
to an output.

**`setWindowId` after load is too late.** The sink is built during load, when the video track
is discovered; one made without a window stays without one.

**And the surface has to be see-through.** This is the part worth stating clearly, because it
is where the design decision is. Punching through is a *request about a region* - the app
does not have to be transparent everywhere, which is what SDL's driver does and what a UI
cannot afford. But the pixels in that region still need no alpha. So the window clears to
transparent with an alpha buffer, and an app paints its own background in its root view,
which is what a React Native app does anyway. Every other example was checked after the
change and looks identical.

### The plumbing

`qt5/webos_foreign.h` binds `wl_webos_foreign` the way `webos_shell.h` binds the shell:
mangled symbols, weak, checked before use, because none of this exists before webOS 5.
`export_element` returns the object, so nothing has to guess `sizeof(WebOSExported)`.
`getWindowId()` is declared returning `QString` so the compiler generates the hidden-pointer
return the member function uses; the alternative, an out-parameter, puts the arguments in the
wrong registers and corrupts the stack quietly.

The export and the window id were proven before any of Fabric was involved, by a standalone
probe - Qt and libhelpers, no React Native. That probe was removed once the real thing
worked, so this paragraph is the record of it and `probes/` is not.

## View backgrounds, borders and corners, as a distance field

`WebOSView` painted its own background: a `QPainter` pass over a `QImage`, uploaded with
`createTextureFromImage` and cached behind a dirty flag. It was correct - the border
geometry in particular was hard won, and `git log` on `WebOSView.cpp` is worth reading for
it - but it was a texture per view, re-rasterised whenever a colour or a size changed. A
list of rounded cards re-uploaded a texture per card per scroll, on an armv7 core, while
the GPU that was about to draw them sat idle.

`WebOSDecorationMaterial` evaluates the shape per fragment instead, from thirteen uniform
vectors. A colour change costs a uniform; a resize costs nothing at all.

**A plain colour with square corners still uses `QSGRectangleNode`**, which the renderer
batches with every other rectangle in the scene. There is no reason to run a distance field
over a rectangle, and most views are rectangles.

**The corners are elliptical**, because React Native allows a horizontal and a vertical
radius per corner. There is no closed form for the distance to an ellipse worth having in a
fragment shader, so this takes the implicit function `|q/r| - 1` and divides by the length
of its gradient - the standard first-order approximation, exact on the axes and within a
fraction of a pixel elsewhere, which is all an antialiased edge needs.

**The four border colours come out better than the painter managed.** The painter built a
ring, cut it into four mitred wedges, and then had to grow each wedge by 0.75px about its
own centre so that neighbouring antialiased fills would overlap instead of leaving a seam.
The shader has no seams to hide: each fragment tests which wedge it is in and picks one
colour. The mitre apexes are still computed on the CPU, because that arithmetic is per view
rather than per fragment.

**Antialiasing width is a uniform, not `fwidth()`.** Derivatives are an extension on GLES 2
(`GL_OES_standard_derivatives`) and this port does not get to assume it. The width is
derived from the render state instead: the combined matrix maps item coordinates to clip
space and clip space spans the viewport, so a matrix column scaled by half the viewport is
the device-pixel length of one item unit. Exact rather than merely available.

### Two traps, both of which cost a build cycle each

**The batch renderer rewrites vertex positions.** The obvious way to give a fragment shader
the position within the item is to read back `aVertex.xy`, since the geometry is already in
item coordinates. It works for exactly as long as every node is drawn on its own. The
moment Qt merges several nodes into one draw call it transforms their vertices into root
coordinates, `aVertex.xy` stops being item-local, and the distance field is evaluated
somewhere else entirely - so the shape vanishes for every merged node and survives only on
whichever one happened to be batched alone. That is a confusing thing to look at: most of
the screen is empty and one view is perfect. Texture coordinates are passed through
untouched, so the local position travels as a second attribute.

**`isOpacityDirty()` is not "has this shader been given an opacity".** The dirty flags are
relative to the previous batch drawn with the same shader, so the second batch reports
opacity clean while carrying uniforms this program has never been set. Guarding
`qt_Opacity` behind the flag leaves it at zero and everything after the first batch is
invisible. Two `setUniformValue` calls are cheaper than the bug.

## Rounded clipping, without a stencil buffer

`overflow: hidden` used to clip to a rectangle and square off any radius, and a border
radius did not clip its content at all - an `<Image>` with `borderRadius` had square
corners, and a child painting over a rounded corner squared it off again.

Qt cannot fix this. `QQuickItem::setClip` takes no shape, and a non-rectangular clip in Qt
5.12 is a stencil clip - on hardware that reports `stencil buffer support missing` at
startup, and crashes inside `QSGBatchRenderer::Renderer::updateStencilClip` when a clipped
item is also rotated. So clipping here is a **mask in the fragment shader**: every material
that draws content can multiply its premultiplied result by the coverage of a rounded
rectangle. Multiplying premultiplied output is the right operation - it cuts colour and
alpha together, so a masked edge fades out instead of darkening towards black.

`WebOSRoundedRect.h` holds the shape and the GLSL once. Three materials share it, and they
must agree to the pixel or a border drawn by one will not line up with content masked by
another.

**Qt's own clip is still used where it is both correct and cheap**: square corners, no
rotation, where it is an axis-aligned scissor rectangle and costs nothing. Everything else
goes through the mask.

**The clip is the padding box, not the border box.** That is the CSS rule, and it is what
leaves a border on a clipping container visible instead of letting the content paint over
it. It uses the same inner radii as the border's own inside edge, so the two line up
exactly.

**A clipped view cannot take the fast path.** A plain colour with square corners would
otherwise be a `QSGRectangleNode`, which has nowhere to put a mask - so a view inside a
rounded clipping ancestor is promoted to the decoration material even when it has no
decoration of its own. Missing this is why the first attempt clipped nothing: the test
child was a flat colour.

**Text moved onto the same material.** It was a `QSGSimpleTextureNode`, whose material has
no mask, so a label inside a rounded card leaked past the corner. It is now a geometry node
with the image material, which also unifies the two texture-drawing paths.

**Clipping is a shader variant, not a flag.** The decoration shader already used thirteen
uniform vectors and GLES 2 guarantees only sixteen to a fragment shader, so the clip's three
more are compiled in only when something is actually clipped. Two `QSGMaterialType`s, so Qt
caches one shader per variant.

### What it does not do

* **Only the nearest clipping ancestor.** Nesting two rounded clips honours the inner one.
  Both would mean either a second set of uniforms or intersecting two distance fields, and
  neither has earned its cost.
* **A rotated *ancestor* is approximated** by the bounding box of its mapped rectangle,
  which is what `mapRectFromItem` returns. A rotated clipping container with rotated
  children inside it is the case that suffers. A rotated container whose children share its
  rotation - by far the common one - is exact, and no longer crashes.
* **`<Video>` is not clipped.** It is a hardware plane, not a texture this renderer owns.

## Drop shadows, without a blur pass

`boxShadow`, `shadowColor`/`shadowOffset`/`shadowOpacity`/`shadowRadius` and `elevation`
were all unread; all of them rendered nothing at all.

`WebOSBlurPass` exists and would work - render the shape to a texture, blur it separably,
draw the result - but a shadow's shape is known analytically, and there is no reason to
compute a Gaussian blur of a known shape by sampling it. **The blurred coverage of a
straight edge at signed distance d is exactly the Gaussian CDF of -d/sigma**, and the
logistic function with a scale of 1.702 approximates that CDF to better than half a
percent. So a shadow is one `exp()` per fragment: no render target, no second pass, no
texture, and a cost that does not grow with the blur radius.

Corners are approximate - the true blur of a corner is not the blur of its distance - but
the error is well under a pixel at the radii and blurs interfaces use, and it is the
approximation every real-time renderer makes.

**One node per shadow.** React Native takes a list of them, and the alternative is a set of
uniforms per shadow in one shader: GLES 2 guarantees sixteen uniform vectors to a fragment
shader and the view decoration already uses thirteen.

**The iOS quartet folds into the same list** rather than getting its own path. One
conversion is worth knowing: CSS blurs over a *radius* and a Gaussian standard deviation is
half of it, while iOS's `shadowRadius` is already the standard deviation - so it is doubled
on the way in to arrive at the same place after the halving.

**`elevation` is not implemented, and cannot be.** It is not in `BaseViewProps`: it lives in
Android's `HostPlatformViewProps` and never reaches a C++ renderer on any other platform.
An app that wants a shadow on a television writes `boxShadow` or the iOS props.

**Spread grows the corner radius too.** A shape grown by n has corners n larger, which is
what keeps a spread shadow parallel to the edge it came from rather than bulging at the
corners.

### Ordering, which took two attempts

An outer shadow goes behind the background and an inset one in front of it, and both are
prepended - so `updateBackground` has to run *first*, or it prepends itself in front of its
own shadows and every card comes out with its shadow painted over it.

Getting that wrong the other way is quieter: an inset shadow drawn behind an opaque
background is not visible at all. It is inside the surface it is meant to be inside, so it
has to be in front of it.

CSS paints an inset shadow above the background and below the border. This draws background
and border in one node, so an inset shadow sits over the border too.

## Gradient backgrounds

`backgroundImage` carries CSS gradients - `std::vector<BackgroundImage>`, where each entry
is a `LinearGradient` or a `RadialGradient` - and none of it was read. Nor were
`backgroundSize`, `backgroundPosition` or `backgroundRepeat`, which only apply to raster
backgrounds React Native does not put in this prop.

One node per gradient, over the background colour and under everything else, which is where
CSS puts a background image. The area filled is the padding box, so a border draws over the
gradient rather than being covered by it.

**The colour ramp is a 256x1 texture, not a set of uniforms**, and that is a deliberate
exception to this port's rule about not building images on the CPU. The rule is about
rasterising *content* per pixel per frame; this is a lookup table rebuilt only when the
gradient changes. It buys three things uniforms do not: any number of stops rather than a
fixed maximum, exact stop positions instead of a shader unrolling a search, and
interpolation in premultiplied space - which is what CSS specifies for stops of differing
alpha, and what an `ARGB32_Premultiplied` image gives for free. It also keeps the shader
inside the sixteen uniform vectors GLES 2 guarantees.

**Stop resolution follows CSS.** A stop with no position takes one: first defaults to the
start of the line, last to the end, and a run in between is spread evenly across the gap.
The list is then forced non-decreasing, because a stop can never move behind the one before
it - `red 60%, blue 40%` is a hard edge at 60%, not a reversal.

**The gradient line is the CSS one.** Zero degrees points to the top and the angle runs
clockwise, so the direction in item coordinates - y downward - is `(sin, -cos)`. The line is
as long as the box measured along it, which is what makes the first and last stop land
exactly on the corners the gradient is meant to reach. The direction handed to the shader is
already divided by that length, so a fragment costs one dot product.

**A corner keyword is an angle that depends on the box.** `to top right` is not 45 degrees:
the gradient line has to be perpendicular to the diagonal joining the two neighbouring
corners, which puts it at `atan2(width, height)` from vertical.

**Radial sizing follows the keywords.** `closest-side` and `farthest-side` are the distances
to the edges; the corner keywords keep the aspect ratio of the matching side pair and scale
until the ellipse passes through that corner, which is why a corner gradient is not simply a
side gradient made bigger. A circle takes the min or max of the two instead. The shader
divides by the two radii, which turns an ellipse back into a circle.

## CSS colour filters

`filter` was unread. It is a chain - `filter: grayscale(0.5) saturate(2)` - and every entry
except `blur()` and `dropShadow()` is an affine transform of the colour, so the whole chain
composes into one 4x5 matrix on the CPU. A fragment then costs one matrix multiply however
long the chain.

That composition is what lets most of this port apply filters **with no shader work at
all**:

* a background or border is a uniform colour, so filtering it is one `apply()` and nothing
  else changes - including on the `QSGRectangleNode` fast path, which stays fast
* a gradient is a 256-entry ramp, so filtering it is 256 `apply()` calls while the ramp is
  built
* only textures - images and text - carry the matrix into the shader, and those materials
  had the uniform room

Without that, `filter` would have needed five more uniform vectors in a decoration shader
that already used thirteen of the sixteen GLES 2 guarantees.

The matrices are the ones in the Filter Effects specification, so a filtered colour matches
a browser. Measured against `#ff6b3d`: `grayscale(1)` gives 135, which is its exact
luminance; `invert(1)` gives exactly 255 minus each channel; `contrast(2)` gives 86.5 for a
channel at 107.

**In the shader the filter is applied to straight alpha**, dividing the premultiplied colour
out and putting it back. Filtering premultiplied would drag anything translucent towards
black.

`dropShadow()` is folded into the same list `boxShadow` uses rather than implemented twice -
its third argument is a standard deviation rather than a CSS blur radius, so it is doubled
on the way in. `blur()` on an `<Image>` is what `blurRadius` already does.

### What filter does NOT do

**It does not reach descendants.** CSS applies a filter to the element *and its subtree*;
this applies it to what the element draws itself. For a leaf - an `<Image>`, a `<Text>`, a
`<View>` with a background - that is the whole of it and the result is exact. A filtered
container with children will filter its own background and not the children.

Doing it properly means rendering the subtree to a texture, and Qt offers no public way:
`QQuickItem::grabToImage()` is asynchronous and goes through the CPU, `ShaderEffectSource`
is QML, and `QSGLayer` is private API. `mixBlendMode` below hit the same wall and got
round it, but only because the blending hardware could do the compositing itself - which is
no help to a filter chain.

## mixBlendMode: fifteen modes the blending hardware already knew

This sat unimplemented for a long time behind a question nobody could answer from a desktop.
A blend mode composites an element against what is ALREADY IN THE FRAMEBUFFER behind it, and
a fragment shader cannot ordinarily read the framebuffer it is writing to. Three ways round
that were on the table, and each looked shut:

1. **Fixed-function blending** appeared to cover six of the seventeen modes. `QSGMaterial::Flag`
   has exactly one blending control, `Blending`, on or off; there is no public way to ask for
   an equation, and setting GL state inside `updateState()` leaks into the next batch because
   Qt owns blend state per pass.
2. **Reading the backdrop from a render target** is how browsers do it and needs `QSGLayer`,
   which is private API. The firmware exports it, but private symbols are not ABI-stable
   across the Qt versions televisions ship - and avoiding that is the whole reason this port
   compiles against public API only.
3. **`EXT_shader_framebuffer_fetch`** would make every mode expressible for nothing, and
   whether the television had it could not be settled on the host.

So the set was asked. `reportOpenGLCapabilities()` in `platform/CrashHandler.cpp` prints what
the GPU can do, behind `RN_WEBOS_GL=1` or `-p glLog=1`, and the up7560 answered:

    [gl] vendor   ARM
    [gl] renderer Mali-G52
    [gl] version  OpenGL ES 3.2 v1.r23p0-01rel0.Bifrost-20230720.87cbbce
    [gl] GL_EXT_shader_framebuffer_fetch        NO
    [gl] GL_ARM_shader_framebuffer_fetch        yes
    [gl] GL_KHR_blend_equation_advanced         yes
    [gl] GL_KHR_blend_equation_advanced_coherent yes

Route 3 was there under ARM's name rather than EXT's. But the better answer is the line below
it: **`KHR_blend_equation_advanced` is the Photoshop blend set as blend EQUATIONS**, run by
the blending hardware after the shader has finished. Fifteen of the seventeen CSS modes are
one `glBlendEquation` call - `normal` is what everything already does and `plus-lighter` is
`glBlendFunc(GL_ONE, GL_ONE)` - so all seventeen work, nothing reads the destination, nothing
is drawn twice, and the cost is a state change. The `_coherent` variant means overlapping
draws need no barrier between them. It also assumes a premultiplied source and uncorrelated
overlap, which is exactly how Qt's scene graph composites, so no colour is converted going in.

### Two things had to be solved anyway

**The blend state must not leak.** This was objection 1, and the answer is
`QSGMaterialShader::deactivate()` - public Qt 5.0 API, called by the batch renderer when it
stops using a shader, both when it switches to another and once at the end of the pass.
Setting the equation in `updateState()` and putting it back in `deactivate()` brackets exactly
the draws that wanted it. Materials also compare unequal across modes, so the renderer never
merges a multiply batch into a normal one. The blend example's last row is the test: a white
bar and an unblended orange square drawn after every blended swatch, which come out white and
orange.

**The shader has to consent.** An advanced equation is not something the shader participates
in, but it still has to declare a `blend_support` layout qualifier, or the spec says the
result is undefined. On Mali undefined turns out to mean *nothing is drawn*: the first run on
the television showed fifteen empty swatches beside a correct `normal` and a correct
`plus-lighter`. ESSL 1.00 has no syntax for the qualifier, so `es310VertexShader()` and
`es310FragmentShader()` in `platform/WebOSBlendMode.cpp` translate a shader to ESSL 3.10 -
`attribute` and `varying` become `in` and `out`, `gl_FragColor` becomes a declared output,
`texture2D` becomes `texture` - and add it. Each material keeps one copy of its GLSL rather
than two to be edited in step. Only materials actually asked to blend get the converted
shader, each behind its own `QSGMaterialType`, because a tile-based GPU pays to read back the
tile for any draw declaring `blend_support` and there is no reason for every view to pay it.

### What it does not do

CSS blends an element as a GROUP: the subtree is composited to a layer and the layer is
blended once. This blends each draw against the framebuffer as it goes, which is the same
result whenever the subtree does not overlap itself and differs where it does - two
overlapping children each blend with the backdrop rather than with the group. Getting that
exact needs the render target this port cannot have, the same wall `filter` hits above.

A mode set on a container does reach its descendants, which is the useful half of group
semantics; `WebOSView::effectiveBlendMode()` walks up to the nearest ancestor that set one.
Text inside a blended subtree is the exception - it is drawn with Qt's own text material,
which knows nothing about any of this.

### isolation, and the layer that was reachable after all

`isolation: isolate` asks for a subtree to be composited on its own before it reaches the
page, so that blending inside it sees the group rather than everything painted behind it.
That needs a render target, and the three obvious ways to get one are all shut:
`grabToImage()` is asynchronous and goes through the CPU, `ShaderEffectSource` is QML, and
`QSGLayer` is private API whose useful methods are pure virtuals - so using it means trusting
that the vtable slot order has not moved across every Qt version a television ships, which
the symbol dumps cannot tell you and which would break silently if it were wrong.

Qt has the thing already, though: `QQuickItem`'s own `layer` renders an item and its children
into an FBO and draws the result as a texture. Reaching it from C++ looks shut too, and the
last step is the interesting one:

- `QQuickItemLayer` is declared in a private header, so it cannot be named.
- The `layer` property is declared with `Q_PRIVATE_PROPERTY`, which does put a real property
  on `QQuickItem`'s metaobject - `indexOfProperty("layer")` finds it at runtime.
- But `QQuickItemLayer*` is never registered with the meta-type system. `userType()` is 0,
  and `QMetaProperty::read()` gives up and returns an invalid `QVariant`. This is where the
  route looks closed, and it is not.
- `QMetaObject::metacall` is public, and `argv[0]` is the raw slot the getter writes into,
  with no `QVariant` in the middle. The unregistered type stops mattering. From there
  `enabled` is an ordinary bool property, set by name.

`WebOSView::setLayerEnabled` is those four lines. Everything in it is resolved by NAME at run
time - the property index comes from the metaobject, never from a header - which is what
makes it safe across the Qt versions televisions ship, and is exactly what QSGLayer would not
have been. It costs nothing at the floor: `rn-example-verify` still reports nothing from
webOS 3.4.0 up. An item that never isolates never touches the metaobject at all.

See `examples/rendering/iso`. Both cards are identical apart from the one word, and the blended square
is `plus-lighter`, so what it lands on is obvious: un-isolated it adds to the bright stripe
behind the card and blows out; isolated it has nothing behind it to add to and stays orange.
The card has to be TRANSPARENT for the test to mean anything - the first version of it gave
the card a background, so the square blended against that in both cases and the two looked
identical.

**What this does not fix.** A layer gives the subtree its own target, but Qt draws the
resulting texture with Qt's material, and this port has no hook on that draw. So group
blending is still per-fragment, `filter` still does not reach descendants, and text in a
blended subtree still does not blend - all three want control of how the layer is composited,
not merely that a layer exists.

Three things about that were established by experiment rather than by reading, and they are
worth writing down because they turn "somehow draw it ourselves" into a shape:

1. **The texture is reachable, entirely publicly.** With a layer enabled,
   `QQuickItem::isTextureProvider()` returns true and `textureProvider()->texture()` hands
   back a `QSGTexture` of exactly the item's size, with alpha. Both methods are public
   virtuals on `QQuickItem` and both are exported by the firmware right down to Qt 5.4.1,
   the current floor. `WebOSImageMaterial` already knows how to draw a `QSGTexture` with a
   colour filter and a blend mode, so the material half is done.
2. **Qt's drawer can be suppressed.** `layer.enabled` inserts a `QQuickShaderEffectSource`
   as a sibling immediately after the item, and hiding it makes the isolated content vanish
   completely - so it is the only thing drawing that texture, and the slot is free. Note it
   does not exist yet when `applyProps` runs: a view has its props applied before it is
   inserted into the tree, so `parentItem()` is still null at that point and anything
   looking for the sibling has to happen later.
3. **The draw cannot come from the item itself.** This is the constraint that shapes
   everything. The item's own node tree is what gets rendered INTO the layer, so a texture
   node added there would be drawing the layer inside the layer. It cannot come from the
   parent either, without breaking z-order - a parent's node is drawn before all of its
   children, so a composited child would sink beneath its siblings. It has to be a sibling
   at the right stacking position, which is exactly why Qt builds one.

So the remaining work looked like a small item of this port's own that draws another item's
layer texture with this port's material. That was built, and it does not work, for a reason
worth recording because it is not any of the obvious ones.

**A layer texture drawn from a node that is not Qt's own effect source comes out wrong.**
It renders at the right width and about a fifth of its height. Everything that could
plausibly explain that was ruled out by test:

- the texture CONTENT is correct - read back with glReadPixels into a PNG, it is exactly the
  220x120 picture it should be
- the geometry is correct - the built quad prints as (0,0)-(220,120), stride 24, 4 vertices
- the item is correct - the same sibling item, at the same size, drawing a flat
  QSGSimpleRectNode instead, fills its bounds exactly
- the material is not ours - Qt's own QSGSimpleTextureNode gives the identical sliver
- it is not the inherited clip, not a stale texture pointer (polled at 10Hz), and not the
  atlas (normalizedTextureSubRect is 0,0 1x1)
- and it is not the parenting, which was the first suspicion: the isolating view's parent
  really is QQuickRootItem, because React Native flattens the wrapper views away

So the only variable left is what the node IS. Drawing the same texture, at the same size,
in the same frame: Qt's effect source gets it right and anything else gets a sliver. The
likely mechanism is that a QSGLayer is not an ordinary texture - it has scheduleUpdate() and
a bind() that expect to be driven by the layer's own node - and satisfying that from outside
means reaching into exactly the private machinery this port exists to avoid.

**The conclusion is to leave it.** What it would buy is three approximations made exact:
group blending where a subtree overlaps itself, `filter` on descendants, and text inside a
blended subtree. Each is documented above, each is the approximation every non-layered
renderer makes, and none is worth coupling this port to Qt's layer internals. `isolation`
already works, because it needs only that a layer EXIST - not that anyone but Qt draw it.

That was the last route open, and it is closed deliberately rather than merely unbuilt:
**settled as not worth it; revisit only if the approximation actually bites an app.**

### One trap worth naming

`needsDecorationMaterial()` has to return true when a blend mode is active. A view with no
radius and no border is otherwise drawn as a plain `QSGGeometryNode` with Qt's
`QSGFlatColorMaterial`, which has no idea there is an equation to set - so a square-cornered
view with `mixBlendMode` would draw perfectly normally and read as the prop being ignored.
The blend example missed this on its first pass only because every swatch in it happened to
have a corner radius; the bug showed up the moment a test used square children.

`examples/rendering/blend` is the whole of it: one swatch per mode over a dark/mid/light backdrop, an
inherited case, and the leak test.

## Asking the app what it wanted

There was a check for unimplemented *components* - `RN_WEBOS_COMPONENTS=1` prints
`plain view for <X>` when one falls back to a plain view - and nothing for props. Props are
where the gaps are: a component either exists or it does not, but a component can exist and
quietly ignore two thirds of what is set on it.

Reading the source to find those does not work well. Grepping `platform/` for a prop name
matches comments as readily as code, so it over-reports - every "N of M props" figure
produced that way is an upper bound. Worse, it cannot see the case that matters most: an app
using a prop nobody thought to look for.

`PropAudit` asks the app instead. For every mounted view it compares the props against a
**default-constructed instance of the same type**; anything that differs is something the
app deliberately set. That is checked against an explicit table of what this platform reads,
and anything set-but-not-read is reported once per component and prop:

    [props] 9 set by the app and not implemented, 1 not applicable to this platform
    [props] Image: zIndex
    [props] ScrollView: alwaysBounceVertical (not applicable on a television)
    [props] ScrollView: keyboardDismissMode
    [props] View: accessibilityState

The table is written by hand, because there is no way to observe "the renderer read this
field". That is a small maintenance cost with a useful property: implementing a prop means
**deleting** a line, and a line that should have been deleted shows up as a prop reported
missing when it is not.

Three states, not two. `NotApplicable` is for props a television cannot honour - `bounces`,
`pinchGestureEnabled`, `cursor` - and naming them is the point: it stops someone
implementing them and stops the next person wondering why they were skipped.

**What it found immediately.** `accessibilityState` is set by every single example in this
repository, and `onLayout` by most - both of which had been filed as low-priority work
because a static scan gives no sense of how often anything is used. `zIndex` shows up in the
navigation example, where sibling paint order actually matters. That reordering is the
point of the tool.

**One trap in writing it**, worth knowing because it produces convincing nonsense: the
report runs from `std::atexit`, and an atexit handler registered *before* a static is
constructed runs *after* that static's destructor. The findings container therefore has to
outlive normal static destruction - it is deliberately leaked - or the report prints
garbage component names read out of freed memory.

## What the remote is allowed to land on

Focusability was one line: `focusable_ = props.accessible`. React Native's `accessible`
means "this is an element a user interacts with", `<Pressable>` sets it by default, and that
is what makes an ordinary React Native app navigable by remote with no webOS-specific prop -
so it is the right foundation. On its own it let focus land on things that cannot be used.

The prop audit is what surfaced this: `accessibilityState` is set by **every** example in
this repository, and none of it was read. On a television these are not really accessibility
props - they are focus behaviour, because the remote *is* the pointer.

* **`accessibilityState.disabled`** stops a view being focusable. A disabled control that
  still takes focus is worse than one that is skipped: the remote lands on it, nothing
  happens, and the app reads as broken.
* **`accessibilityElementsHidden`** and **`importantForAccessibility`** of `no` or
  `no-hide-descendants` do the same. Hidden from assistive technology and hidden from the
  remote are the same thing here.
* **`accessibilityRole`** excludes a short list of roles that describe content rather than a
  control: `none`, `text`, `header`, `image`, `summary`, `alert`, `progressbar`, `timer`,
  `list`, `paragraph`, `heading`.

That list is deliberately short. Wrongly excluding a role gives an app that cannot be
navigated; wrongly including one gives a remote that stops somewhere useless - and only the
first is serious. Anything not named keeps the old behaviour, so this cannot make an app
less navigable than it was.

Nothing extra was needed to drop focus from a control that becomes disabled while holding
it: `MountingManager` already calls `FocusManager::viewUpdated` after every `applyToView`,
and that is exactly what it is for.

`accessibilityState`'s other members - `selected`, `checked`, `expanded`, `busy` - are
parsed and unused. They are what a control should look like and announce, and with no
screen reader to announce to and the look being the app's own styling, there is nothing yet
for the platform to do with them.

## Two props that were never missing

The prop audit reported `onLayout` and `zIndex` as set-but-not-implemented, and both were
already working. The audit was not wrong about what it observed - neither prop is read
anywhere in `platform/` - it was wrong about what that means, and so was the table it checks
against, which this port wrote.

**React Native's own C++ does more above the renderer than is obvious.**

* `onLayout` is emitted by the **shadow tree** (`ShadowTree.cpp:574`), which checks
  `viewProps.onLayout` and calls the event emitter itself. A renderer that also emits it
  produces two events per layout.
* `zIndex` becomes paint order before any mutation exists: `ConcreteViewShadowNode` sets
  `orderIndex_` from it and the tree sorts children, so the mounting layer receives them
  already in the right order and simply inserting them is correct.
* `collapsable` and `collapsableChildren` remove views entirely, in `ViewShadowNode` - a
  renderer never sees what flattening took away.

Implementing `onLayout` a second time was instructive twice over. The duplicate was obvious
once the events were logged, but the second event was also **wrong**: it reported the frame
origin from the mounting layer, which is the position after flattening - `(30, 30)` for a
view whose wrapper had been flattened away - where React Native reports position relative to
the parent in the *shadow* tree, which was `(0, 0)`. The version that already existed was the
correct one.

So `Handled` in that table means **the app gets the behaviour**, not that this renderer
provides it. The comment at the top of the enum says so now, because the failure mode is
quiet: a prop absent from `platform/` looks missing to every kind of search, static or
runtime, and the only way to find out is to set it and look.

## ScrollView props, which never arrived at all

`ScrollViewProps` was never applied. `MountingManager` cast to `ViewProps`, called
`applyProps`, and stopped - so every scroll-specific prop was dropped before the scroll view
could have read it. That is why the prop scan found only `contentOffset` "read": the name
appeared in `emitScrollEvent`, in a comment about what the event carries.

Now applied: `scrollEnabled`, `contentOffset`, `contentInset`, `scrollIndicatorInsets`,
`showsVerticalScrollIndicator`, `showsHorizontalScrollIndicator`, `indicatorStyle`,
`scrollEventThrottle` and `centerContent`.

**`scrollEnabled` turns off dragging, not scrolling.** `revealRect` still runs, because that
is what keeps the focused control on screen. A remote that cannot reach what it is pointing
at is a worse outcome than a list the viewer cannot drag, and every other platform draws the
line in the same place - accessibility scrolling survives `scrollEnabled={false}`.

**`contentInset` moves the content, not only the range.** React Native starts a list with a
top inset already scrolled to `-inset`, so the first row sits below the edge rather than
under it. Applying it only on the way in matters: once the viewer has scrolled, where they
are is theirs.

**The indicators are drawn by the decoration material**, so a thumb gets the same
antialiased ends as every other rounded box, with its local coordinates shifted to its own
origin - which is what lets one shader draw a shape anywhere in an item. Length is the
visible fraction of the content with a floor, so a very long list still has something to
see. They hold at full strength and then fade, because an indicator that vanishes the
instant a drag ends reads as a glitch.

**`indicatorStyle` follows iOS**, where the default is *dark*. On this repository's own dark
panels that makes the default indicator nearly invisible - correctly. Guessing a colour from
the background would be wrong exactly when the app knows better, which is the only time it
says anything.

### Two things React Native's own JavaScript decides

**`persistentScrollbar` cannot work here.** It is in the Android branch of
`ScrollViewNativeComponent`'s view config and nothing else, and `Platform.OS === 'webos'`
takes the iOS branch - so the prop never reaches C++ whatever the renderer does. The
indicators fade, as they do on iOS. Chasing this in C++ costs an afternoon; the view config
is the first place to look when a prop seems to be ignored.

**`scrollEventThrottle` must never drop the first event.** A list that has not reported its
first offset never virtualises at all, so the throttle starts *after* one has gone out
rather than before.

`QColor::setAlphaF` is missing on webOS 1.2, and `QColor::fromRgbF` is not - so the
indicator's alpha multiply uses the latter. That release is unreachable for other reasons,
but a symbol added for no benefit is still a symbol added.

## Multiline TextInput, and a floor that moved

`multiline` was unread, so every `<TextInput>` was one line whatever the app asked for. Two
things were wrong, in different layers.

**The prop never reached C++.** `multiline` was not in `js/TextInput.webos.js`'s
`validAttributes`, and this platform supplies its own view config for `WebOSTextInput` -
so React dropped it before the renderer could have read it. That is the second time in a
day a prop turned out to be missing from a view config rather than from the renderer
(`persistentScrollbar` was the first), and it is now the first thing to check.

**The text was drawn with `QPainter::drawText` on one baseline.** It is a `QTextLayout`
now - the same one `<Text>` uses - with wrapping switched off for a single-line field, so
the caret arithmetic is identical for both shapes rather than existing in two versions that
can disagree. A single line stays vertically centred, the way a form field looks everywhere;
a multiline box starts at the top and scrolls, the way a text area does.

**`QTextLayout` does not break on `\n`.** It lays out one paragraph, and a newline is just
another character to it - which is why a box given `"a\nb\nc"` drew `abc`. U+2028 LINE
SEPARATOR is the character it does break on, and swapping one for the other keeps the string
the same length, so every caret index stays valid.

Enter inserts a newline in a multiline box instead of submitting, which is what both other
platforms do. `submitBehavior` can override that in either direction and is still unread.

### The floor moved to webOS 5.3.1

Asking the layout where the caret goes, rather than measuring a substring, removed the call
to `QFontMetricsF::horizontalAdvance` - which arrived in **Qt 5.11** and was one of the two
symbols keeping this port off webOS 5.3.1. The other was `QImage::sizeInBytes` (Qt 5.10) in
the image cache, and an image's storage is its stride times its height, so
`bytesPerLine() * height()` is the same number without the symbol.

`webosbrew-ipk-verify` now reports **nothing at all for webOS 5.3.1**. The floor was webOS 6;
it is 5.3.1, and what remains below that is five symbols on 3.4.0 through 4.10.0 -
`QRunnable`'s typeinfo and destructor, `QQuickWindow::createRectangleNode`,
`QTextLayout::setFormats` and `QNetworkAccessManager::sendCustomRequest`.

All five have since been paid off; the floor reached **webOS 3.4.0**, then **2.2.3**, and a
second build reaches webOS 1. See "How the floor reached webOS 3.4.0" and the two sections
after it.

Worth noticing how that happened: nobody set out to lower the floor. Fixing the caret
properly happened to remove a dependency, and the verify target is what noticed. Running it
after every change is what turns that into a result rather than a coincidence.

### How the floor reached webOS 3.4.0

Two more passes, both driven by the dumps rather than by hardware - the pre-webOS-6 sets in
this drawer have not answered in months, so the only honest instrument was static.

**5.3.1 to 4.4.2** was one symbol: `QQuickWindow::createRectangleNode`, Qt 5.8, and the only
Qt Quick call in the whole ipk that 3.4.0 through 4.10.0 lack. `makeRectangleNode()` and
`setRectangleNode()` in `WebOSView` build the same `QSGGeometryNode` with a
`QSGFlatColorMaterial` by hand, both Qt 5.0. Two smaller debts went with it: `libatomic.so.1`
is now shipped, and `Networking` uses the Qt 5.0 `QIODevice` overload of `sendCustomRequest`
rather than the 5.8 `QByteArray` one.

**4.4.2 to 3.4.0** was the remaining three, and they turned out to be one story. All three
appear in the dumps from Qt 5.6 onward and are absent on 5.4.1 and older:

- `QTextLayout::setFormats` arrived in 5.6. `setAdditionalFormats` does the same job, takes
  a `QList` instead of a `QVector`, is deprecated rather than removed in the 5.15 headers
  this compiles against, and is exported by **every** webOS release back to Qt 5.0.0.
  `TextSupport::applyFormats` is the one place that call now lives.
- `QRunnable`'s typeinfo and destructor were never a Qt version floor in the usual sense.
  Before 5.6 the destructor was *inline* in `qrunnable.h`, so every user emitted the vtable
  and typeinfo into its own object file and libQt5Core exported neither. 5.6 moved it out of
  line. Compiling against 5.15 headers therefore imports two symbols that older firmware has
  no reason to have. `ImageLoader.cpp` defines `QRunnable::~QRunnable()` and gets both back -
  the destructor is the key function, so defining it emits the typeinfo too. That is exactly
  what a build against those sets' own headers produced, which is what makes it a fix rather
  than a trick.

**A trap in reading the dumps.** Symbols in them carry a version suffix - `_ZTI9QRunnable`
appears as `_ZTI9QRunnable@Qt_5`. An exact-match search finds nothing, on every release, and
the obvious conclusion is that no firmware exports it and the verify target is wrong. Split
on `@` before comparing.

What was left below 3.4.0 looked genuinely bigger: webOS 2.2.3 wanted six more -
`QSurfaceFormat::defaultFormat`, three QString helpers, `QSGSimpleTextureNode::setOwnsTexture`,
`QTimer::singleShotImpl` - and webOS 1.x wanted those plus the whole of QtMultimedia. Both
have since been paid off, and the second one turned out not to be a floor at all. See below.

### 3.4.0 to 2.2.3, and then to webOS 1

**The six symbols standing at 2.2.3 were all replaceable, and none of the replacements is a
compromise.**

- `QSurfaceFormat::defaultFormat()` (Qt 5.4) was read only to modify and pass on. A
  default-constructed `QSurfaceFormat` is the same object.
- `QFileInfo::exists(QString)` (Qt 5.2) is the static convenience overload. The member form
  is Qt 4.
- `QQuickItem::setActiveFocusOnTab` (Qt 5.1) is a plain Q_PROPERTY, so `setProperty(
  "activeFocusOnTab", true)` reaches it through the metaobject on any Qt 5.
- `QSGSimpleTextureNode::setOwnsTexture` (Qt 5.4) is replaced by a three-line subclass whose
  destructor deletes its texture. Which is where it belonged anyway: the item must not own
  it - see the use-after-free in `db7aa48` - and a node is destroyed on the render thread
  with the context current, which is when a texture wants to go.
- `QTimer::singleShot`'s functor overload calls `QTimer::singleShotImpl` (Qt 5.4). The older
  overloads take a `SLOT()` name and this port does not run moc. `SingleShot` in
  `QtEventLoop.h` is a `QObject` that starts a timer and overrides `timerEvent`, which is a
  virtual rather than a slot and so needs no meta-object at all. It keeps a `QPointer` to
  the context object, because a timer outliving what it was going to touch is the whole
  reason `QTimer::singleShot` takes a receiver.
- `QWindow::activeChanged` and `visibilityChanged` (both Qt 5.1) are signals, and a signal
  cannot be replaced by a different call. It can be replaced by not needing it:
  `WindowStateWatcher` in `app/main.cpp` filters the window's events and reads `isActive()`,
  `isVisible()` and `windowState()`, all of which are Qt 5.0. Each of those is already
  settled by the time the event is delivered - `QGuiApplicationPrivate` assigns
  `focus_window` before it sends `FocusIn` - so the filter sees what the signal would have
  carried.

Nobody set out to reach 2.2.3 here either; this was the list left over from the pass above,
worked through one at a time, and it happened to end.

### webOS 1 is not a floor, it is a fork in the ABI

**The last three symbols were not the problem.** `QString`'s three conversion helpers and
`~QSGMaterialShader` are the same story as `~QRunnable` above - functions that used to be
inline, that the old library therefore never exported, and that the 5.15 headers now call by
name. `platform/Qt50Compat.cpp` puts them back, each behind its own probe of the floor's
dump in `qt5/CMakeLists.txt` rather than behind a version number, because a version number
is a guess about which release moved it and the probe is the fact itself.

Two of them are not quite the same as `~QRunnable`, and the differences are the interesting
part:

- The QString helpers cannot simply be reimplemented, because the header in scope no longer
  declares the member they would call - writing `s.toUtf8()` inlines straight back into the
  helper being defined. So the old out-of-line members are declared by their mangled names
  (`asm("_ZNK7QString6toUtf8Ev")`) and called. A const member returning by value takes
  (return slot, this), which is exactly what a free function taking a reference compiles to.
- `~QSGMaterialShader` cannot be written as a destructor at all. The class acquired a
  `QScopedPointer` to a private object after 5.0, in what had been a reserved pointer -
  which is why the size did not change and why any of this links. An empty destructor body
  still destroys that member, and on this Qt the constructor that ran never created it. The
  symbol is therefore emitted directly, as an `extern "C"` function aliased to the mangled
  name, returning `this` as the ARM C++ ABI requires of a destructor.

Unlike `~QRunnable`, neither may be defined unconditionally. The empty destructor would leak
a private object on every set from 5.2 up, and the QString thunks would recurse forever on a
Qt where the member they call is itself inline.

**What actually separates webOS 1 is `qreal`.** Qt made it default to `double` in 5.2;
before that it was `float` on ARM, and webOS 1's Qt 5.0.0 is such a build. That is not a
handful of missing symbols, it is a different ABI - `QRectF`, `QPointF`, `QSizeF` and
`QMatrix4x4` are all built from `qreal`, so their sizes differ, and passing one across the
boundary is undefined behaviour rather than a link error. `QQuickItem::setX(float)` and
`setX(double)` are different symbols, and each set has exactly one of them.

The only way to talk to such a Qt is to be compiled the same way, which `QT_COORD_TYPE=float`
does. `qt5/CMakeLists.txt` reads which one the floor firmware has out of its dump -
`_ZN10QQuickItem4setXEf` is float, `setXEd` is double - so the build configures itself from
the firmware it was pointed at rather than from an option someone could get wrong.

So webOS 1 is a **second build**, not a lower floor:

```sh
cmake -B build-webos1 -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=/opt/arm-webos-linux-gnueabi_sdk-buildroot/share/buildroot/toolchainfile.cmake \
      -DQT5_FLOOR_FIRMWARE=03.23.06.01-HE_DTV_WT1M_AFAAABAA
cmake --build build-webos1 --target rn-example-verify
```

`Release` is not optional and is not about speed: ReactCommon reads `CMAKE_BUILD_TYPE`, and
a `Debug` build wants a Hermes built with the debugger, which the television's is not. See
the note at `CMakeLists.txt:32`.

and `rn-example-verify` reports "All OK" from it, against webOS 1.2.0 and 1.4.0. The
verification is scoped to the releases each build is *for* - `RN_WEBOS_RELEASES` is `<2` for
a float build and `>=2` for a double one - because reporting the other side as a failure
would be reporting that a build is not something it never claimed to be. Nine `qreal`/`double`
literal mismatches had to be spelled `qreal(0)` to compile both ways; that is the entire
source cost.

### The same disease, in different clothes: QOpenGLFunctions

qreal is not the only structure whose layout this port takes from headers newer than the
library that filled it. `QOpenGLFunctions` is another, and it went unnoticed for far longer
because nothing can see it: every symbol involved resolves, so `rn-example-verify` reports
`All OK`, and the ordinary example renders perfectly. It was found by putting the thing on
a 2016 television.

On webOS 3.4.0 (Qt 5.4.1), `examples/rendering/blend` and `examples/rendering/blur` mount and then die at first
paint:

```
[startup] first mount at 346 ms, 104 views
signal 11 at (nil)
  pc = 0x0
```

`pc = 0x0` is a jump through a null pointer, and the link register named the callers:
`applyBlendMode` and `setLinearClamp`. Both do `context->functions()` and then call a CORE
GL ES 2 function - `glBlendEquation`, `glBindTexture`, `glTexParameteri`. No driver can be
missing those, so the fault was never the destination. It was the route.

`QOpenGLFunctions`' methods are inline wrappers, compiled out of the 5.15 headers into this
binary, that read function pointers from a structure the television's Qt allocated and
filled. When the two Qts disagree about that structure, the wrapper reads a slot nobody
wrote. It is exactly the qreal problem: **a layout is not an API, and the binary
compatibility promise runs the other way.**

The first guess was wrong and worth recording, because it was so plausible: that the
`KHR_blend_equation_advanced` fallback had failed on an old GPU. It had not.
`applyBlendMode` returns early unless the extension is present, and the `PlusLighter` path
crashes too - and once the real fault was fixed, **all seventeen blend modes render on that
2016 PowerVR**, advanced equations included.

`platform/WebOSGL.h` is the answer: the thirteen GL entry points this port calls outside a
`QSGMaterialShader`, resolved once through `dlsym(RTLD_DEFAULT, ...)`. That finds whatever
GL the loader already has open - libGLESv2 on a television, libGL on a desktop - which is
the same library Qt is calling, and asks nothing of Qt's headers beyond the types.
Deliberately not `QOpenGLContext::getProcAddress`, which is `eglGetProcAddress` underneath
and is only obliged by the EGL specification to answer for extensions.

**What this says about the verification.** The targets prove every symbol resolves, and
every symbol here did. They cannot see an inline function reading a structure laid out by
an older library. `>=2` is a sound claim about what a linker can measure, and that is not
the same as "runs" - which is why one afternoon on a five-year-old set was worth more than
another pass over the dumps.

### One binary for both ABIs

Two builds is an honest answer and a poor deliverable, so `RN_WEBOS_COMPAT` (default on)
produces a **second product** alongside the ordinary one: an executable that carries both
ABIs and picks at startup. It is not a workaround for the qreal split - the split is still
real, and everything above still holds. It is two copies of the Qt-facing layer in one file,
kept from seeing each other.

Two products rather than one option choosing a winner, because they are genuinely different
things and the difference cannot be hidden:

| | runs on | `<Video>` | `rn-app` |
|---|---|---|---|
| `build/runtime/` | webOS 2.2.3 and up | yes | 4,269,140 |
| `build/runtime-compat/` | webOS 1 and up | no | 5,012,748 |

An app chooses by which runtime directory it installs from - `scripts/package-webos.js`
takes either - so nothing about the trade is decided by a default someone did not read.

**Lazy binding is what makes it possible, and it is not the hard part.** The half that does
not run leaves its Qt calls unresolved, and the loader only minds an undefined function
when something calls it. The shipped binary relies on this already:

```
FLAGS_1  Flags: PIE                              <- no BIND_NOW
R_ARM_JUMP_SLOT  _ZN10QQuickItem4setXEf          <- both present, both through the PLT
R_ARM_JUMP_SLOT  _ZN10QQuickItem4setXEd
```

Note which symbols are *not* lazy, because it matters twice below: data is relocated at
load, and so is any function whose address is taken - a signal connected by
pointer-to-member is eager, which is why `webosbrew-ipk-verify` prints "(bound lazily)" on
some findings and not others.

**The hard part is the link, and visibility flags do not solve it.** Both halves define the
same symbols. Strong definitions - `WebOSView::updateOutline` and every other non-inline
member - are a plain multiple-definition error, which is at least loud. Weak COMDAT
definitions are not an error at all: the linker keeps one body, discards the other, and the
half whose body went missing then runs the other's field offsets against its own objects.
Measured on this tree that is `~WebOSView`, `~WebOSTextView`, `~WebOSScrollView`,
`~WebOSImageNode` and `WebOSScrollView::contentParent()` - 35 differing sections out of 1811
the two halves share. A six-line test compiled both ways makes it visible:

```
naive     float  sizeof(QRectF)=16  r.isEmpty=1  probe.right=1     <- wrong, wrong
sealed    float  sizeof(QRectF)=16  r.isEmpty=0  probe.right=5
```

Nothing warns. That is the failure this arrangement exists to prevent, and it is why the
sealing is checked by a build target rather than trusted.

**Sealing, in `cmake/seal.cmake`.** Two steps per half, and the first is not optional:

- `ld -r --force-group-allocation` dissolves the COMDAT section groups. Without it the
  linker still merges by group signature, decides one half's group is redundant, discards
  it, and then fails on references into the section it just dropped. Visibility is not
  consulted at that point, which is why `-fvisibility=hidden` alone does nothing here.
- `objcopy --keep-global-symbol=<entry>` makes everything else local. Deliberately not
  `--localize-hidden`, which sounds right and is not: it skips `STB_GNU_UNIQUE` bindings by
  design - GCC's binding for a static local in a template, of which the halves have
  hundreds - and it cannot touch anything declared with explicit default visibility, which
  is every Qt class (`Q_CORE_EXPORT`) and every jsi template (`JSI_EXPORT`). Naming what
  survives, rather than what does not, is the only form of this that cannot quietly miss
  one. The halves export exactly one symbol each, and `rn-sealed-check` fails the build if
  they ever share a second.

The halves also compile with `-fvisibility=hidden -fvisibility-inlines-hidden` and
`-fno-gnu-unique`. Those are not what seals them - `--keep-global-symbol` is - but they keep
the emitted code honest about what was ever meant to be shared.

**Two things had to move out of the halves.** Anything ABI-neutral that both halves need,
or that the neutral side calls, cannot be duplicated:

- `TextLayoutManager::measure` is called by `ParagraphShadowNode`, deep in cross-platform
  React, and implemented here with `QTextLayout`. It is the one call that runs from the
  neutral side INTO Qt, so it goes through a pointer the running half installs -
  `platform/TextMeasure.h`. One indirect call per paragraph.
- `~QRunnable` and the three `QString` conversion helpers are supplied once for the whole
  binary in `platform/QtOldSymbols.cpp`, because `QRunnable` and `QString` contain no qreal
  and one definition serves both. `~QSGMaterialShader` stays per-half in `Qt50Compat.cpp` -
  not because its layout differs, but because it must exist for webOS 1 and must not for
  anything newer, where it would leak the private object the constructor allocated.

**A probe that asked the wrong question.** Those compat symbols were briefly put behind a
check of whether the FLOOR firmware exports them. It does - webOS 6.4 has all of them - so
they stopped being compiled, and `_ZTI9QRunnable` went missing on webOS 2.2.3 through 3.9.2,
which are inside the range the binary claims. The floor is what the LINKER is held to; the
claimed range reaches below it. And typeinfo is data, so that would not have been a crash on
first use - the process would not have started.

**Libraries intersect where symbols union.** The compat stub set unions symbols across
both firmwares, because a symbol only one set exports is fine. It cannot union libraries: a
DT_NEEDED entry is resolved before any of our code runs, and a missing one is refused. webOS
1 ships no libQt5Multimedia, so a compat binary must not name it - which means **`<Video>`
is not available in the compat runtime at all**, on any set, and the JavaScript sees the
same `__webosCapabilities.video` it sees on webOS 1 and degrades the same way. This is the
whole reason there are two runtimes instead of one.

Making the trade disappear would mean the video view behind a dlopened plugin of its own,
carrying its own DT_NEEDED. The boundary is favourable: `platform/VideoComponent.cpp` - the
props, shadow node and descriptor - is Qt-free, so `<Video>` would keep laying out and stay
registered; only `WebOSVideoView` and its three QtMultimedia types would move.

**Verification could not stay "no findings".** A compat ipk legitimately reports the
dormant half's symbols on every set. `scripts/check-compat.py` makes the sharper claim
instead: no missing library, nothing bound eagerly, and nothing missing that the half which
actually RUNS there needs - where the allowance is computed from the sealed halves rather
than written down by hand.

```
  >=2: OK - 14 symbol(s) of the dormant half unresolved and never called
  <2:  OK - 17 symbol(s) of the dormant half unresolved and never called
```

**What it costs.** 5,184,494 bytes of ipk against 4,869,250 for a single ABI: **+315 KB**,
because only the Qt layer is duplicated and React Native, Hermes and the bundle are shared.
A second executable with an exec launcher would have been +4.2 MB.

**What it assumes.** Lazy binding, which `LD_BIND_NOW` in the environment would take away.
Nothing in the binary can defend against that, and it is a second reason the ordinary
runtime is still built and still the one most apps want: it assumes nothing.

**Multimedia is compiled out rather than dlopened.** webOS 1 ships no `libQt5Multimedia` at
all, which `qt5/CMakeLists.txt` notices while generating the stubs and reports as
`RN_WEBOS_QT_NO_Multimedia`; `RN_WEBOS_HAVE_VIDEO` follows. A plugin that never loads is a
more elaborate way of saying the same thing, because on a set with no such library there is
nothing for `<Video>` to degrade *to*. What the app sees instead is a run-time answer: the
native side publishes `__webosCapabilities.video`, and `js/Video.webos.js` keeps the view's
place in the layout and calls `onError` once - the same shape as a source that will not
play. A bundle is built once and runs on every set, so this could not have been a build-time
question on the JavaScript side. `RN_WEBOS_NO_VIDEO=1` makes a build that has video answer
as one that does not, which is the only way to see what a webOS 1 viewer sees without owning
a 2014 television.

## The rest of TextInput, and a way to type at it

`autoCapitalize`, `autoFocus`, `readOnly`, `maxLength`, `submitBehavior`, `cursorColor` and
`selectionColor` were all unread - and, like `multiline`, all missing from
`js/TextInput.webos.js`'s `validAttributes`, so none of them could have reached C++ however
the renderer behaved.

**`autoFocus` cannot use Qt's focus.** `forceActiveFocus()` sets a flag nothing on this
platform reads: focus here is `FocusManager`'s idea and nothing else's. The input records
the wish and `MountingManager` grants it through `FocusManager::requestFocus`, *after*
`viewMounted` - before that the tag is not registered and the request finds no view. It is
also taken exactly once, so an input cannot pull focus back from wherever the viewer has
since moved.

**`readOnly` and `editable` are two spellings of one thing**, and either being false stops
typing. **`submitBehavior`** decides what Enter does, falling back to newline in a multiline
box and submit in a single-line field. **`cursorColor`** paints the caret, with
`selectionColor` as the fallback an Android-written app expects.

### Typing, as a host flag

None of this can be checked by looking at a screenshot: they are all rules about what
happens to a keystroke, and a field nobody has typed into proves none of them. So `rn-host`
grew `--type`, which posts real key events to the window, with named keys in braces:

    --type "ab{down}hello world{down}abcdefghij{down}nope"

Focus on this platform moves by arrow key, so `{down}` is how a test reaches the second
field in a form. That one line drives four inputs and the screenshot shows all four results,
including what JavaScript received back. It is the same move as `--grab`: the instrument had
to exist before the work could be checked, and it will be what tests caret movement next.

It immediately found a bug that reading the code did not. `autoCapitalize: "words"` produced
`hello World` - the first word uncapitalised, because the boundary test asked what the
previous character was and there was no previous character. The start of an empty field is a
boundary in both modes.

### Two symbols the host build cannot see

`QString::operator[]` returns a `QCharRef`, whose deprecation machinery calls
`QtPrivate::DeprecatedRefClassBehavior::warn` - a symbol Qt 5.15 exports and the
television's 5.12 does not. It links on the host and fails at link time on the device, which
is precisely what the device build is for. `QString::replace(i, 1, ch)` has no such
baggage.

`QString::toUpper()` needs `QString::toUpper_helper`, which webOS 2.2.3 through 3.9.2 lack.
`QChar::toUpper()` per character is inline and older than all of them, so the audit list did
not grow.

## A caret a remote can move, and why there is no selection

The caret was always drawn at the end of the text, because that is the only place it could
be: typing appended, backspace took from the end, and nothing moved it. Now it is an index,
and the arrow keys move it.

**The interaction is "caret first, focus escapes at the boundary".** Left and right move
within the field; at either end the key is declined and the focus manager moves the
highlight out of it. Up and down do the same between lines in a multiline box. There is no
mode to enter or leave, and no key the viewer has to learn - pressing right repeatedly walks
to the end of the field and then out of it, which is what a television text field does
everywhere.

That needed a hook, because `FocusManager` sees keys first - it has to, since directional
keys are what make an ordinary React Native app navigable by remote. `WebOSView` now has
`handleFocusKey`, offered to the focused view before the manager acts, and every view but
this one declines.

**Enter goes through the same hook, and that fixed a bug nobody had noticed.** The focus
manager treats Enter as "activate what is focused", which is right for a `<Pressable>` and
wrong for a text field - and because it consumed the key first, a multiline box could never
take a newline and **`onSubmitEditing` could never fire at all**. The field claims Enter now
and decides for itself: a newline when `submitBehavior` says so or the box is multiline, a
submit otherwise.

Moving up or down keeps the caret's horizontal position rather than jumping to the start of
the line, which is what a caret does in every text box - `QTextLine::cursorToX` on the way
out and `xToCursor` on the way in.

### Selection is deliberately absent

A selection needs a gesture, and a remote has none to spare. There is no shift key to hold
with an arrow, no drag over glyphs, and no long-press convention for text on a television.
React Native's `selection` prop is not in the shared props either - it is a platform command
on iOS and Android - so nothing arrives from JavaScript to render even if there were a way
to show it.

So `selectionColor` serves as the caret colour when `cursorColor` is absent, which is what
an app written for Android expects, and text selection is not implemented rather than being
half-implemented behind a gesture nobody would find. If it is ever wanted, the honest
starting point is deciding what the viewer would press - not what the renderer would draw.

## hitSlop, outlines, and a third prop that was never missing

**`transformOrigin` already worked.** `BaseViewProps::resolveTransform` bakes the origin
into the matrix as a translation *relative to the centre* - and the centre is exactly what
`QQuickItem` rotates about - so the existing decomposition carries it through untouched.
Measured against theory on a 90x90 square rotated 30 degrees: predicted centre shift
`(-28.5, 16.5)` for a top-left origin, measured `(-28.7, 15.8)`; predicted `(28.5, -16.5)`
for bottom-right, measured `(28.3, -16.4)`.

That is the third prop this port thought was missing and was not, after `onLayout` and
`zIndex`. All three for the same reason: React Native's own C++ does the work above the
renderer. **A prop absent from `platform/` is not evidence of anything** - the only test is
to set it and look.

**`hitSlop` is a `contains()` override.** Qt asks an item whether a point is inside it, and
the default answer is its own rectangle; hitSlop makes the answer bigger without the layout
knowing. On a television that matters more than on a phone - the pointer is a Magic Remote
wobbling at three metres.

**The outline is its own node**, drawn over the content with the decoration material
configured as a ring. CSS puts it outside the border box, offset by `outline-offset`, taking
no space in layout - which is what makes it right for a focus indicator that must not move
anything. The corner radius grows with the box so the outline stays parallel to the edge it
traces.

### Where each prop actually lives

`hitSlop` needed an entry in `js/BaseViewConfig.webos.js`; the outline properties did not.
The difference is that outline is a **style** property, arriving through
`ReactNativeStyleAttributes` with the rest of `style`, while `hitSlop` is a plain prop and
needs naming. Both were confirmed by removing the entry and checking the behaviour survived,
rather than by leaving redundant lines in the config.

That is now four props in one day whose absence was a view-config question rather than a
renderer one - `persistentScrollbar`, `multiline`, the TextInput set, and `hitSlop`.

### Verified by pressing and typing, not by looking

`rn-host` gained `--click x,y` alongside `--type`. `hitSlop` is a rule about *where a press
counts*, and a screenshot cannot show where a press would have landed: the test clicks 17
pixels outside a 60x40 button and reads the counter the app rendered. Without the flag the
only options were to reason about it or to install it on a television.

## Image load events, and where Android props go to die

**No image event was ever emitted.** Not `onLoadStart`, not `onLoad`, not `onLoadEnd`, not
`onError` - so RNTester's Image Loading Events page sat empty and any app waiting on
`onLoad` waited for ever. They fire now, with `onLoad` carrying the source and the decoded
size, and a failed load producing `onError` followed by `onLoadEnd`.

The first attempt gated them on `shouldNotifyLoadEvents`, which looked like the right thing
and meant **nothing fired at all**. That prop exists only in the ANDROID branch of
`ImageViewNativeComponent`'s view config; this platform takes the iOS branch, where a
renderer is expected to emit unconditionally.

**`defaultSource` works** - a placeholder shown until the real image arrives, and left in
place if it never does.

**`ImageLoader.queryCache` used to lie.** It returned an empty object always, commented as
"nothing is cached", which was true of what the function knew rather than of what the cache
held - the decode cache is keyed by uri and could have answered all along. It reports
`memory` for what it has, which is the only honest answer here; React Native also defines
`disk` and `disk/memory` and this platform has no disk cache.

### Which Image props can never arrive

The iOS branch of that view config declares `blurRadius`, `capInsets`, `defaultSource`,
`resizeMode`, `source`, `tintColor` and the load events. It does **not** declare
`fadeDuration`, `overlayColor`, `loadingIndicatorSrc` or `shouldNotifyLoadEvents` - those
are Android's, and on this platform they never reach C++ whatever the renderer does.

`fadeDuration` is implemented anyway. A wall of posters popping in is worse than one that
settles, the code is small, and making it live is a **view-config change rather than a
renderer one** - so the honest thing is to leave it working and say why it is quiet, not to
delete it and lose the finding.

That is the fifth prop in a day whose absence turned out to be a view-config question. The
pattern is worth stating plainly: **when a prop appears to be ignored, read the view config
before reading the renderer.** RN's own components branch on `Platform.OS`, and a platform
that is neither `android` nor `ios` inherits whichever branch the `else` happens to be.

## onTextLayout

`<Text>` now reports where its lines ended up: the text of each line, its frame, and the
ascender, descender, cap height and x-height a caller needs to align anything to a baseline.
React Native's own `<Text>` uses these to place adornments over wrapped text, and a
component that measures itself got nothing before.

**Emitted from the layout that was just painted**, not from a second one built for the
purpose. Two layouts could disagree about where a line wraps - different available width,
different rounding - and a component positioning itself from numbers that do not match what
is on screen is worse than one that gets no numbers at all.

`isSelectable` is not implemented, for the same reason `<TextInput>` has no selection: a
remote has no gesture for it.

## Accessibility: a screen reader with no way in

The television **has** a screen reader and it is on by default -
`luna://com.webos.settingsservice/getSystemSettings` reports `audioGuidance: "on"`. What it
does not have is any way for a native Qt application to speak to it: no `libatspi`, no Qt
accessibility plugin on the set. LG's audio guidance reads the system UI and web apps, and a
Qt app publishes no accessibility tree for it to read.

So `accessibilityLabel`, `accessibilityHint`, `accessibilityValue`, `accessibilityActions`
and the live-region props are stored and **not announced**, and the audit reports them as
*unreachable* rather than missing. An app is right to set them; nothing here can deliver
them. They are printed by `-p focusLog=1`, which makes them a debugging aid rather than a
lie.

**`accessibilityViewIsModal` is real behaviour, and it is focus behaviour.** On a television
there is no pointer to click outside a dialog with, so "modal" means exactly one thing:
focus does not leave. The first implementation only applied that where focus *settled*,
which looked right and was not - an arrow key still walked out of the dialog, Enter pressed
a button behind it, and the settle afterwards pulled focus back so the screenshot looked
correct. **The press had already happened.** Containment belongs in the directional search
itself.

Innermost modal wins, so a dialog opened from a dialog keeps focus rather than handing it
back.

**`testID` becomes `objectName`**, so an end-to-end test or a Qt object dump can find a view
from outside the process.

### The audit grew a fourth status

`Missing` and `NotApplicable` were not enough. A prop that React Native declares only in the
Android branch of a view config, or one the television offers nothing to deliver, is neither
"we could do this and have not" nor "meaningless here" - it is **unreachable**, and no work
in this renderer changes that. `persistentScrollbar`, `fadeDuration`, `overlayColor`,
`shouldNotifyLoadEvents` and the accessibility labels are all in that category.

Saying so matters because the three categories imply different actions: `Missing` is a task,
`Unreachable` is a note, `NotApplicable` is a decision already made. RNTester's report is
now three lines - one of each.

## A crash that names itself

The handler printed pc, lr and the memory maps, and every crash in this port was diagnosed
by working out the offsets from those by hand. That arithmetic is the part people get wrong,
and it is the part a machine should do.

It prints a backtrace now, each frame as `module+0xoffset` - the form `addr2line` takes
directly:

    arm-webos-linux-gnueabi-addr2line -f -C -e build/app/rn-example 0x6d8c62

**`_Unwind_Backtrace`, not `backtrace(3)` and not libunwind.** It lives in libgcc, which is
already linked, and reads the same `.ARM.exidx` tables the C++ exception machinery uses - so
it works at `-O2` with no frame pointers, which is exactly the build that crashes.
`backtrace(3)` on armv7 without frame pointers returns one or two frames and stops.
libunwind is on the television but is another dependency for no gain.

The unwinder cannot always cross the signal trampoline back into the faulting function,
which is why pc and lr are still printed separately: between the three, the frame that
actually failed is always named. The maps are still printed too, because a frame the
unwinder could not attribute is still findable by hand, and a corrupted stack produces no
backtrace at all.

`dladdr` needs libdl on this television - glibc kept it there until 2.34 and the set is on
2.12 - so `CMAKE_DL_LIBS` is now linked.

**The handler is shared with the host target**, which gained `--crash <ms>`. That is not a
convenience: it is the only way to know the unwinder works without crashing a television on
purpose, and it is how the output above was checked. `addr2line` on the deliberate fault
resolves to `host/main.cpp:158`, which is the line that dereferences the null pointer.

## Platform.select, and why <Button> had no background

React Native's own components are full of `Platform.select({ios: ..., android: ...})` with
no `default`. By the letter of the contract an unknown platform gets `undefined` from those,
and that is what this port returned - which is why RNTester's `<Button>` had no background,
no corner radius and no font size. `styles.button` was literally `undefined`.

`Platform.select` now tries `webos`, then `native`, then `default`, and then **`ios`**.

The last step is a deliberate departure from the documented contract, and the reasoning is
that a platform answering `undefined` to every such select is broken everywhere rather than
in one place. iOS rather than Android because this platform is closer to it in the ways
these selects care about - no elevation, no material palette, no ripple. Falling back to
Android would ask for `elevation: 4`, which does nothing here, and paint everything material
blue. An app that wants something else says so: `webos` is checked first and always wins.

**One thing this does not fix.** `Button.js` also branches on `Platform.OS === 'ios'`
directly, to decide whether `color` means the text or the background. That is an explicit
comparison rather than a select, so a coloured `<Button>` here gets Android's behaviour - a
tinted background - with iOS's blue text on top of it. Cosmetic, in a convenience component
most apps replace, and fixing it means shimming `<Button>` rather than one line of
`Platform`.

## The leftovers list was mostly stale

Three of the items carried in the handover as outstanding were not:

* **`libjsi.so` is not "409 KB for two functions".** The application imports **48** symbols
  from it - `HostObject`, `NativeState`, `Value`, `Array`, the exception types, and yes
  `dynamicFromValue`/`valueFromDynamic`. The bulk of the file is `double_conversion` and
  `fast_float`, which those two conversions pull in. `libhermesvm.so` imports none of it: it
  has its own copy, which is exactly why jsi is a shared library here - two copies in one
  process is an ODR violation with a SIGBUS at the end.
* **No target-side `hermes` CLI is built.** Nothing produces one.
* **`rn-official` does not ship a source bundle.** `webos_add_ipk` packages only the `.hbc`
  when it exists; both bundles are listed so that a tree without `hermesc` still produces a
  working ipk. Checked by unpacking the archive: one `bundle.webos.hbc`, no `.js`.

Worth saying because a stale to-do list is worse than none - it spends attention on work
already done and lends false weight to the items beside it. The remaining entries there are
`package.json` staying `private` (the owner's call, not an agent's), `react-native-screens`
being the JS stack only, and Qt's `childMouseEventFilter` never firing, which is still
unexplained and still not in the way.

**The same thing had happened to this file.** The list of open decisions that used to end
it claimed `useTVEventHandler` was reachable only from its deep path, on the grounds that
the named export from `'react-native'` would mean intercepting React Native's whole entry
point. It would not, and it does not: `index.js`'s getter requires
`Libraries/Components/TV/useTVEventHandler`, that module imports `./TVEventHandler`, and
`metro-config.js` already redirects the relative form of that path to
`js/TVEventHandler.webos.js` - so `import {useTVEventHandler} from 'react-native'` resolves,
and has done since the shim grew the static `addListener` the fork's own hook calls.
`examples/conformance/behaviour` imports it that way and checks that the keys arrive.

## Settling: paging and snapping

`WebOSScrollView` was written with no motion after release, and its own comment explained
why - scrolling on a television is a consequence of focus, and focus lands exactly where it
means to. `pagingEnabled` and the `snapTo*` props change that premise: a scroll must come to
rest on a boundary rather than wherever the pointer left it, and that needs an animator.

So there is one, used for exactly that. A drag still tracks the pointer one-to-one while it
lasts; what changed is what happens when it stops.

Three ways to ask, in React Native's order of precedence: an explicit list of offsets, a
repeating interval, or a page the size of the viewport. All become a list of candidate
offsets and the nearest wins, so `snapToAlignment` is a bias applied to the candidates -
moving the matched point from the leading edge of the viewport to its centre or trailing
edge - and `snapToStart`/`snapToEnd` simply remove the two extremes from the list.

`decelerationRate` maps to the settle's duration, chosen so React Native's two named values
- 0.998 "normal" and 0.99 "fast" - give durations a viewer would recognise.
`disableIntervalMomentum` has nothing to disable: it exists to stop momentum carrying a
scroll *past* the snap point next to where the finger left, and this settles to the nearest
by construction. Read and satisfied rather than ignored.

### Two bugs the probe found that reading would not have

**`settleTarget` returned an offset where the caller wanted a position.** The early-return
path - "nothing asked me to settle anywhere" - built its point from `-x, -y` rather than
`x, y`, so every scroll view *without* snapping animated to the mirror of where it was. It
reported a negative content offset, which the clamping makes impossible, and that
impossibility is what gave it away.

**The throttle dropped the last event.** `scrollEventThrottle` already never dropped the
first - a list that has not reported its first offset never virtualises - but the *last* one
matters just as much and for the same reason: a throttled event dropped at the end of a
gesture leaves JavaScript believing the list stopped wherever the throttle happened to
sample, and nothing corrects it. The label read 26 while the content sat at 184. The end of
a drag and the end of a settle now force an unthrottled event.

`rn-host` gained `--drag x1,y1,x2,y2` for this, sent as a press, eight moves and a release -
a snap only happens on release, and a click has no travel.

## Dragging, as an app hears it: onScrollBeginDrag and onScrollEndDrag

`onScroll` and the momentum pair cannot tell "the viewer has hold of it" from "it is
coasting", and an app that pauses a carousel, hides a header or holds off a fetch while the
list is being dragged has nothing else to listen to. The JavaScript half had been ready
since `BaseViewConfig.webos.js` was written; the renderer emitted neither event (#31).

Both come from the drag path in `WebOSScrollView`, and where they come from is the whole
question:

**beginDrag is emitted where the grab is taken, not where the press lands.** A press that
never travels is a tap, and taps happen constantly on a list of buttons - reporting one as
the start of a drag would make every app that hides its header while scrolling flicker on
every click. `offerDrag` OFFERS the gesture on each move; only when the travel passes the
slop does the scroll view take it, and that moment is the drag.

**endDrag is emitted before `animateTo`,** because animateTo is what emits
`onMomentumScrollBegin` and React Native's order is beginDrag, scroll\*, endDrag,
momentumBegin, scroll\*, momentumEnd. It is unconditional, unlike the momentum pair: a drag
that ends where it started still ended, and an app that hid its header on beginDrag and
never hears an endDrag never shows it again.

**A drag can be interrupted rather than released,** and `mouseUngrabEvent` is where Qt says
so - the item hidden or disabled, something else grabbing, the window losing the pointer.
None of those produce a release. This is the one place the momentum pair is deliberately
not followed: stopping the settle animation early emits no `finished`, so a momentumBegin
can go unanswered, which is defensible for momentum - the interruption is itself a new
gesture the app is about to hear about - and not for a drag, where the app is holding state
until it is told the viewer let go.

`onScrollEndDrag` is the one event with a payload of its own, and both of its extra fields
can be filled honestly here. `targetContentOffset` is exact rather than predicted, because
this platform is not simulating friction: `settleTarget()` has already decided where the
release will come to rest, and animateTo is about to be told the same number. `velocity` is
measured - the distance the CONTENT moved, not the pointer, accumulated over at least a
frame and lightly smoothed, in points per millisecond and in the direction the content
offset grows. Two consecutive pointer positions can be a millisecond apart, and the last
such quotient before the finger lifts would otherwise decide the whole fling. A sample
older than 100 ms is discarded rather than reported: a viewer who drags, holds still and
then lets go was not moving when they let go.

`timestamp` is left at zero. React Native means the time the touch occurred, in the units
the touch events carry, and a scroll that comes from focus movement or from `scrollTo` has
no touch behind it - a number invented here is one an app could subtract from a touch
timestamp and get nonsense.

Measured on the host target, with `--drag-step` added to `rn-host` for the occasion: the
eight moves of a `--drag` used to go out inside one event-loop callback, so every interval
between them was zero milliseconds - enough to test a snap, which only needs the travel, and
useless for a velocity, which is a distance divided by exactly that interval. A 500 px drag
at 20 ms a move reports `velocity=(0, 3.25)`, against 62.5 px per 20 ms = 3.125 px/ms.

`directionalLockEnabled` came with them, because it is a rule about a drag and nothing else.
The axis is chosen once, from the travel that broke the slop, and held until release -
deciding it again on every move is what makes a locked scroll wobble between axes. It only
has something to act on when the content overflows on both axes, which on this platform
needs `contentContainerStyle={{width: ...}}`: an in-flow child's own `width` is squeezed to
the scroll view's by the cross-axis constraint, and so is an absolutely positioned one.

## Dashed and dotted borders

The distance field knows how far a fragment is from the edge and nothing about how far
**along** it, which is the whole difficulty: a dash pattern is a function of arc length
around the outline.

So the perimeter is measured on the CPU - four straight runs and four elliptical corners -
and handed to the shader as eight segment lengths. A fragment in a corner box is placed by
its angle within that corner's ellipse; everything else belongs to the edge it is nearest,
which for a fragment inside the border ring is the edge it is part of. Alpha is then a
square wave along that parameter, antialiased over a pixel so the end of a dash is as smooth
as the edge of the border it belongs to.

**Corner arc length is Ramanujan's approximation**, a quarter of it, which is accurate to a
few parts in a million and costs two square roots instead of an integral. The *position*
within a corner uses the angle as a fraction of a quarter turn rather than true arc length:
on a circular corner the two agree exactly, and on an eccentric elliptical one the dashes
bunch by less than a dash.

**The pattern is scaled so a whole number fits the perimeter.** Without that the last dash
before the seam is a different length from every other one, which reads as a bug rather than
as a style. CSS proportions otherwise: a dash is three times the border thickness with a gap
of two, a dot is one and one.

Dashing is a fourth shader variant, so plain, clipped, dashed and both are separate
`QSGMaterialType`s - the same reasoning as clipping, since three more uniform vectors on top
of the clip's three would put the common case over what GLES 2 guarantees.

**`outlineStyle` was never read, and was recorded as a plumbing problem for far too long.**
The note that used to sit here said the prop did not arrive from JavaScript: that
`ReactNativeStyleAttributes` listed it, `BaseViewProps` parsed it, no error was logged, and
it still came through as `Solid` whatever the app set. All of that was true and none of it
was the cause. `WebOSView::applyProps` read `outlineColor`, `outlineWidth` and
`outlineOffset` out of the props and simply never mentioned `outlineStyle`, so the member
kept its default forever. Every layer downstream was correct and was investigated first
because the layers above it had been wrong five times before - which is a good prior and
was the wrong one here.

Worth a habit: before blaming the view config, check that the renderer reads the prop at
all. `RN_WEBOS_PROPS=1` cannot catch this one, because its table is written by hand and this
was recorded in it as `Unreachable` - a status that says "we know, it is upstream". A wrong
line in that table is invisible in exactly the way a missing line is not. See
`examples/rendering/outline`, which puts each outline above a border of the same style so a mismatch
is the whole test.

## Image effects

`WebOSImageView` read one prop out of `ImageProps` - `resizeMode` - so `tintColor` and
`blurRadius` did nothing. Both are now applied to the decoded image before it becomes a
texture, rather than to the texture: Qt 5.12's scene graph offers no post-processing pass a
`QQuickItem` can join without becoming a layer, and layers on this hardware are where the
stencil-clip crash lives.

**tintColor** is `CompositionMode_SourceIn` with the colour, which replaces every channel
and keeps the alpha - the operation that makes one white icon usable at any colour.

**blurRadius** is a separable Gaussian in two passes through framebuffers of this port's
own, in `WebOSBlurPass`. It began as nine taps in a 3x3 binomial grid in one pass, on the
argument that a render target was more machinery than the effect was worth. Driving RNTester
on the television settled that: at `blurRadius={5}` the nine taps are fine, and from 10
upward they stop blurring and start *ghosting* - the taps are spaced by the radius, so at a
large radius they sample nine places far enough apart to read as nine copies of the image
rather than as one smeared one. The zigzag in RNTester's test image becomes several zigzags.
No weighting fixes that; the kernel is simply undersampled.

So the FBO got written after all, and the shape of it is:

* sigma is `0.4 * radius + 0.6`, which is what Android's `ScriptIntrinsicBlur` uses. React
  Native's radii were chosen against that, so it is the number an app's stylesheet means.
* the kernel is folded into **bilinear taps** - each pair of neighbouring texels becomes one
  sample taken between them, weighted so the hardware's own interpolation does the addition.
  Half the samples for the same kernel, which is what makes 30 texels affordable.
* 16 taps is the cap, which reaches a sigma of 10. Beyond that the blur is widened by
  **rendering smaller** rather than by sampling more: halving the target halves the sigma it
  has to express, and the result is drawn back through a linear filter, which is itself a
  blur, so the error goes the right way. `blurRadius={25}` - React Native's maximum - is
  sigma 10.6 and runs at half size.
* three passes, not two: a copy into a target of our own first. That pass is also the only
  one that has to know about texture atlases, which means every pass after it reads a
  texture whose whole area is ours.

It runs inside `updatePaintNode`, which is the one place in a `QQuickItem` where the scene
graph's GL context is current and no frame is being recorded, and only when the image or the
radius actually changed - so a blurred image that is merely being re-rendered costs what an
unblurred one costs. Every piece of GL state it touches is saved and restored, because it is
borrowing the scene graph's own context mid-sync.

The texture clamps at its edges, so an image that runs to its own border does not darken
there.

The one thing this changed elsewhere: texture coordinates are now normalised against the
*image's* size rather than the texture's, because a blurred image is drawn from a smaller
target than it was decoded into.

Both began as a pass over `QImage` scanlines on the CPU and were moved onto the GPU, which
is where effects belong: an armv7 core doing per-pixel work on a 1080p image
while the GPU that is about to draw it sits idle is the wrong trade, and a CPU result does
not compose with a renderer made of scene graph nodes. `WebOSImageMaterial` is a
`QSGMaterial` with a GLSL ES 1.00 shader, and the image view draws a `QSGGeometryNode` with
it rather than a `QSGSimpleTextureNode`. Changing a tint now costs a uniform rather than an
upload.

**Which needed the NDK's Qt config to be corrected.** The NDK's Qt was built without
OpenGL - `QT_FEATURE_opengl -1` and `#define QT_NO_OPENGL` in its own qtgui-config.h - and
this build uses the NDK only for headers, so every OpenGL declaration in QSGMaterialShader
was compiled out: `vertexShader()`, `fragmentShader()` and `program()` all vanish, and
overriding them fails to compile. The television's Qt is nothing of the sort. Its
libQt5Quick exports `QSGMaterialShader::vertexShader`, `::fragmentShader` and `::compile`,
and its libQt5Gui exports the QOpenGLShaderProgram class entire - 504 symbols. So
`qt5/config/QtGui/qtgui-config.h` corrects three things and `#include_next`s the rest:
the feature, the QT_NO_ macro that guards every OpenGL header, and `QT_OPENGL_ES_2`, which
`qopengl.h` branches on and without which it reaches for a desktop `GL/gl.h` the sysroot
does not have. It also has to be searched *before* the NDK's, which means a plain include
directory rather than another `-isystem` - GCC searches every `-I` first.

`webosbrew-ipk-verify` then says every symbol the material needs is exported from webOS
2.2.3 upward. `QSGMaterialShader` is missing only on webOS 1.2 and 1.4 - which are Qt 5.0
and, at the time this was written, were not reachable. They are now, by a second build;
`platform/Qt50Compat.cpp` supplies that destructor there. See "webOS 1 is not a floor, it is
a fork in the ABI".

**Read that target's output unfiltered.** It prints a heading per firmware and then the
symbols that firmware lacks, and grepping for the ones you are interested in hides
everything else - which makes a release with unrelated gaps look clean. It is not: webOS
2.2.3 is missing thirteen symbols this port uses, 3.4.0 through 4.10.0 seven, and 5.3.1
two. None of them is from the effects work; they are older debts, mostly Qt version
floors - `QFontMetricsF::horizontalAdvance` wants Qt 5.11, `QImage::sizeInBytes` wants
5.10 - plus `QQuickWindow::createRectangleNode` and a handful of QString helpers. Adding a
Qt call without running this target unfiltered is how the list grew.

Those debts have since been paid; see below. What has not changed is the distinction the
paragraph above is really about has finally moved. **webOS 6.5.2 was for a long time the
only release this had been run on**, everything else being a claim about symbols rather
than a sighting.

On 2026-08-30 the same ipk was installed on a UH6100 running **webOS 3.4.0** - a 2016 set,
five years older, and the release that was this port's floor for months. It renders: text,
layout, the focus ring, `Animated` on both drivers, and the remote moving focus between
`<Pressable>`s. The opacity interpolation composites to within a rounding step of the
arithmetic, so alpha blending is right on a Qt from 2016 too:

```
#41cd52 at 0.35 over #0d1117  ->  predicted (31,83,44)   sampled (30,82,42)
#58a6ff at 0.35 over #0d1117  ->  predicted (39,69,104)  sampled (38,68,104)
```

One visible difference, and it belongs to the television rather than to us: webOS 3 ships a
condensed default font where webOS 6 has the normal one. Qt resolves whatever the set has,
so the geometry tuned against Limestone's metrics will not land the same way on older
firmware - worth knowing before anyone reads those defaults as exact.

So 3.4.0 is a sighting now. 2.2.3, 1.4.0 and 1.2.0 remain claims about symbols - which is a
real claim, it is what stops the app dying on a lazy bind, and is still not the same as
having seen it start.

**Qt has three blurs and none of them is reachable.** `qt_blurImage()` is exported by
libQt5Widgets alone - zero symbols in Gui or Quick - and is private API besides;
`QGraphicsBlurEffect` is QtWidgets too; and the television ships no libQt5Widgets at all.
The third is QtGraphicalEffects' `FastBlur`/`GaussianBlur`, which the TV *does* have, but it
is a QML module and this renderer is QQuickItems built from C++ with no QML engine
instantiated. FastBlur is itself a downsampled blur, which is what `WebOSBlurPass` ends up
doing for large radii - so the algorithm here is the same one, written out.

That module is worth remembering rather than dismissing: alongside the blurs it carries
`ColorOverlay` - which is tintColor - and `BrightnessContrast`, `HueSaturation` and
`DropShadow`, which are most of the `filter` and `boxShadow` work still outstanding. If that
gap ever justifies standing up a QML engine, this is the argument for it, and it would
arrive as a shader-based implementation of the whole set rather than one effect at a time.

Verified on the pixels rather than by eye, with four images through the same view:

| | centre rgba | distinct alphas |
|---|---|---|
| plain | (80,200,120,255) | 2 |
| `tintColor="#ff4444"` | (255,68,68,255) | 2 |
| `blurRadius={6}` | (80,200,120,255) | 169 |
| tint `#44aaff` + `blurRadius={4}` | (68,170,255,255) | 138 |

Tint reproduces the requested colour exactly and leaves alpha alone; blur turns two hard
edges into a gradient; the two compose.

The blur was then checked again after the rewrite, on the television, against RNTester's own
Blur Radius row - `blurRadius` 0, 5, 10, 15, 20, 25 side by side. The progression is smooth
and monotonic with no repeated copies at any radius, which is the thing the nine-tap version
got wrong. `--grab` on the host target gives the same ladder without a television, and that
is the cheaper way to check it.

A note for whoever reads the tint row and expects a silhouette: on a source with no
transparency, `tintColor` correctly produces a solid rectangle. It replaces the colour of
every non-transparent pixel and keeps alpha, so an opaque image has nothing left to show.
Test it with a source that actually has an alpha channel or the result looks like a bug. Still unimplemented from `ImageProps`:
`overlayColor`, `fadeDuration`, `resizeMultiplier` and `capInsets`.

## Metro's own asset URLs, broken by Metro's own URL parsing

RNTester rendered with holes in it - no icons in the tab bar, an empty box where the header
button should be - and 25 failed image loads on a single page. The cause is a shape problem
rather than a permissions one.

An asset's URL is `/assets/<path from the project root>`. RNTester's sources are a checkout
beside this repo rather than inside it, so its assets are outside the project root and the
URL Metro generates for them climbs out:

```
/assets/../../../../rn-src/packages/rn-tester/js/assets/search-icon.png
```

The WHATWG URL parser collapses those segments before anything routes on them, so the path
arrives as `/home/...`, no longer begins with `/assets/`, and Metro's asset handler never
sees it. Connect answers `Cannot GET /home/...`. Metro would have served the file happily -
`getAsset` checks `pathBelongsToRoots(absolutePath, [projectRoot, ...watchFolders])` and the
file is inside a watch folder - if the request had still looked like an asset request.

The textbook fix is to move the project root up to a directory containing both trees, which
is what a monorepo does. That would rename every bundle entry: `-p
bundleEntry=examples/conformance/rntester/index` becomes a path through the parent, for the sake of one
example's icons. So `metro.config.js` serves the collapsed URLs instead, through
`server.enhanceMiddleware`, and only for a path that is inside a watch folder and has an
image extension.

Failed image loads went from 25 to 0, and all seven examples still bundle.

## Modal had no component descriptor

`<Modal>` was see-through: everything behind it stayed visible. The reason was that
`ModalHostView` was never registered - `[fabric] no component descriptor for
<ModalHostView>` - so it mounted as an ordinary inline view, and the container React Native
renders inside it was laid out at nothing. Four pieces were missing:

* `rrc_modal` was built by cmake/reactcommon.cmake and then neither linked nor registered.
* `ModalHostViewScreenSize()` is how React Native asks the platform how large a modal's
  surface is, through a free function with nowhere to pass context. The cross-platform
  implementation it ships answers `{0, 0}`, so a modal lays out at nothing however it is
  mounted. platform/ModalHostViewScreenSize.cpp answers with the surface ReactHost was
  given, swapped in the way TextLayoutManager already is.
* The descriptor's `adopt()` then sizes the node from that state and sets
  `YGPositionTypeAbsolute`.
* `WebOSModalView` mounts it and raises it above its siblings.

Verified at runtime: `visible=1 transparent=0 size=900x600 z=1000` in a 900x600 window.

**The background is React Native's to choose, not this platform's.** A first attempt painted
an opaque black backdrop natively, on the reasoning that a modal stands in for a window and
a television's window is black. That was wrong: `Modal.js` sets `backgroundColor: 'white'`
in `styles.container`, overridden to transparent when `transparent` is set and to
`backdropColor` when that is, and its own comment says the default lives there. Painting one
natively puts a second, differently coloured surface underneath React Native's own and
quietly beats an app that set `backdropColor`.

Nor does that white say anything about the platform's theme. `Appearance::getColorScheme`
answers **dark**, deliberately - these sets are watched in dim rooms - and the two are
independent: iOS and Android give an app the same white modal inside a dark theme.
`Appearance.setColorScheme` is an app-level override on every platform rather than a system
setting, so it now remembers what the app asked for and emits `appearanceChanged` through
RCTDeviceEventEmitter, where NativeEventEmitter is already listening. `"unspecified"` clears
the override and the television's own answer comes back.

## A pointer, and the overlay that ate every press

Nothing in this port handled a mouse or a touch. The only touches that existed were the
ones `FocusManager` synthesises for OK, so `<Pressable>` worked from a remote and from
nothing else - which also means **LG's Magic Remote pointer had never worked**, not just a
desktop mouse. `WebOSView` now turns press, move and release into touchStart, touchMove and
touchEnd, because React Native's responder system has no separate idea of a mouse.

Three things had to be right before a single row could be clicked, and only the last one
mattered.

**`pointerEvents` was never implemented**, and that was the whole bug. React Native lays a
full-window view over an app with `pointerEvents="box-none"` - "not me, my children" - and
the development bundle mounts one. Accepting mouse buttons on every view unconditionally
turned that transparent overlay into an opaque one that took every press in the window.
The ancestry of a press said it plainly:

```
press on QQuickItem tag=206 size=1600x900 at 866,563
       ^ QQuickItem tag=208 size=1600x900 children=1
       ^ QQuickRootItem children=12
```

A full-window item in front, the actual content among the root's other eleven children,
behind it. `auto`, `box-none`, `box-only` and `none` now map onto accepted buttons and, for
the two that exclude children, `setEnabled` - which is what excluding a subtree from input
means in Qt.

**The timestamp React reads was never set.** `BaseTouch` carries a deprecated `timestamp`
in seconds and a `timeStamp` that is what actually reaches JavaScript. Only the first was
being set, so every touch reported the same instant, `PanResponder`'s `dt` was zero and its
velocities came out infinite - a swipeable card threw itself off the screen on the smallest
drag.

**A lost grab has to cancel the touch**, or the responder is left holding one that never
ends. Qt drops the implicit grab after an ordinary release too, so cancelling on every
ungrab produced "Ended a touch event which was not counted in `trackedTouchCount`"; it now
cancels only a touch that is still in flight.

### Dragging to scroll

`WebOSScrollView` said at the top of its own header that nothing here is dragged, because a
television has no touch screen. That stopped being true the moment a pointer existed. A
drag is offered upward by the view that was pressed, and the scroll view takes it once the
pointer has travelled ten pixels - below that the child keeps the gesture, so tapping a row
still works. Taking it means grabbing the mouse, which reaches the child as an ungrab and
cancels its touch: the same handover a native scroll container makes anywhere else.

The obvious mechanism for this is Qt's own - `setFiltersChildMouseEvents` and a child event
filter, which is how Flickable does it - and it was never called: 380 mouse events reached
the window, 12 reached views, the filter saw none. Offering the gesture upward from the item
that demonstrably receives the press was the path with evidence behind it. Whether the Qt
mechanism could have been made to work here is still unknown.

## Where the black text default comes from

**`<Text>` stays black, and an unstyled one is invisible.** Limestone's answer is
`#ffffff`, and this port shipped that for a while before reversing it. Black is not an iOS
habit and it is not something Qt introduced here - it is React Native's genuine
cross-platform default, decided in shared ReactCommon C++ before any host platform is asked
anything. `ParagraphShadowNode::getContent` seeds every paragraph with
`TextAttributes::defaultTextAttributes()` (`ParagraphShadowNode.cpp:78`), whose
`foregroundColor` is `blackColor()`, and `blackColor()` has one definition for every platform
(`Color.h:78`). There is no platform-specific behaviour to be consistent with; there is only
a default to diverge from.

The TV forks do not diverge from it either. Android's `TextAttributeProps.kt:174` looks like
it might - `var color: Int? = null` - but that field initialiser never survives a real
paragraph: `conversions.h:1247` serialises `foregroundColor` whenever it is truthy, which the
seed guarantees, and `TextAttributeProps.kt:404` reads it straight back. tvOS and Android TV
both draw black, and react-native-tvos changes neither path. *Settled: follow upstream.
Changing it repaints every ported app that never set a colour, and makes this the only
platform whose text default is its own.*

**Which does mean an unstyled `<Text>` is invisible here, and the trap is worth stating
plainly.** `app/main.cpp:225` clears the window to TRANSPARENT so a video plane can show
through, and on an unlit panel that reads black - so unstyled text is not sitting on a dark
theme, it is sitting on a hole. The very first `<Text>` anyone writes, before they have
written any style at all, draws black on black and looks like a renderer bug. It is not one.
**Set a colour.** `colors.foreground` from `js/theme.webos.js` is the one to reach for when
there is no design to follow.

**Where the seam is, if this is ever reopened.** Not in the Qt layer: by the time a paragraph
arrives there the seed has already run, so "no colour given" and `color: '#000'` are the same
bytes and cannot be told apart. The PROPS layer still can, because `BaseTextProps` converts
against a fresh `TextAttributes{}` rather than against the defaults
(`BaseTextProps.cpp:229-240`), so an unset `color` is still an empty `SharedColor` at that
point. Acting on it means a descriptor overriding `cloneProps` for Paragraph ONLY - leaving
`TextComponentDescriptor` alone is what keeps a nested `<Text>` inheriting its parent's
colour instead of every fragment defaulting on its own.

## Measured against Limestone: an input's width, an alert's type

**An unstyled `TextInput` is 306 wide where Limestone's is 600.** Ours is content-driven with
a floor of ten characters of its own font; Limestone's is fixed. A 600px minimum would fight
every flex layout an app writes, and React Native inputs take their width from the layout
around them. *Leaning: keep ours.* The 306 against 600 is measured rather than read - see
`tools/limestone-compare`, which puts both toolkits on the same panel and prints the
difference, and which found three geometry errors that reading Limestone's LESS had not.

**The Alert's message font size is 30, and now measured.** It used to be 24 and guessed. The
number is `@lime-alert-overlay-font-size`, `--primitive-font-size-60`, halved - applied
through `.lime-alert-overlay-content()`, the mixin `Alert.module.less` puts on `.content`
under `&.overlay`. The same mixin is where the message's semibold weight comes from. Its
`line-height: 1.34em` is deliberately NOT applied, because `lineHeight` is one of the text
props this renderer still drops.

The `#guide` indirection that had not been chased resolves too, and it is worth writing down
because several other numbers go through it: `#guide.header[standard-title-font-size]` is
108px and `[standard-subtitle-font-size]` is 54px, so halved they are 54 and 27.

One thing found on the way. Limestone would not draw a title on this dialog at all -
`Alert.js` gates it on `fullscreen || size === 'large'`, and ours is a default-size overlay.
A React Native `Alert` has a title whether or not Enact would show one, so it is drawn at
the size Limestone gives the component it uses for titles: a `<Heading size="title">`, whose
`@lime-heading-title-font-size` is that same 108px guide entry. 54 either way, but reached
correctly now rather than through `@lime-alert-title-font-size`, which only applies to
`.title` under `.fullscreen`.

**`Sandstone_Icons.ttf` is on the set**, in a 1.2 MB fonts directory beside Miso and
MuseoSans. If an `Icon` component is ever wanted, the glyphs exist - but shipping a font off
a television is a licensing question, not a technical one.

## textAlign, and the button that looked wrong

`TextSupport::layoutText` positioned every line at x = 0 and the string `textAlign` appeared
nowhere in the platform, so every centred label sat against the left edge of its box -
React Native's own `<Button>` among them. Alignment is applied when painting and not when
measuring, so the measured size is unchanged and the two cannot disagree about how big text
is, which is the property that file exists to protect.

`LayoutMetrics::contentInsets` was unread too. Yoga resolves padding and border into it, and
for an ordinary view that is invisible - children are laid out inside the padding without
the platform doing anything. It shows only where a view paints its own content, so a text
input drew its text at x = 0 and centred it in the whole frame: RNTester's search field had
its placeholder against the border.

What is *not* a bug here: `<Button>` has no background and its disabled state looks enabled,
because `Platform.select({ios, android})` has no `default` and returns undefined for any
out-of-tree platform. That is upstream's shape; react-native-macos and -windows patch
Button.js for the same reason.

## useNativeDriver animated nothing

`Animated` with `useNativeDriver: true` did not animate. The view sat still and then jumped
to the end position, which is what an animation looks like when only its final committed
value is ever drawn.

The driver was running. `AnimationBackend::start` was reached - confirmed under gdb on the
host target - so the choreographer resumed and `ReactHost::tick` was calling
`onAnimationFrame` sixty times a second. What happened to those frames is that
`schedulerShouldSynchronouslyUpdateViewOnUIThread` was an empty override.

That callback *is* the native driver. `useNativeDriver` means "do not commit this through
the shadow tree" - the whole point is to avoid a React render per frame - so the backend
calls the scheduler delegate once per frame with a tag and the props that changed, and the
platform is expected to put them on the view immediately. React Native forwards it and
decides nothing; Android turns it into a ReactStylesDiffMap for the ViewManager. Here the
platform's prop system is `ViewProps`, so the frame has to be parsed into one.

**Not by reading the payload.** `RawProps` asserts it has been parsed before anything may
be read out of it, and the parser belongs to the component - so this goes through
`ComponentDescriptor::cloneProps`, which parses and merges in one step, onto the props the
view was last mounted with. Which means nothing in `MountingManager` names a property, and
this keeps working when the native driver is allowed to animate something new. The payload
is exactly what you would hope:

```
[anim] tag=34 {"opacity":0.35,"transform":[{"translateX":0}]}
[anim] tag=34 {"opacity":0.3558,"transform":[{"translateX":3.748}]}
[anim] tag=34 {"opacity":0.3583,"transform":[{"translateX":5.415}]}
```

Two things this needed that are worth knowing. The descriptor is found through
`Scheduler::findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN`, whose name warns
that a component handle is only unambiguous within one surface while the registry it
consults is global - true, and this app has one surface. And each mounted view's props and
surface are remembered as commits go by, because an animated frame is a *partial* update
and merging it needs the whole it merges onto; a commit then replaces whatever the
animation had overlaid, which is the right order.

Measured on a 65UP7560 by sampling the screen eight times and finding each dot, the native
driver now tracks the JavaScript one instead of resting at the ends:

| | | | | | | | | |
|---|---|---|---|---|---|---|---|---|
| JavaScript driver | 80 | 269 | 110 | 111 | 269 | 80 | 148 | 259 |
| native driver | 71 | 267 | 128 | 92 | 270 | 96 | 115 | 269 |

## A second target, for working on the renderer

The graphics work this port has left - `backgroundImage` gradients, `boxShadow`, `filter`,
`mixBlendMode`, none of which `WebOSView::applyProps` read at the time, though ReactCommon
had already parsed all four onto the props object it is handed - is the kind of work that is
paced by how long it takes to see the result. Cross-compile, package an ipk, push it,
install it through luna, launch it, take a screenshot: minutes per attempt, and no
debugger.

Almost none of that code is webOS. Of the 22 sources in `platform/`, **one** mentions the
service bus - `LunaService.cpp` - and `ReactHost.cpp`'s nine webOS references are all
calls into it. `WebOSView`, `TextLayoutManager`, `FocusManager`, `MountingManager`,
`KeyInput`, `Networking`, `ImageLoader` are Qt and ReactCommon and nothing else. So
`-DRN_WEBOS_HOST=ON` builds the same renderer for the development machine:

* `qt5/` stops generating firmware stubs and `qt5-tv` becomes the desktop's own Qt, which
  works because `qt5-tv` is the only name anything downstream knows.
* `platform/LunaService.host.cpp` implements the same class against no bus, reporting each
  call rather than dropping it - a renderer bug and a missing luna reply must not look
  alike.
* Hermes comes from `hermes/build-host`, which the same script builds; bytecode is
  architecture-neutral, so a `.hbc` compiled for the television loads here unchanged.
* `host/main.cpp` is a window, a bundle and the remote's keys. No lifecycle, no shell
  surface, no ipk.

### What it found immediately

Three things, in the first hour, and the first two were failures of React Native's own
assertions - which the television has never run, because its build is Release and NDEBUG
compiles `react_native_assert` away:

* **`SurfaceHandler::start()`** asserts a layout direction. `LayoutConstraints` defaults
  `layoutDirection` to `Undefined` and `ReactHost::startSurface` never set it.
* **`ParagraphShadowNode::measureContent`** asserts the measured size lies inside the
  constraints it was given, and `TextLayoutManager` never clamped: `std::ceil` can push a
  width past the maximum it was just laid out against, and the empty-string path returned
  `{0, 0}` however large the minimum was.
* **`WebOSAnimationChoreographer::running_`** was a plain `bool`, written by
  `AnimationBackend::start`/`stop` from whichever thread began an animation and read sixty
  times a second from the message queue thread. A data race, and the shape an optimiser
  may hoist out of the loop it sits in.

The build type is Debug, which needs `HERMES_V1_ENABLED` and a Hermes with the debugger in
it. React Native's CMake asks for `-DHERMES_ENABLE_DEBUGGER=1` whenever the build type
matches Debug, and its inspector then reaches for `<hermes/inspector/RuntimeAdapter.h>` -
an API the pinned Hermes no longer ships. `HERMES_V1_ENABLED` is React Native's own switch
for exactly that, and every use of it is nested inside `#ifdef HERMES_ENABLE_DEBUGGER`, so
setting it changes nothing for the television. `scripts/build-hermes.sh` builds the host VM
with the debugger and the TV's without: a TV pays for the size and a desktop does not.
Verified that this does not change what `hermesc` emits - byte-identical to the npm
compiler's either way.

**It settles nothing.** The desktop is Qt 5.15 and the television 5.12.3, and Qt's
compatibility promise runs one way, so an API that arrived in between builds here and
fails at link time against the firmware symbol table - which is what `qt5/` is for. A
green host build is not a green build.

Two things had to change for any host to compile at all, and both are facts about GCC
rather than about either target. `-Wno-error=changes-meaning` names a warning that only
exists in GCC 14, and GCC treats `-Wno-error=` for an unknown warning as an error itself,
so a GCC 12 host failed on its first file; below 14 the same constructs need `-fpermissive`,
because that generation makes them errors outright rather than downgradeable warnings.
And `<Video>` is excluded when Qt Multimedia is absent, guarded by `RN_WEBOS_HAVE_VIDEO`
in the only two files that name the component.

## The bundle the build did not own

`examples/apps/official` shipped a bundle sixteen hours older than the JavaScript it was built
from, and the symptom was not a stale pixel: **the new-app screen's cards stopped
answering the remote**. Focus moved across the grid, OK did nothing, and nothing was
logged - not an error, not a network attempt, though `[net] enter` in Networking.cpp is an
unconditional `fprintf`.

It took a long time to believe the platform was not at fault. A probe app pressed
`TouchableHighlight` from the remote and counted every press; another bisected the card's
exact shape - a `Text` child, a `View` child, a `View` child inside a `ScrollView` - and
all three fired. Rebuilding the bundle fixed the cards, and the two bundles differ by six
modules: 507 against 501, with `focusable` appearing fifteen times in the old and twelve
in the new, which points at view configs rather than at Touchable itself. **Which six is
still unknown**, and worth finding out, because if that resolution is still reachable the
bug is still out there.

What made it possible was that both example bundles were built by hand into the source
tree, gitignored, and packaged by `webos_add_ipk` as whatever file happened to be present.
Nothing checked their age. Two measurement mistakes made it worse and are worth naming:
deleting `/tmp/rn-<app>.log` while the process held it open, which sends every later line
to a deleted inode, and testing against an app SAM had wedged - `LIFE_STATUS current:4
next:2 unexpected transition`, where launch reports success, no process starts, and the
compositor still shows the dead app's last frame.

`cmake/Bundle.cmake` gives the build the bundling, which is what React Native's own Gradle
plugin and Xcode build phase do. The output is in `build/bundle/`, there is nothing
generated in the source tree, and the inputs are the app's JavaScript, the platform's,
the Metro and Babel configuration, and the lockfile - so an `npm install` retriggers it
too. Metro's own graph reaches into node_modules and cannot be expressed to CMake, so this
errs toward rebuilding: the cost of a needless bundle is fifteen seconds and the cost of a
missed one is this section.

It also gave `examples/apps/official` bytecode, which it had never had:

| | source bundle | bytecode |
|---|---|---|
| first mounted frame | 1205 ms | **221 ms** |

## RNTester, React Native's own gallery

`examples/conformance/rntester/` runs **RNTester** - the app React Native's own team uses to exercise
everything it ships, and the closest thing the project has to a conformance suite for the
JavaScript side. It is not published to npm, so it comes from a sparse checkout of the
monorepo at the version this port pins. Put it **beside this repo** - that is where the
build looks for it - or anywhere else and set `RN_TESTER_PATH`:

```sh
cd .. && git clone --depth 1 --branch v0.86.3 --filter=blob:none --sparse \
    https://github.com/facebook/react-native.git rn-src
cd rn-src && git sparse-checkout set packages/rn-tester
cd ../react-native-webos && scripts/make-rntester-list.py ../rn-src
```

No checkout is needed for anything else in this repo. If one is missing, only
`examples/conformance/rntester` fails, and it fails saying so.

Three things were needed, none of them adaptations of the examples themselves:

**An example list.** RNTester ships `RNTesterList.android.js` and `RNTesterList.ios.js` and
nothing else, so a third platform has to say which examples apply to it.
`scripts/make-rntester-list.py` generates one from the **intersection** of those two: an
example both Android and Apple run depends on React Native rather than on either platform,
which makes it a fair thing to hold this port to. It then drops two kinds that the
intersection still lets through - examples whose only implementations are `.android.js` and
`.ios.js` (TextExample, TextInputExample), and examples that demonstrate a custom native
component by reaching into rn-tester's own native packages. That leaves **22 components and
40 APIs**.

**Metro pointed outside the tree.** `watchFolders` for the checkout, and `nodeModulesPaths`
so that sources outside this project find its dependencies rather than looking beside
themselves. `examples/conformance/rntester` imports it as `rn-tester/...`, a name `extraNodeModules` binds
to whatever directory the checkout is in, so no file in this repo holds one machine's layout.

**An entry point**, because upstream registers `RNTesterApp` and this platform starts
`WebOSExample`.

It runs: the component list, the search field, the Components/Playground/APIs tabs, and
examples that open when the remote's OK is pressed. First mount at 3.7 s with 60 views,
against 228 ms for the example app - RNTester is a much larger tree, and this is a
development bundle.

### What it found immediately

**`Image.getSize` and `Image.prefetch` were still rejecting**, long after the ImageLoader
TurboModule that implements them existed. They were stubbed early, the module arrived later,
and nothing connected the two. Fixed - which is a good argument for running somebody else's
test suite rather than one's own.

**Border radius was lost when a border was not uniform**, and is not any more. `WebOSView`
painted a border with different colours or widths per side as four axis-aligned rectangles,
which discards the corner radii - so RNTester's ActivityIndicator, which draws a spinner as
a ring with `borderTopColor: transparent`, came out as a square with a gap in it.

It is now a ring cut into four. The ring is the rounded outline minus the rounded hole
inside it, so the radii survive; the hole's corners shrink by the width of the border along
each one and collapse to a right angle when the border is wider than the radius, as a
browser's do. Each side is that ring intersected with a wedge bounded by two mitres - the
lines from a corner of the box *through* the matching corner of the hole, along which two
colours meet - cut off where they cross, so the four wedges tile the box exactly.

Both halves of that took a wrong turn first, and `examples/rendering/border/` exists because of it: it
draws the same box four ways at 240 points, where a wrong pixel is a visible one, rather
than at the 24 points a spinner uses, where it is not.

  * A wedge stopped at the hole's corner leaves the parts of the ring nearest the diagonals
    belonging to no side at all. On a circle that is a ring with pieces missing - and it is
    invisible at spinner size, which is how the first attempt was mistaken for a fix.
  * A wedge that runs past the crossing overlaps its neighbours, and then the side drawn
    last simply paints over the others: four colours came out as one.

Each wedge is finally grown by a hair about its own middle, because two antialiased fills
that share an edge each cover it partly and leave a thread of background between them -
most obvious where a side meets another of its own colour, which should be seamless. The
ring clips the growth outward, so the only thing it changes is the seam.

## Unicode, and a bug that only existed where nothing looked

`'é'.toUpperCase()` returned `'é'` on a television. `'ä'.localeCompare('b')` returned `1`, so
every accented word sorted after `z`. `new Date().toLocaleDateString()` printed the string
**`dateFormat not implemented`** where a date belonged. None of it reproduced on a desktop.

Hermes reaches four functions out to a platform - `convertToCase`, `normalize`,
`localeCompare` and `dateFormat` - and ships five implementations of them. The target build
was configured `HERMES_UNICODE_LITE=ON`, whose `PlatformUnicodeLite.cpp` is fifty-five lines
in which two of the four have **empty bodies** behind a `// FIXME: implement this.`, a third
assigns that literal error string, and the fourth is a UTF-16 code-unit comparison. Only the
ASCII fast path in Hermes' own `String.cpp` kept `toUpperCase` from being useless outright.

**The interesting part is why it survived.** `scripts/build-hermes.sh` passed
`-DHERMES_UNICODE_LITE=ON` to the *target* configure and not to the host one, so the host
build took Hermes' default and linked the desktop's ICU. `rn-host` is the target every
automated check in this repository runs against. It had working Unicode. The television did
not, and nothing in the method could see the difference - an earlier audit even reported
`toLocaleDateString('en-US')` as "a fixed format regardless of locale", which was the host
answering with ICU while a set was answering with the error string. The fix passes
`HERMES_UNICODE_QT` to **both** configures for exactly that reason. A divergence between the
build that is checked and the build that ships is worth more attention than the bug it hid.

### Qt, because Qt is already ICU

Every release from webOS 1.2 to 11.2 ships `libQt5Core.so.5`, and all fourteen firmware dumps
list `libicuuc` and `libicui18n` in that library's `DT_NEEDED`. The ICU tables are already
mapped into the process. What is *not* stable is which ICU: the SONAME runs from
`libicuuc.so.50` on webOS 1.2 to `.74` on webOS 11.2, so naming it directly would pin the
binary to one generation of television. Qt is the same library behind a C++ ABI that has not
moved.

| Hermes | Qt |
| --- | --- |
| `convertToCase` | `QLocale::toUpper` / `toLower` - `QLocale()` when the caller wants the current locale, `QLocale::c()` when it does not |
| `normalize` | `QString::normalized(NormalizationForm, UnicodeVersion)` |
| `localeCompare` | `QString::localeAwareCompare` |
| `dateFormat` | `QLocale::toString(QDateTime/QDate/QTime, ShortFormat)` |

`patches/hermes-platform-unicode-qt.patch` carries it, in the same way and for the same
reason as `patches/hermes-metadata-max-fields.patch`: this repository builds Hermes from
source and ships the result as a prebuilt binary, so patching it is something a consumer
*receives* rather than has to repeat. `libhermesvm.so` gains `DT_NEEDED libQt5Core.so.5`,
which it never had. That was weighed and taken - the renderer *is* Qt Quick, so nothing here
starts without Qt in any case.

### Two spellings that a firmware chose

**`QString::localeAwareCompare`, not `QCollator`.** `QCollator` is the class Qt documents for
collation, and from webOS 2.2.3 onwards its constructor is `QCollator(const QLocale &)` -
which is what the 5.15 headers here call. webOS 1's Qt 5.0 has the class in a
pre-stabilised form whose constructor is `QCollator(const QLocale &, QCollator::Collation)`,
and there is no overload the newer header could bind. One `libhermesvm.so` serves the whole
fleet, so a constructor missing on two sets of fourteen is not usable on any of them. The
static `QString::localeAwareCompare` is inline and forwards to a member exported since Qt 4 -
and *inside* `libQt5Core` it is a thread-local `QCollator` over the default locale. webOS 1
therefore gets the same ICU collation as everything else, with Qt constructing the collator
on its own side of an ABI that never moved.

**`QLocale::toUpper`, not `QString::toUpper`.** The same landmine as `mapCase` in
`platform/TextSupport.cpp`, recorded above: `QString::toUpper()` is an inline call to
`QString::toUpper_helper`, introduced in Qt 5.5 and absent from webOS 2.2.3, 3.4.0 and 3.9.2.
The renderer works around it per character with `QChar::toUpper`, which cannot change length -
`ß` stays `ß`. Inside a text renderer that is a fair trade. Inside
`String.prototype.toUpperCase` it is not: the specification points at the Unicode Default Case
Conversion, and `'ß'.toUpperCase()` must be `'SS'`. `QLocale::toUpper(const QString &)` is an
exported out-of-line member on all fourteen dumps and does the full mapping inside the
library, so the helper is Qt's problem rather than ours.

### A stub for Hermes too, and the version tags that forced it

The first working cross build linked Hermes against the NDK's real `libQt5Core.so.5.15.14`,
because Hermes is built by `scripts/build-hermes.sh` outside the CMake project that owns the
stubs. `webosbrew-ipk-verify` then rejected the result on **all fourteen firmwares**, which
was a surprise until it was read closely: the NDK's library carries glibc-style symbol
versions, so every reference came out `_ZNK7QLocale7toUpperERK7QString@Qt_5` while the dumps
record bare names. On webOS 1, whose Qt 5.0 has no version definitions at all, that is not a
cosmetic difference - and one of the eighteen, `QArrayData::shared_null`, is a *data*
relocation resolved at load, so the process would not have started there.

`qt5/CMakeLists.txt` already knew all of this. It strips version tags when it generates the
application's stubs - "an unversioned reference binds to the default version on the sets that
have one, the only form that works on both" - and it says in as many words that `Qt5::Core`
is never linked because that would put the NDK's library on the link line. Hermes now gets
the same treatment: `scripts/qt-core-stub.py` assembles an unversioned stub from the dumps and
`build-hermes.sh` passes it as `HERMES_QT_CORE_LIBRARY`, so headers come from the NDK and the
library does not. `find_package(Qt5)` survives in the Hermes patch for its include paths
alone, exactly as in `qt5/CMakeLists.txt`.

One difference from that file: it emits the **union** of the firmwares it is given, and this
emits the **intersection**. A compat build compiles the Qt layer once per ABI and each half
only ever runs where it was built to run, so a symbol present on one generation and not the
other is fine there. `libhermesvm.so` is built once and shipped to every set, so nothing it
binds may be missing anywhere - and intersecting turns that into a link error naming the
symbol instead of a television that will not start.

Eighteen Qt symbols in total, every one of them resolved against all fourteen dumps by
running `nm` over the compiled ARM object rather than by reading headers. None encodes a
`float` or `double` parameter and none names a type whose layout depends on `qreal`, which is
what makes one shared copy safe in a compat build, where the Qt layer is compiled twice and
`libhermesvm.so` is compiled once.

### What is different from ICU, and what is still missing

`dateFormat` asks ICU for `UDAT_MEDIUM`; `QLocale` has only Long, Short and Narrow. Short is
used - the locale's own numeric date, which is what ECMA-402 describes as the default field
set and what `strftime %x` prints. So `new Date(0).toLocaleDateString()` is `1/1/70` where
ICU would give `Jan 1, 1970`: the month name is lost, and in several locales two digits of the
year with it. Rewriting the locale's own pattern to widen the year was tried and rejected, on
the grounds that it has to be right in every locale Qt ships and being wrong in one of them is
worse than a short year. Hermes' own `test/hermes/date-locale.js` checks for ICU's exact
strings and would not match under this option.

None of this is `Intl`, which is still absent - see #18. `toLocaleDateString` no longer lies,
which was the worst part of that issue, but `Intl.NumberFormat` and friends remain a separate
decision.

### The guard, and two ways it nearly failed to be one

`examples/conformance/behaviour` now asserts all four functions - eight checks, which took
the suite to 16 at the time (it is 23 since the networking checks for issues #12 and #13
and the five focus checks for issues #7, #21, #22 and #23 joined it; the dialog behaviours
for issues #9 and #20 needed a key burst of their own and are a second suite,
`examples/conformance/dialog`) - and every one of them was confirmed to FAIL against a host
Hermes deliberately rebuilt `HERMES_UNICODE_LITE=ON`. That confirmation is the point: a Unicode assertion is
unusually easy to write in a form that cannot fail, and two such forms were hit on the way.

**Metro's minifier answers the question at build time.** It evaluates `String` methods on
string *literals* while bundling - on the build machine, with Node's ICU - and then deletes
any branch it can decide from the result. So

```js
const upper = '\u00e9'.toUpperCase();
if (upper !== '\u00c9') { throw new Error(...); }
```

reaches the television as the call and nothing else. The throw is gone before the bundle
exists, and the check passes on an engine whose `convertToCase` is an empty function - which
is exactly what happened the first time. Every comparison in the suite therefore goes through
`harness.is()`, which lives in a different module: Metro bundles modules separately, so the
minifier cannot see into it and the comparison happens at runtime on the device.

**Qt answers the C locale without collating.** `QCollator` short-circuits `QLocale::c()` to a
plain UTF-16 compare, which is precisely the answer `PlatformUnicodeLite` gave, so under
`LANG=C` - a CI runner's default - the collation check cannot tell the fix from the bug.
`test.yml` sets `LANG=en_US.UTF-8` for the behavioural job. The locale does not have to be
generated on the machine: Qt parses the name itself and takes its data from ICU, confirmed by
running the suite under locales absent from `locale -a`.

## requestAnimationFrame, and the frame that was not one

`requestAnimationFrame` was not paced by anything. Measured on the host target with a probe that
counts its own ticks over five seconds against a `setTimeout(16)` control - one of the
gitignored instruments in `examples/apps/basic`, built the way that directory's README
describes:

```
RAF   ticks=1117480 in 5250ms = 212853 Hz
TIMER setTimeout(16) ticks=325 = 62 Hz
DELTA min=0ms max=5ms mean=0.00ms
```

`setTimeout(16)` in the same run is correct, so this was rAF's own problem and not the
timers'. The cost was 78% of a core, 902 MB resident, and - because `Animated`'s JavaScript
driver rides rAF - **424 value updates from a 200 ms `Animated.timing`** where about 13 are
wanted. Every one of those is a JavaScript callback, a shadow tree update and a commit.

**Two layers, each reasonable alone.** React Native's bridgeless runtime implements rAF as a
zero-delay timer - `TimerManager.cpp` says so itself, "the same as setTimeout(0) ... isn't
exactly how requestAnimationFrame is supposed to work on web" - and `QtTimerRegistry` turns
any `createTimer` into a `QTimer` with `setInterval(0)`, which in Qt means "again on every
pass of the event loop". Android intercepts that zero and routes it through a `Choreographer`,
iOS through a `CADisplayLink`. Nothing intercepted it here, so it meant what Qt says it means.

**The tidy fix is not available, and this is the part worth writing down.** `TimerManager`
does pass a `TimerSource::RequestAnimationFrame` alongside the delay, so it looks at first as
though the platform has been told which timers are frames and is merely ignoring it. It has
not been: `PlatformTimerRegistry` declares only `createTimer(uint32_t, double)`, and
`TimerManager.cpp:102` drops the source before the platform is called. The registry cannot
tell rAF from `setTimeout(0)`, and there is no version of this fix that lives in
`QtEventLoop.h`.

Threading the source through would mean patching ReactCommon, which is disqualifying here for
a reason specific to how this package is consumed: **ReactCommon is compiled from the
consuming app's `react-native` install**, not from one this repository controls. A fix
requiring a patched React Native is a fix every app using this package would have to apply
for itself.

**So rAF is served by the platform instead**, in `AnimationFrameQueue`
(`platform/ReactHost.cpp`), deliberately shadowing React Native's. The seam is exact:
`ReactInstance::initializeRuntime` calls `timerManager_->attachGlobals(runtime)` and then, on
the very next line, the bindings install function - which is the lambda in
`ReactHost::installBindings` - and `attachGlobals` installs rAF with a plain writable
`setProperty`. Ours therefore lands second and wins. The argument checks and their messages
are React Native's own, word for word, so nothing an app can observe changes except pacing.

The queue is drained from `ReactHost::tick`, which is the 16 ms clock that already exists and
already steps `WebOSAnimationChoreographer` for `useNativeDriver: true`. That is the point of
choosing it over a real vsync source: **"next frame" now means one thing on this platform
rather than two.** `QQuickWindow::frameSwapped` was the alternative and is the wrong one - it
stops firing when the scene is static, so a rAF pump built on it would stall unless it also
forced a repaint every frame forever, which on a television is GPU burned to keep a clock
running.

Two details in it are load-bearing:

* **The pending list is swapped out before dispatch.** A callback that asks for another frame
  - which is how rAF is normally used, and exactly what `Animated`'s JavaScript driver does -
  must land in the new list and run next frame. Dispatching out of the live list would let a
  self-rescheduling loop feed itself for as long as it kept going, and the spin would only
  have moved from the timer registry into the queue.
* **Cancelling reaches the batch being dispatched**, by marking rather than erasing, since the
  loop is walking that vector. Cancelling from inside an earlier callback of the same frame is
  specified behaviour and is how an app stops an animation without letting one more frame
  through.

After, from the same probe and the same binary:

```
RAF   ticks=329 in 5251ms = 63 Hz
TIMER setTimeout(16) ticks=322 = 61 Hz
DELTA min=12ms max=17ms mean=15.99ms
ANIMATED 200ms JS driver updates=13 (expected about 13)
```

78% of a core to 4%, and 902 MB resident to 208 MB - the memory was 1.1 million rAF
callbacks' worth of per-call `RN$rafFn` wrappers and timer entries, allocated and collected
as fast as the event loop could turn.

A second probe asserted the contract rather than the rate, and is the one to rebuild before
touching any of this: ordering, cancellation before the frame, cancellation from inside the
batch being dispatched, a nested request deferring to the next frame rather than running
inline, the timestamp advancing between frames, and both of React Native's argument errors.
Eight checks, all passing - because pacing something is the kind of change that looks right
at 60 Hz and has quietly broken cancellation.

**Noticed in passing, and deliberately left alone.** The timestamp rAF hands a callback is
large - 1,628,031,635 ms against a system uptime of 1,628,049,490 ms - because
`performance.now()` counts from **boot** rather than from app start. That is not this port's
doing and not a bug to file: it is React Native's behaviour on every platform, and upstream
says so where it happens, in `NativePerformance::now`:

```cpp
  // This is not spec-compliant, as this is the duration from system boot to
  // now, instead of from app startup to now.
  // This should be carefully changed eventually.
```

`timeOrigin` is matched to it - `unsafeOriginFromUnixTimeStamp`, Unix epoch to boot - so the
pair is self-consistent and `timeOrigin + now()` still lands on `Date.now()`. The two cannot
be changed independently, which is most of why this port should not change either: a platform
where the clock starts near zero when every other React Native platform's does not is a
surprise bought at the price of a harmless deviation.

What matters for rAF is narrower, and is the reason `AnimationFrameQueue` reads
`performance.now()` rather than keeping a clock of its own: **the frame timestamp and
`performance.now()` must be the same clock**, because `performance.now() - timestamp` is an
ordinary thing to write. An app-relative frame timestamp beside a boot-relative
`performance.now()` would break that silently, in arithmetic that looks correct.

Precision is not a consideration either way, though it is the first thing anyone reaches for:
at 1.6e9 ms a double's ULP is 2^-22 ms, about 0.24 ns, and at a hundred days of uptime still
only about 2 ns. The one genuine cost of a boot-relative clock is that its magnitude tracks
host uptime, so anything that only misbehaves at large values stays hidden on a freshly booted
development machine - the same shape as the 1.0e7 sentinel that put right-aligned text ten
million pixels off screen. That is an argument for a test, not for a different epoch.

**Followed rather than diverged from, and #69 is the watch.** Checked on React Native `main`
at `90b2ba556dfb`: byte-identical to 0.86, so nothing has moved. There is no upstream issue or
PR asking for it either - the relevant work is all landed and all tagged
`Changelog: [Internal]`, so it will never surface in a release note. The signal to watch is the
file itself, and the "Partial support" qualifier on
[reactnative.dev/docs/next/global-performance](https://reactnative.dev/docs/next/global-performance):
when that qualifier goes, the fix landed. (Searching for it: `facebook/react-native` now
redirects to `react/react-native`, and the old `repo:` qualifier fails.)

**What matters here is not the waiting but the two lines that must move with it.** Nothing in
this port shadows `nativePerformanceNow` or `NativePerformance`, and ReactCommon is compiled
from the consuming app's install, so an upstream fix arrives on upgrade with no work. But two
sites write DOM high-resolution timestamps that JavaScript subtracts from `performance.now()`:

* `platform/WebOSView.cpp:104` - `touch.timeStamp = HighResTimeStamp::now();`
* `platform/FocusManager.cpp:998` - the same, in `touchAtCentreOf`

Upstream would rebase `NativePerformance::now()`; it would not rebase these. A `PanResponder`
computing `performance.now() - touch.timeStamp` would get the boot-to-process-start offset as
its `dt` - on a set that has been on a week, roughly 6e8 ms. Not a crash and not a zero: a
plausible-looking enormous number, which is worse, and the same shape as the sentinel above.
Those two lines are this port's half of the pairing invariant.

`requestAnimationFrame` is safe and deliberately so: `AnimationFrameQueue::frameTimestamp()`
reads JavaScript's `performance.now()` rather than calling `HighResTimeStamp::now()` in C++,
so the frame timestamp is definitionally the same clock as anything an app compares it to.
That was the reason for reading it through JavaScript and it is where the choice pays.

## One number doing two jobs, and a field that rendered blank

A single-line `<TextInput style={{textAlign: 'right'}}>` - or `'center'` - rendered empty.
Not misaligned: empty. The value was there, `onChangeText` reported every keystroke, and the
glyphs were about ten million pixels to the right of the field.

`layoutText`'s `maximumWidth` was doing two different jobs. It is the budget a line may fill
before it breaks, and it was also the width a finished line is aligned *within*:

```cpp
if (std::isfinite(maximumWidth)) {
    const qreal slack = std::max(qreal(0), maximumWidth - line.naturalTextWidth());
    switch (alignment) {
        case TextAlignment::Center: x = slack / 2; break;
        case TextAlignment::Right: x = slack; break;
```

Those are the same number for a paragraph, which is why it went unnoticed. They are not the
same for a caller that suppresses wrapping by laying out in an enormous box, and
`WebOSTextInputView` is exactly that caller: a single line is laid out at `1.0e7`. The
sentinel is finite, so the guard passed, `slack` came out at ten million, and `x` was set to
it. Multiline escaped because it passes the real `contentWidth`.

**Why the sentinel exists at all**, since the obvious question is why the view does not simply
say NoWrap. It does - and `layoutText` throws it away, replacing the whole text option to
impose its own wrap mode:

```cpp
QTextOption option = layout.textOption();
option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
layout.setTextOption(option);
```

so an enormous budget is the only thing left that means "one line, however long". It has to
stay *finite*, too, because an infinite width switches eliding off further down. Teaching
`layoutText` to respect a caller's wrap mode is the tidier change and was deliberately not
made: it would alter line breaking for every `<Text>` in the app to fix one field.

So the two jobs are two arguments. `layoutText` takes a trailing `alignmentWidth`, defaulting
to NaN meaning "use `maximumWidth`", resolved once and threaded through the shrink-to-fit
search and the elide retries so every pass aligns against the same number. The two `<Text>`
callers - `WebOSTextView` and `TextMeasure` - omit it and are arithmetically unchanged, which
is a stronger statement than a pixel diff: with NaN the resolved width *is* `maximumWidth`.

Measured on the host, glyph extents inside a 600 px field at x=[40,639] with 8 px padding:

| | before | after |
|---|---|---|
| `left` / default | x=[50,106] | unchanged |
| `center` | no glyphs at all | x=[312,368], gaps 272 / 271 |
| `right` | no glyphs at all | x=[573,630], right gap 9 |
| `right`, text wider than the field | no glyphs at all | x=[48,631], left gap 8 - clamped to 0 slack |
| `right` multiline, as a reference | x=[573,630] | identical |

The single-line right-aligned field now lands on the same pixels as the multiline one.

**A second bug fell out of fixing the first, and was the more dangerous of the two.** The
caret is drawn at `contentLeft + caret.x() + 1`, inside a clip rectangle that is the content
box. Once right alignment works, the text ends *on* the box's right edge - so the caret
belonging after the last character sits one pixel outside the clip and is simply not drawn. A
field that accepts every keystroke and shows no cursor is worse than one that shows no text,
and it would have shipped as part of the fix. The caret x is now clamped into the content box,
which also rescues the caret at the end of a full wrapped line in a multiline box, and in a
single line longer than its field. Confirmed by driving the caret to the end of a
right-aligned value and reading the frame back: a 2 px by 30 row bar at x=630-631, against a
content box ending at 631.

Worth keeping in mind for the class of bug rather than this instance: a sentinel is a value
that means something other than what its type says, and it stays harmless exactly as long as
nobody does arithmetic on it. This one travelled two function calls before anything did.

## A press with no duration, and a filter that never fired

`onLongPress` could not fire from the remote. `FocusManager::activate()` synthesised the whole
touch in one call - `onTouchStart` then `onTouchEnd` back to back - and Pressability arms its
long-press timer on the start and clears it on the end, so the timer was cancelled in the tick
it was armed. `delayLongPress`, `unstable_pressDelay` and `pressRetentionOffset` were all
configuring something that could not happen. Press-and-hold for a context menu or a delete
confirmation is a standard television idiom and it was unreachable.

The fix is to give the touch the duration the button was held: `onTouchStart` when OK goes
down, `onTouchEnd` when it comes up. That was the issue's own sketch, and it rested on an
assumption that turned out to be false.

### What a held key actually does, measured on uh6100

**A held key does pass through as one down, a real interval, one up.** Confirmed on the
physical Magic Remote's own device node, where the OK button is `BTN_LEFT` (the M-RCU exposes
no `KEY_ENTER`, `KEY_OK` or `KEY_SELECT` at all - LSM is what converts it to Qt `Key_Enter`).
A three-second hold: down at t=0.002, up at t=3.002, with the app seeing `Enter (down)` at
+29 ms and `Enter (up)` at +3.023 s. So the design is sound.

**`QKeyEvent::isAutoRepeat()` is always false on this stack, and the filter built on it never
fired once.** LG's compositor forwards each repeat as another `wl_keyboard.key` with
`state=pressed` and no release in between, and Qt's Wayland plugin has nothing to distinguish
that from a fresh press. The proof is in where the diagnostic sat: `RN_WEBOS_KEYS` logged
*after* the filter, and Enter is not directional, so a flagged repeat would have been dropped
unlogged. Holding ENTER for three seconds on a USB keyboard attached to the set produced **70
`down` lines and 1 `up`**. All sixty-nine repeats came through unflagged.

Which means the thing the old comment promised to prevent - "a repeat there fires onPress
again and again, so a held button submits a form several times" - **was happening the whole
time**. A held OK on that keyboard fired `onPress` seventy times in three seconds. The bug was
never hypothetical; it was just never looked at, because the only instrument that could have
shown it printed nothing for the events it dropped.

So repeats are now recognised by tracking which keys are down, which is the only definition
available here. The policy is unchanged and finally takes effect: a repeat of a directional key
passes through, so holding an arrow still travels a list; a repeat of anything else is dropped.
The pressed-key set is cleared on `FocusOut`, `WindowDeactivate` and `Hide`, because a key held
while the window loses the keyboard never gets its release, and a key stuck in that set would
have its every future press classified as a repeat and dropped.

**No LG input device sets `EV_REP`** - not one of `LGE RCU`, `M-RCU Builtin [0]`/`[1]`,
`Simple Premium`, `Smart Remote RCU Input` or `AllJoyn Remote`; the attached Logitech receiver
is the only device on the set that does. `input_start_autorepeat()` therefore never arms for a
remote, and the kernel generates nothing for a held remote key. Any repeat a physically held
remote button produces has to come from `lginput2` in userspace, which has the strings for it -
`"====== REPEAT START ======"`, `"Not support long press.(Long key is not defined.)"`,
`lginput_button_setLongKeyProperty` - and by the measurement above those would reach Qt just as
unflagged. Hence the design must not depend on repeats being absent, and does not.

### Instruments, for whoever measures this next

**uinput hot-plug does not work on this set.** A virtual device is created correctly and is
visible in `/proc/bus/input/devices`, and nothing ever reads it: there is no `udevd` and no
`mdev`, so `surface-manager-starfish` enumerates `/dev/input` once at startup - it holds
`event0` through `event11` and nothing else, forever. A device that appears later is invisible
to the compositor permanently.

**Writing `input_event` structs straight into an existing `/dev/input/eventN` does work**, and
is the honest instrument: `evdev_write()` goes through `input_inject_event()` and
`input_handle_event()`, the same path a real device event takes, so kernel input core, LSM,
libim, Wayland, Qt and the app are all the genuine article. Only the RF receiver and `lginput2`
are bypassed - which is exactly the residual gap noted above.

**`ares-do key` cannot test this class of bug.** It is
`luna://com.webos.service.networkinput/test/sendKeyCode`, whose `UInputWriter::sendKeyPress`
emits down and up together. There is no hold API on it.

The set's Python is 2.7.3 and **has no `fcntl` module** - `lib-dynload` ships `_ctypes.so` but
not `fcntl.so` - so ioctls have to go through `ctypes.CDLL(None).ioctl`. And a backgrounded
`( ... &)` inside `ares-do exec` is killed when the channel closes; run it in the foreground.

`RN_WEBOS_KEYS` had no launch parameter, so seeing the remote's keys on a set meant running the
binary by hand under `jailer` with the environment set. There is a `keyLog` parameter now,
beside `focusLog`, `componentLog`, `propLog` and `glLog`. A diagnostic nobody can switch on is
a diagnostic that does not exist, and this one's absence is most of why a dead filter survived.

The host target grew `--hold "<key>,<ms>"` and `--hold-repeat <ms>` for the same reason: the
issue could not settle any of this because `--type` posts discrete press/release pairs and
cannot hold a key. `--hold-repeat` re-sends unflagged `KeyPress` events during the hold, which
is what a repeat looks like here, so the seventy-presses case is reproducible on a desktop. It
needs `Qt::PreciseTimer`: with the default coarse timer Qt groups nearby deadlines within its
5% slack, and a 200 ms hold repeating every 40 ms delivered `down, repeat, repeat, up, down,
repeat` - the instrument reporting its own reordering as platform behaviour.

### After

| scenario | result |
|---|---|
| short tap | PRESSIN 2057, PRESS 2058 (count 1), PRESSOUT 2193, no LONGPRESS - unchanged |
| hold 1000 ms, `delayLongPress={200}` | PRESSIN 1972, **LONGPRESS 2182** (+210 ms), PRESSOUT 2979 |
| hold 3000 ms, repeat every 40 ms | 1 fresh down, **74 repeats dropped**, 1 up; **`onPress` count 1** |
| hold ArrowDown 1000 ms, repeat 150 ms | 7 downs (1 + 6 repeats), focus travelled all five rows |

`onPress` does not fire after `onLongPress` - that is React Native's own Pressability
semantics, not a platform artefact - so the count is only observable on a `<Pressable>` without
an `onLongPress` handler.

One shape worth keeping from the split: a lost release is sent as `onTouchCancel`, not
`onTouchEnd`. Pressability answers an end with `onPress` and a cancel with nothing but
`onPressOut`, and a viewer whose control was unmounted under their thumb never let go of it -
so it must not count as a press.

## The launch said something and nobody was listening

An app could not read the parameters it was launched with. That is how a television app is
deep linked - from the launcher, a voice command, a notification, another app - and there was
no way to reach them from JavaScript at all. `ReactHost::setLaunchArguments` parsed them into
`launchParameters_` and the only readers were `fastRefreshRequested()` and
`devServerBundleUrl()`, covering `devServer`, `bundleEntry` and `fastRefresh`: three
development-only keys and not one production consumer. `startSurface` handed the surface
`folly::dynamic::object()` unconditionally, which is the one place initial props would
naturally go.

Both halves are now wired. `startSurface` passes `launchParameters_` to `setProps`, so the
root component receives them as props - what Android's `getLaunchOptions` and Apple's
`initialProperties` do - and `__webosLaunchParameters` carries the same object for the far
more common app whose root component takes no props and whose navigation decision is made
five files away. `js/LaunchParameters.webos.js` is what an app imports rather than reading a
double-underscored global. React Native's usual answer, `Linking.getInitialURL()`, is
deliberately not used: webOS carries named parameters rather than a URL, and inventing one to
wrap them in would only mean taking it apart again.

### The same bug, one function further down

`77567f0` established that webOS 3.4.0 sends launch parameters FLAT - beside SAM's own fields
rather than nested under `"parameters"` - and fixed the launch path. The relaunch handler in
`registerWithLifeCycle` went on reading `reply["parameters"]` and nothing else. So on the same
firmware, a deep link arriving at an app that was *already running* was dropped in exactly the
same silence: no error, no log line, an app that never learned it had been asked for anything.
The identical bug, in the second of the two places that needed the fix.

There is one `launchParametersFrom()` now, called from both, so that a shape learned on a
television is learned once.

**Its reserved-name list depends on where the payload came from**, and that distinction is
load-bearing rather than fussy. A launch arrives as argv and carries SAM's five names; a
relaunch arrives as a luna subscription reply, which adds `subscribed` from the bus and
`message` or `event` - the two lifecycle interface versions' names for what happened, which
`registerWithLifeCycle` reads itself. Stripping the reply's three from launches as well would
be tidier by one argument and would quietly drop `-p message=...`, which an app is perfectly
entitled to send. Silently dropping a parameter somebody meant is the whole of what this
function exists to stop doing.

### Two rules that are easy to get backwards

**A relaunch that carries nothing does not clear what the launch carried.** "Nothing was said"
is not "forget what was said". `webosRelaunch` fires either way, because being brought to the
foreground is a thing an app may want to know about on its own, and a listener that only wants
deep links sees `{}` and does nothing.

**A relaunch that does carry parameters updates the global but does NOT re-`setProps` the
running surface.** Initial props stay initial, as they do on every other platform; pushing new
ones would re-run `runApplication` underneath a viewer.

### Measured on the host

`rn-host` grew `--launch-param key=value` and `--launch-params '<json>'`, feeding the same
normalisation the device uses, because none of this was testable off a television before.

| launch | root props | `getLaunchParameters()` |
|---|---|---|
| nothing | `{}` | `{}` |
| nested `{"parameters":{...}}` | `{"mode":"play","contentId":"12345"}` | identical |
| flat webOS 3 payload | `{"contentId":"12345","mode":"play"}` | identical |
| flat, carrying `message` | `{"message":"hello","contentId":"7"}` | identical |

The last row is the regression the split reserved-list prevents; `nid` and the `@`-prefixed
field are stripped from it, and `message` survives.

### What a desktop cannot prove

`platform/LunaService.host.cpp` never fires subscriptions, deliberately, so no
`registerNativeApp` reply ever reaches the relaunch handler on a host. The normalisation is
exercised by feeding reply-shaped payloads through the function and the JavaScript side by
emitting `webosRelaunch` on its own channel, but **native delivery of a relaunch is untested
off a set** - and that is #39's ground rather than this one's.

### Then measured on a uh6100, which corrected two things

**Launch parameters do reach JavaScript on a real set.** argv is flat exactly as `77567f0`
said, both routes agree, and nothing coerces on the way - the JSON type is whatever the
launcher sent. `ares-launch -p contentId=12345` encodes strings, so JavaScript sees
`"12345"`; the same app launched through luna with real JSON types receives `12345`, `true`
and `1.5` unchanged. That is worth knowing before writing `contentId === 12345`.

**The relaunch reply is NESTED on this firmware, not flat.** The inference above was wrong,
though in the harmless direction, since nested is the preferred branch. What was not harmless
is what the nested object contains:

```
{"message":"relaunch","returnValue":true,
 "parameters":{"@system_native_app":true,"contentId":"77","launchHidden":false,
               "nid":"org.webosbrew.rn.example"}}
```

SAM's bookkeeping is INSIDE the wrapper, beside the deep link - and the nested branch
returned `*parameters` whole, on the reasonable-sounding assumption that a payload which
bothered to wrap the app's parameters would have kept its own fields outside. So an app was
handed `nid` and `launchHidden` as though it had asked for them, and worse: a relaunch
carrying no parameters at all still came back non-empty, passed the "did this say anything?"
test at both call sites, and overwrote the parameters the app was launched with. Being
brought to the foreground erased the deep link that started the app - defeating the one rule
this code went out of its way to get right. The filter now runs on whichever shape was found,
which is the only reason to have preferred one shape over the other in the first place.

### And found the reason the relaunch never arrives at all on webOS 3

`registerApp` **does not exist on webOS 3.4.0's SAM**. The example declares
`nativeLifeCycleInterfaceVersion: 2` (the default in `cmake/WebOSPackage.cmake`),
`registerWithLifeCycle` trusts `getAppInfo` and subscribes to `registerApp`, and the bus
answers:

```
user.err  sam LS_NO_METH {"METHOD":"registerApp"} Couldn't find method: registerApp
user.info sam SAM APP_LAUNCH {"status":"running","action":"close_and_launch"}
user.info sam SAM APP_CLOSE {"action":"sigterm"}
```

The app prints `[lifecycle] interface version 2, registering with registerApp` and then hears
nothing, forever. **The subscription failure is completely silent in the app's log.** SAM sees
an unregistered native app and does close-and-launch instead: the deep link does arrive, but
as a cold start, with the process killed and re-execed under the viewer. So on webOS 3.x every
lifecycle event - `relaunch`, `pause`, `close` - is dead for a version 2 app.

The firmware is capable of it. Subscribing to `registerNativeApp` by hand while the app ran
kept the process alive across a relaunch and delivered it, which is how the reply above was
captured, and how the end-to-end path was measured: repackaged as
`nativeLifeCycleInterfaceVersion: 1`, the pid was unchanged across the relaunch and
`webosRelaunch` reached JavaScript with the parameters. That belongs to the lifecycle issue
rather than to this one, and is written up there.

### Why getAppInfo could never have answered the question

The dispatch was a faithful port of SDL-webOS' `SDL_webos_init.c:135-191`, down to the
"absent means 1" rule - and porting it carried across a flaw that SDL never trips over.
`getAppInfo` hands back **the app's own appinfo.json**. So the comment above it, "the app's
own manifest is the authority", was true and useless: the manifest says what the app
DECLARES, and the question anybody actually has is what the firmware IMPLEMENTS. We declare
2, SAM repeats 2, and the method does not exist.

SDL-webOS never meets this because it writes no `nativeLifeCycleInterfaceVersion` into its
appinfo at all, so it always resolves to 1 and always calls `registerNativeApp`; its version
2 branch has never run against a SAM that lacks the method. Declaring nothing is a real
answer and it is not this port's, because version 1 has no `pause` - the app is killed
instead - so taking SDL's default would trade a webOS 3 failure for a regression on every
newer set.

So the manifest goes on declaring what the app SUPPORTS and the bus is asked what the
firmware PROVIDES. `subscribeToLifeCycle(bool)` inspects `returnValue`, and a refusal is
both logged and recovered from, once, version 2 to version 1. Never the reverse: a set that
refuses `registerNativeApp` is not one this port knows anything about, and retrying in a
circle would be worse than stopping.

The logging is half the fix. The rejection reply carries no `event` or `message` field, so
the callback returned without a word and the app looked registered forever - the same shape
as the dead auto-repeat filter and the missing `keyLog`: a bug that survived because the one
thing that could have reported it said nothing.

Measured on uh6100 after the change:

```
[lifecycle] interface version 2, registering with registerApp
[lifecycle] registerApp was refused: Unknown method "registerApp" for category "/"
[lifecycle] falling back to registerNativeApp; this firmware has no version 2 interface
[lifecycle] interface version 1, registering with registerNativeApp
[lifecycle] registered
```

and a relaunch of the running app: pid 19732 before, 19732 after, `[lifecycle] relaunch` in
the log, `RELAUNCH {"contentId":"99"}` in JavaScript with none of SAM's bookkeeping. No
`close_and_launch` in SAM's own log any more. The refusal arrives as an ordinary
`returnValue: false` reply carrying `errorText`, which is what makes this detectable at all.

## SAM never says close, it just sends SIGTERM

`webosClose` was emitted and then `QCoreApplication::quit()` ran on the next statement,
stopping the loop that would have delivered it - so the one hook an app has for saving
anything on the way out never fired. That much was in the issue. Fixing it produced a grace
period of 250 ms, a number with nothing behind it, and looking for the real one found
something better: **on webOS 3.4.0 that code path never runs at all.**

**SAM does not send a close event to a native app on this firmware.** The `LSMessage*` stored
by `registerNativeApp` has exactly one consumer in `/usr/sbin/sam` -
`NativeAppLifeHandler::relaunch` at `0x954b8` - and `close()` never looks the subscription
up. It is a relaunch-only channel. Confirmed by closing the app five times on a uh6100: not
one `[lifecycle] close` line, ever.

What SAM actually does, `NativeAppLifeHandler::close` at `0x94984`:

```
94aae  mov.w r0, #1000    @ 0x3e8      ; the grace period, in ms
94ab4  ldr   r1, [pc, ...]             ; -> start_force_close
94ab8  blx   g_timeout_add
94b56  bl    run_close_system_command(pids, "SIGTERM")
```

One second, compiled in, stated twice in the same function (the second as `1.0e9` ns against
`CLOCK_MONOTONIC`). Then `start_force_close` sends SIGKILL and repeats on the same 1 s timer
until `try_count > 10`. `/etc/palm/sam-conf.json` has no timeout key of any kind - there is
nothing to configure, and this is not a setting.

There is no `kill()` import in the binary at all: it shells out, `"/bin/kill -s %s %s"`, with
pids from a `popen("pstree -p ...")` so that descendants are signalled too.

**Measured on uh6100**, `/var/log/messages` monotonic timestamps:

| | |
|---|---|
| close request → SIGTERM | 349.5, 349.1, 340.9, 344.6 ms |
| SIGTERM → SIGKILL (app frozen with SIGSTOP so it cannot cooperate) | **1324.6 ms, 1321.6 ms** |
| SIGTERM → dead, app cooperating | 21.3 ms |

`status:15` versus `status:9` in `NL_APP_CLOSED` says which signal did it. The ~320 ms over
the compiled second is SAM's own `pstree` shell-out being slow on this hardware; it belongs
to no contract and is deliberately not spent. The ~345 ms before SIGTERM is the same latency
and is likewise not the app's to use.

### So the shutdown path is SIGTERM

A handler sets a flag - nothing else is safe from a signal handler - and `ReactHost::tick`,
already running every 16 ms, picks it up. Sixteen milliseconds of latency against a
thousand-millisecond budget is not worth a self-pipe and a `QSocketNotifier`. `SA_RESTART`,
because the handler only sets a flag and nothing wants an interrupted syscall to stay
interrupted. Not `SIGINT`: on the host target Ctrl-C should still kill a run outright rather
than spending three quarters of a second on listeners nobody is waiting for.

**750 ms of SAM's 1000 goes to JavaScript**, the rest to getting out. A window rather than a
drain, for the reason a drain would have missed: the listener is JavaScript and the
interesting half of what it does is a microtask or a timer behind it, so what it needs is
frames. The loop keeps turning and `tick()` does its usual `callExpiredTasks` and
`drainMicrotasks`.

Verified on the host target, which could not test this before because the old path hung off
a lifecycle event the host stub never fires:

```
[lifecycle] SIGTERM: closing, 750 ms for webosClose listeners
CLOSEPROBE listener ran
CLOSEPROBE microtask at +0ms
CLOSEPROBE tick 1 at +48ms
...
CLOSEPROBE tick 14 at +685ms
exited 866 ms after SIGTERM, code 0
```

Fourteen frames, the microtask, and out with 134 ms to spare against the compiled second. If
teardown ever overruns and SIGKILL lands inside it, that is acceptable: the event has been
delivered and the process is going away regardless. What must not overrun is the window the
listener runs in.

### Corroborated from two independent sources

The 1000 was then read a second way, out of `webos-firmwares/05.70.50.01-HE_DTV_W16R` -
starfish 3.4.3, the same panel generation as the uh6100 - where `NativeAppLifeHandler::close`
at `0xb61d4` arms `g_timeout_add(1000, start_force_close, ...)` before shelling out to
`/bin/kill -s SIGTERM`. And a third, in webOS OSE's own source:
`src/core/lifecycle/life_handler/nativeapp_life_handler.cpp:34` is
`#define TIMEOUT_FOR_FORCE_KILL 1000`, and OSE HEAD still carries `TIMEOUT_CLOSE = 1000` in
`src/base/RunningApp.h` with the comment "App should be closed within 1 second". **Stable
from starfish 3.4.3 to OSE HEAD**, compile-time in all three, configurable in none.

OSE also confirms the structural finding by a different method than reading a disassembly:
`NativeAppLifeCycleInterfaceVer1::CloseAsPolicy` sends SIGTERM and arms the timer with **no
`SendEvent` call anywhere in it**, and the only payload version 1 ever produces is
`MakeRelaunchParams`. The 3.4.3 binary agrees from the other end - its `.rodata` holds no
`"message"`, `"relaunch"` or `"close"` event literal to build such a payload from.

`start_force_close` is a **repeating** 1 Hz source, not a one-shot: SIGKILL, `try_count++`,
return `G_SOURCE_CONTINUE`, and at `try_count > 10` one last kill of the parent alone. So the
full escalation runs about eleven seconds, though nothing after the first SIGKILL concerns a
process that has already died.

**There is no acknowledgement.** No reply, no luna callback, nothing to send. `StopTimerToKillApp`
is called only from the `GChildWatch` on process exit: the timer is cancelled by the app
actually dying and by nothing else. Exiting IS the acknowledgement.

### What version 2 would allow, if this port ever meets it

The lifecycle `close` branch is kept for firmware that implements it and routes through the
same shutdown - but its budget is not the same second. OSE's
`NativeAppLifeCycleInterfaceVer2::CloseAsPolicy` sends `{"event":"close","reason":...}` and
then arms **1000 ms when `item->IsMemoryReclaim()` and 10000 ms otherwise**, with no SIGTERM
at any point. An ordinary version 2 close therefore allows ten times what is spent here.

The smaller budget is used anyway, deliberately: which of the two applies depends on a
`reason` string this port has never seen, and being killed mid-write is worse than exiting
with time to spare. It stays conservative until a set that implements `registerApp` can be
measured. Also worth knowing when that happens: QML and web apps have no timeout on this path
at all - `qmlapp_life_handler.cpp` and `webapp_life_handler.cpp` contain no SIGTERM, SIGKILL
or timeout, delegating to the QML runner and WAM. The 1000/10000 pair is native-only.

Two things to remember about the other end of the same second: SIGTERM goes to the app **and
every descendant**, so a child process gets it at the same moment; and closes routed through
LSM (`close_app_via_lsm` → `ensure_lsm_close_with_timer`, a **1300 ms** constant at
`0x89624`, reached when `closeByAppId` carries `tryToMakeScreenshot`) add that delay *before*
SIGTERM without enlarging what comes after it.

## The blur was aliasing, and the downsample never asked how big the picture was

Two things, found together because measuring the second exposed the first.

### The reduction point-sampled

`WebOSBlurPass::apply` binds its source with `QSGTexture::bind()`, whose minification filter
is `GL_NEAREST` unless somebody says otherwise, and nobody did. The first pass is the one
that reduces resolution - so it threw away every texel it did not land on. That is not
residual blur, it is aliasing, and it measured a **flat ~10 MAE at every radius and every
scale** on hard-edged content, unmoved by making the blur wider.

It has been shipping since downsampling existed, at radius >= 24 where the old rule already
reduced. Visible rather than merely numerical: at radius 32 a grid of one-pixel lines six
texels apart came out markedly too dark, because the point-sampled reduction landed between
the lines and discarded them.

Four `glTexParameteri` calls fix it. The reduction becomes a 2x2 box, which the hardware
does for free:

| radius 8, scale 2, worst hard-edged region | before | after |
|---|---|---|
| MAE | 10.61 | **0.56** |
| p99 | 27.0 | **4.0** |

Against an independent CPU Gaussian, radius 32 went from 11.11 MAE to 0.84 and radius 48
from 11.25 to 0.83 - thirteen times closer, at radii that were already shipping. **Every
threshold below is measured with this in place and none of them hold without it.** The old
comment's reasoning that "the result is drawn back through a linear filter, which is itself
a blur, so the error goes the right way" was half true: the UPSAMPLE was linear. The
downsample never was.

### Three constants, because the error is not a function of one thing

The trigger was `sigma > kMaxSigma` with `kMaxSigma = 10`, so reduction began only above
radius ~23.5 and nothing considered how many pixels were being blurred. A 1920x1080 image at
radius 8 blurred at full resolution: about 2M pixels, two passes, ~13 taps.

Measured on uh6100 against the full-resolution output of the same pass, photographic and
hard-edged UI content scored separately:

**The floor is on the radius left AFTER reduction, and it is content dependent.** The knee is
about 2.1 for photographs and about 3.5 for hard-edged UI - flat fills, one-pixel borders,
text. The stricter governs, because the pass is handed a texture and not a genre. **4**
measures a worst hard-edged cell of 0.56 MAE / 4.0 p99, which is finer than the 1.45 MAE a
one-step change of `blurRadius` produces: the artefact is below the granularity of the
control that asked for it, which is the line this picks. Dropping to 3 costs 1.8x the error
and buys nothing on the cost curve; dropping to 2 costs 3.2x.

**The size clamp is load bearing on its own.** Error tracks the TARGET's absolute size, not
the source's and not the resulting radius - and the collapse is clean, the same target
scoring the same however it was reached. At a resulting radius of 4: 640x480 -> 0.29 MAE,
160x120 -> 0.77, 80x60 -> 1.10, 40x30 -> 1.80, 20x15 -> 3.4-7.2, 10x7 -> 9.7-13.9. Without
it an 80x60 image at radius 32 satisfies the radius floor at scale 8 and measures **9.69
MAE**. The short side is the metric because it is what runs out first. **64.**

**The ceiling exists because error does not track the resulting radius alone.** At every
resulting radius a larger scale measures worse, and with the single strided reduction this
pass does, scale 4 has a floor of ~3 MAE on hard edges no matter how large the radius - the
detail is gone and no amount of blur puts it back. A chained halve-and-blur would not have
that floor and would make scale 4 safe (0.96 MAE), but that is a different pass. **2.**

Cost on uh6100, 1920x1080, one full blur per composited frame:

| radius | scale 1 | scale 2 | scale 4 |
|---|---|---|---|
| 8 | 7 fps / 143 ms | **12 fps / 83 ms** | 15 / 67 |
| 32 | 5 fps / 200 ms | 10 fps / 100 ms | 12 / 83 |

Full-resolution fill is ~9-11 ms per bilinear tap. The first halving returns ~60 ms of the
~76 ms a radius-8 blur spends there, the second ~16 ms, the third nothing measurable - so
**the cost curve flattens one step before the quality curve breaks**, which is the
comfortable case: the conservative ceiling costs almost nothing.

### The tap budget still overrides all of it

`gaussianKernel` clamps its half-width to `(kMaxTaps-1)*2` texels, so a resulting sigma above
10 truncates the Gaussian - narrower than the radius asked for and boxy at its edge, which is
worse than resampling. A second short loop therefore reduces past the quality ceiling when
sigma demands it, above radius ~48, which is exactly where HEAD already reached scale 4. It
overrides the size clamp too: a 128x128 source at radius 60 lands on 32x32. Tolerated rather
than measured, on the argument that a radius that large against an image that small is a flat
wash whichever way it is computed - and it is what the code did before, whose loop had no
notion of size at all.

### What this does not touch

At 1080p there is a **fixed ~34 ms per frame just for running the pass**, independent of the
blur target's size: the control renders at 30 fps and the pass takes it to 15 even at scale
16, where the target is 120x67. Downsampling cannot touch it, so the best a 1080p radius-8
blur can reach is ~83 ms against the control's 33 ms. Probably render-target switching on a
tiled GPU; that is #70.

## A mirror is not a rotation, and webOS 2 has nowhere to put one

`<FlatList inverted>` rendered in ordinary order - oldest at the top, scrolled to the wrong
end - which is the standard chat pattern broken for every list that uses it, because
`virtualized-lists` implements `inverted` as exactly `transform: [{scaleY: -1}]` on the list
and on each cell.

`WebOSView::applyTransform` decomposed the incoming matrix with two calls to `std::hypot`,
which is a magnitude and cannot see a sign. So `scaleY: -1` arrived as a scale of 1 - an
identity transform, a frame pixel-identical to no transform at all - and `scaleX: -1`, whose
magnitude is also 1, had its leftover sign come out of `atan2(0, -1)` as a **180 degree
rotation**, turning content upside down instead of mirroring it. The one diagnostic aimed at
this code compared the two magnitudes, and for a pure flip both are 1, so it was silent on
precisely the case its neighbours got wrong.

**A reflection cannot be absorbed into the rotation term**, however much the arithmetic looks
like it might: rotations preserve handedness and reflections reverse it, so no angle equals a
mirror. The sign of the 2x2 determinant is what distinguishes them, and it factors out as
`scale * rotation * mirror` with the mirror innermost - which is not a preference but where
it lands, since it is post-multiplied onto a transform Qt has already filled in. Either axis
can carry any reflection (`diag(-1,1)` is `diag(1,-1)` turned half a turn), so the axis is
chosen to leave the smaller rotation behind: `scaleY: -1` then reads as a vertical mirror
with no rotation rather than a horizontal mirror plus 180 degrees. Identical pixels, but a
log line a person can recognise.

### QQuickTransform does not exist on webOS 2

The obvious way to put a mirror on a `QQuickItem` is a `QQuickTransform` subclass, and
`rn-example-verify` rejected it:

```
##### On Firmware 04.06.75.01, webOS 2.2.3, OTA ID: HE_DTV_W15M_AFAAABAA
* Symbol _ZTI15QQuickTransform is undefined
* Symbol _ZN15QQuickTransformC2EP7QObject is undefined
```

webOS 2.2.3 is Qt 5.2.1, where `QQuickTransform` was private and unexported; it became public
later. `QQuickScale`, `QQuickTranslate` and `QQuickMatrix4x4` are absent from that dump too -
**there is no exported way to put a transform on a QQuickItem on that firmware**, and
`RN_WEBOS_RELEASES` is `>=2`, so it is in range. Only `QSGTransformNode` (Qt 5.0) is
available everywhere.

So the mirror goes in the scene graph, on the item's own `QSGTransformNode` via
`UpdatePaintNodeData::transformNode`, which sits above the paint node and above every child
item's node - so the whole subtree reflects, which is what a transform on a view has to do.
This is the second time the compat checker has earned its place by failing a build that
compiled and linked perfectly well here.

### Three consequences, none of them optional

**Qt recomputes the matrix and throws the mirror away.** Moving or resizing an item makes Qt
rebuild its transform from scratch and mark the item dirty for TRANSFORM, not for content -
so nothing would ask for the mirror back. `geometryChanged` calls `update()` when mirrored,
and since `updateDirtyNode` recomputes the matrix before calling `updatePaintNode`, the
mirror is written on top of the fresh one in the same pass. It matters most for what never
goes through `applyLayoutMetrics`: a scrolling ancestor moves its content by setting a
position directly, and an inverted list is a mirror with a scroll view inside it.

**Qt's hit testing cannot see it.** Input is mapped through `itemToParentTransform` - x, y,
scale, rotation, the transform list - and never looks at node matrices at all. So a
scene-graph mirror is invisible to `contains()` and to every mouse handler, and a click in an
inverted list would land on the row mirrored opposite the one under the pointer. `contains()`
and the three mouse handlers now recover the true scene point and re-map it through a chain
that includes the mirrors, short-circuiting to Qt's own answer when nothing in the chain is
mirrored - bit-identical in that case, which is every app that does not invert a list.

**A mirror between the glass and the content reverses a drag.** `WebOSScrollView` measures
deltas on the glass and spends them in content space, so the parity of the mirrors up the
chain (±1 per axis) multiplies the delta in and the consumed distance back out. Two mirrors
on one axis cancel, which is not a curiosity: `inverted` puts one on the list and another on
every cell, and the cell contents are upright precisely because they do.

### Measured

Marker centroids, a red bar on the top edge and a blue bar on the left so a mirror is
distinguishable from a half turn:

| case | before | after |
|---|---|---|
| `scaleY: -1` | identical to no transform | vertical mirror, red bar at the bottom |
| `scaleX: -1` | 180 degree rotation | horizontal mirror, blue bar on the right |
| `scaleY: -1` + `rotate 30deg` | 144 px out | 0.02 px |
| `scale: -1`, `scale 0.5`, `rotate 45deg` | correct | unchanged |

Worst error 144 px before, 0.17 px after, the remainder being antialiasing on the 45 degree
edges. `<FlatList inverted>`: rows read `8 7 6 5 4 3 2 1 0` top to bottom, starting scrolled
to the newest, with row text upright; a click at the top of the list reports row 8, and with
the input correction disabled the same click named the wrong row.

The warning was rebuilt rather than adjusted: it now reconstructs the second matrix column
from what was extracted and compares. By construction nothing that IS a rotation, mirror,
uniform scale or translation can trip it, and it newly catches a skew, which was silent
before.

## A password in plain text, and nineteen traits behind it

`<TextInput secureTextEntry>` rendered the password. Every character, on a television
screen, in a living room. That was the visible end of one structural gap, and the gap was
not in the renderer: `js/TextInput.webos.js` declared fourteen props in `validAttributes`
and this platform supplies its own view config, so **every trait outside that list was
dropped in JavaScript before it could reach C++**. Twenty of them, `secureTextEntry`
included.

**Beneath the view config the reason was the same for all twenty.** `BaseTextInputProps` -
the shared half of React Native's text input props, and the only half this port had ever
used - has a field for none of them. It carries text, placeholder, colours, `maxLength` and
the text attributes a paragraph needs, and that is genuinely all it is meant to carry.
Everything about how a field BEHAVES is what each platform's own props class adds:
`AndroidTextInputProps` has twenty-odd fields of its own and iOS the same again. This port
had no such class, so there was nowhere for any of these to land even if JavaScript had sent
them.

So it grew one. `platform/WebOSTextInputProps.h` is the parallel of `HostPlatformViewProps`,
which this port already maintained for the view, and `WebOSTextInputShadowNode` is built on
it instead of on the shared class. Everything else follows from that: the twenty names go
into `validAttributes`, `MountingManager` casts to the new type, and the prop audit reads
it.

### The masking masks what is DRAWN

`secureTextEntry` never touches the value. `WebOSTextInputView::displayText()` returns a
string of U+2022 of exactly the same length, `onChange` carries the real characters, and
`text_` holds them - which is what makes the caret arithmetic survive. Every caret position
here is computed from the LAID-OUT text (`QTextLine::cursorToX`, `xToCursor`), so a mask of
a different length would have put the caret in a different place from the character it
belongs to. Same length, same indices, and the caret lands between two bullets exactly where
it landed between two letters.

Two places had to follow the mask rather than the value.
`WebOSTextInputShadowNode::measureContent` measures a bullet string now, because the
intrinsic width has to be the width of what will be drawn and a bullet is wider than an `i`.
And `inputMethodQuery` withholds the surrounding text and the cursor position for a masked
field: the input context is another process on a television - Maliit, over wayland - and
handing it the plaintext so it can offer better predictions is precisely what a field marked
secure is asking not to happen. Qt's own `QLineEdit` withholds them in password mode for the
same reason.

Measured by reading pixels rather than by looking. Two fields with the same nine-character
value, identical in every other way: the masked one draws nine glyphs of identical width,
identical ink and even spacing, and the plain one draws nine glyphs of which no two are
alike. That difference is the whole claim, and it is machine-checkable.

### Three groups, and the audit says which is which

**Read by the renderer, and provable here:** `secureTextEntry`, `caretHidden`,
`selectTextOnFocus`, `clearTextOnFocus`, `enablesReturnKeyAutomatically`, `rows`.

`selectTextOnFocus` is the one that looks like it contradicts "selection is deliberately
absent", and does not. That decision is about a selection a viewer MAKES, which needs a
gesture a remote has not got. This one is made by focus itself, covers the whole value and
nothing else, and the next keystroke replaces it - no gesture involved, and the band is
drawn so the viewer can see what they are about to lose. Drawn as a translucent fill behind
each laid-out line rather than through `QTextLayout`'s selection formats, which would have
put `QTextCharFormat` on the firmware symbol surface for no gain.

`enablesReturnKeyAutomatically` has no key to grey - LG's keyboard draws its own and takes
no instruction about it - so the SUBMIT is suppressed instead, which is the behaviour the
prop exists to produce. A newline in a multiline box is not a submit and is left alone.

**Read by the renderer, far end unverified:** `keyboardType`, `inputMode`, `returnKeyType`,
`enterKeyHint`, `autoCorrect`, `spellCheck`, `showSoftInputOnFocus`. These become
`Qt::ImHints` and `Qt::ImEnterKeyType` and go out over the wayland text-input protocol.
This side can be checked; whether MaliitServer shows a number pad when told the field holds
a number cannot be, from a desktop. It matters more here than on a phone because the
on-screen keyboard is the only keyboard - `keyboardType="numeric"` is the difference between
a PIN pad and a QWERTY grid the viewer has to arrow around - which is a reason to send the
hint, not a reason to claim it arrives.

**Cannot work here, and carried anyway:** `autoComplete`, `textContentType`,
`importantForAutofill`, `contextMenuHidden`, `clearButtonMode`, `keyboardAppearance`,
`inputAccessoryViewID`.

Carrying them is the point. A prop absent from `validAttributes` never reaches C++, so it
never reaches `PropAudit` either - and a prop the audit cannot see is a prop it cannot
report. Silence is what made this a nineteen-item bug rather than a one-item one. They are
in the props struct so that `RN_WEBOS_PROPS=1` names each of them and says why:

    [props] WebOSTextInput: autoComplete (cannot reach this platform)
    [props] WebOSTextInput: keyboardAppearance (not applicable on a television)

The three autofill spellings are `Unreachable` rather than `NotApplicable`, and the
distinction is worth keeping. A television is a perfectly reasonable place to want a
password filled in - it is the device where typing one is worst - and an app is right to
ask. There is simply nothing at this end to ask: webOS has no autofill provider and no
keychain a third-party app may read. The other four are iOS affordances with no counterpart:
a cut/copy/paste menu needs the selection gesture that does not exist, a clear button and an
accessory view both need something to press them with, and LG's keyboard has one appearance.

## What a list costs, and the leak that is not in the list

Measured after the drag and mirror work, on the desktop host at 8d06037, with a **pinned copy**
of the binary and its Hermes libraries rather than the shared build tree - which turned out to
matter, because the shared `build-host/host/rn-host` was rebuilt underneath the run at 19:50.
A series spanning two binaries would have looked like a finding.

### A long FlatList does not leak the way #45 leaked

5 000 rows, driven scroll, 900 s, **37 270 cell mounts and 37 257 unmounts**:

| | #45, before it was fixed | now |
|---|---|---|
| slope | 9.6-53 MB/min | **182 kB/min** |
| per mount | 780 B - 16.5 kB | **58 bytes** |

50 to 300 times smaller, and the shape is right as well: the run **returns 13 MB to the OS**
at t ≈ 100-140 s, which #45's never did. The idle half of the contrast - the half that made
#45 diagnosable - is exact: a 5 000-row list mounted and left alone sits at 208 880 kB at
every single sample, and inverted at 209 712 kB at every single sample.

182 kB/min is not zero. It was still rising at fifteen minutes and extrapolates to about
11 MB an hour, which on a set that is never closed is worth a soak guard - #51, still open.

### A plain ScrollView holds everything, at about 20 kB a view

`removeClippedSubviews` is unimplemented, and this is what that costs. Static ScrollView, RSS
flat to the kilobyte in every case:

| children | RSS | marginal |
|---|---|---|
| 100 | 210 712 kB | - |
| 400 | 227 240 kB | 58.5 kB/row |
| 800 | 250 932 kB | 59.2 kB/row |

Flat marginal cost across the range is what "nothing is clipped" looks like. Extrapolated,
**5 000 rows in a plain ScrollView is about 488 MB**, against **208.9 MB** measured for the
same 5 000 rows in a FlatList - which is less than a hundred-child ScrollView. Virtualisation
is the only mitigation this platform currently offers.

### The inverted path costs nothing, which was the opposite of the fear

The `geometryChanged` -> `update()` added with the mirror work looked like it would fire per
cell per frame on an inverted list. It does not, and the reason is worth knowing: **the scroll
view scrolls by moving its content item**, so the cells keep their own positions and
`geometryChanged` fires on windowing changes rather than on every frame. Against the identical
non-inverted control over 900 s: +460 kB (0.2%), slopes 182 against 192 kB/min, and rAF ticks
56 230 against 56 224 - the frame beat is the same to six digits.

Forced directly - 200 mirrored views whose layout position changed every frame, about 12 400
`geometryChanged` per second - RSS was flat to the kilobyte at 62 fps.

### What that forcing found instead

The control for that last test leaked, and the mirror did not:

| transform on 200 views moving every frame | RSS slope | fps |
|---|---|---|
| none | **+16.1 / +16.6 / +16.8 MB/min** | 23.6 |
| `[]` | +14.5 MB/min | 24.0 |
| `[{scaleY: 1}]`, the identity | **0** | 62.3 |
| `[{scaleY: -1}]` | **0** | 62.3 |

600 s of the no-transform case: 270.8 -> 419.6 MB, linear, no plateau. The geometry must
change (recolouring every frame is flat); the `<Text>` child is 19/20ths of it; it is not view
flattening, all variants mount 401 views; and it scales per view-layout-update at 60-85 bytes.

`TextLayoutManager.cpp:39` constructs `textMeasureCache_` and **nothing reads it** - the name
appears once in the repository. Every measurement builds a fresh `QTextLayout`. That is worth
fixing on its own and, as the set later showed, is NOT the cause of the growth.

### Then re-run on a uh6100, which contradicted most of the above

Same scenarios at reduced scale on the real Qt 5.12.3, 47 MB baseline instead of 185 MB. Idle
transferred exactly - flat to the kilobyte, `VmData` identical at every sample - and the
ScrollView constant transferred too, 14.9 kB/view against the desktop's 19.7. Nothing else did.

**The identity transform does not suppress anything.** On hardware `[{scaleY: 1}]` grew
FASTER, 33.2 MB/min against 17.4. Per view-layout-update the two are indistinguishable - 438
bytes against 439 - and the transform's only effect is to double the frame rate, which doubles
the growth per minute. The desktop's headline result was a frame-rate artefact.

**Nor is the `<Text>` child the cause.** Removing it takes 439 bytes per update down to 147,
and triples the frame rate, so the per-minute rate is unchanged at 18.5 MB/min. A moving
`<View>` with no text in it grows just as fast in wall-clock terms.

**And most of what looked like leaking is Hermes.** Two controls added on the set - 60 fps
re-render with zero mutations, and colour churn with the geometry held fixed - rise at the same
16-17 MB/min, plateau, and then give it all back in exact 4,096 kB steps:

```
r-none  54,956 -> 75,272 -> 54,976 kB    everything returned
c-none  58,020 -> 100,188 -> 62,688 kB   most of it returned
```

`VmData` moves in 4 MB steps tracking RSS about 1:1, which is Hermes heap segments and matches
#45's massif finding. **So a short run on this platform proves nothing**: both controls looked
exactly like leaks for 90-180 seconds before they turned over. The geometry-changing case did
not turn over in the 210 s before the safety abort - and the controls took up to two minutes -
so whether it is a genuine leak or a larger, slower sawtooth is UNRESOLVED. #72 is rewritten
around that.

The FlatList soak is the one number that got worse rather than clearer: **2.51 kB per cell
mount against the desktop's 58 bytes, 43 times more**, 4.64 MB/min, and it returned nothing.
Still far from #45's 780 B - 16.5 kB, but far enough from the desktop reading to be worth
knowing that the desktop was flattering.

Two things the set could show and the desktop could not. The 4 MB staircase is legible at all
because the baseline is 47 MB rather than 185. And `platform/JSRuntimeFactory.h:23` sets
`kMaxHeapSizeBytes` to 256 MB reasoning from "a quarter of what a 1.3 GB television has" -
where `MemTotal` is 1.05 GB and `MemFree` is 120 MB with an app running, so the ceiling is more
than double what the set can give and the bounded sawtooth alone swings 20-42 MB. That is #73.

No kills: webOS' memory manager never intervened, because the safety thresholds always fired
first, deliberately. Worth knowing that SAM's accounting is far more generous than `/proc` - it
logged `{"free":495}` MB when `MemFree` read 140 MB, counting cache and the 614 MB of swap,
none of which was ever touched (`VmSwap` stayed 0 throughout).

## Asking Hermes instead of guessing from RSS

Everything above was measured with `VmRSS` read from outside the process by a Python loop.
Three runs of the same workload in one afternoon told three different stories, and they were
all true - because RSS alone cannot separate the three things that make it rise:

| Hermes says | RSS says | it means |
|---|---|---|
| `allocatedBytes` rising | rising | JavaScript is **retaining** objects |
| `heapSize` rising, `allocatedBytes` flat | rising | the **GC is holding segments** it is not using - #73 |
| both flat | rising | something **native** is allocating |

`platform/HeapLog.cpp` asks Hermes and the kernel in the same breath, from inside the
process, and writes one `key=value` line per sample:

```
-p heapLog=1000                 a sample a second; RN_WEBOS_HEAP=1000 off a set
-p heapSnapshot=2000,180000     Chrome .heapsnapshot files at 2 s and 180 s
-p heapDir=/tmp/usb             where those go; /tmp by default, which is RAM
```

**The forced collection before each reading is the whole design, and it looks removable.**
This build's GC is Hades - `HERMESVM_GC_HADES` on both targets - and Hades collects the old
generation on a background thread while JavaScript keeps running. Garbage stays counted in
`allocatedBytes` until that thread reaches it, so a sample taken without
`collectGarbage("heapLog")` first measures *how far behind the collector is*, not what is
live. That is precisely how #72 came to be filed on a rise that later gave 20 MB back. With
the collect, `allocatedBytes` means "JavaScript is still holding this" and nothing else.

It is not free, and the cost is the instrument's one blind spot: a forced full collection
flattens the sawtooth of #73. `heapLog` answers the retention question. For the GC-policy
question, sample RSS from outside as before.

Three scenarios on the host, 24 s each, one sample every 2 s, showing that the three rows of
the table are actually distinguishable (columns trimmed):

```
retain   1500 objects/100ms, kept
  ms=2067  allocatedBytes=1,293,560   heapSize= 8,388,608  externalBytes=2,180  vmRssKb=185,260
  ms=22078 allocatedBytes=38,603,344  heapSize=46,137,344  externalBytes=2,180  vmRssKb=224,408

churn    1500 objects/100ms, dropped
  ms=1902  allocatedBytes=924,152     heapSize= 8,388,608  externalBytes=2,180  vmRssKb=184,904
  ms=21756 allocatedBytes=923,904     heapSize= 8,388,608  externalBytes=2,180  vmRssKb=187,296

native   one 1 MB Uint8Array/100ms, kept  (ArrayBuffer storage is malloc'd, not in the JS heap)
  ms=1902  allocatedBytes=924,192     heapSize= 8,388,608  externalBytes=1,050,756    vmRssKb=182,540
  ms=21838 allocatedBytes=957,824     heapSize= 8,388,608  externalBytes=209,717,380  vmRssKb=211,592
```

Row two of the table needs a heavier hand - 60 000 objects per 100 ms, all dropped:

```
  ms=2022  allocatedBytes=924,088  heapSize=25,165,824  vmRssKb=207,320
  ms=4023  allocatedBytes=924,088  heapSize=12,582,912  vmRssKb=195,100
  ms=16019 allocatedBytes=924,088  heapSize= 8,388,608  vmRssKb=191,028
  ms=18023 allocatedBytes=924,088  heapSize=12,582,912  vmRssKb=195,124
```

`allocatedBytes` is bit-identical at every one of eleven samples while `heapSize` moves
between 8, 12 and 25 MB in exact 4 MB steps and RSS follows it 1:1. That is #73's staircase,
named from inside the process, in a run where nothing whatsoever is being retained. From
outside it is a 16 MB swing that looks like a leak.

Two details a reader of the log needs. `numCollections` counts the instrument's own
collections too, and not one per sample: one `collectGarbage` increments it by four in an
idle app and by over a hundred under heavy churn, because Hades collects until it converges.
Use `seq` to count samples. And the per-generation `full_*` / `yg_*` timings read 0 in a
release build.

**Snapshots**, for the "which objects" question that no counter answers. Chrome DevTools'
Memory tab loads two `.heapsnapshot` files and its Comparison view names what was retained
between them and by what. Both come from ONE run, because a second process interns different
strings and Chrome would call the whole heap new. On the host, the `retain` scenario above:

```
[heap] snapshot ms=2172  bytes=4,593,656   path=.../heap-3916222-2000ms.heapsnapshot
[heap] snapshot ms=21292 bytes=73,701,325  path=.../heap-3916222-20000ms.heapsnapshot
```

They are not small and they are not fast - the second took 1.3 s and 73 MB for a 34 MB heap -
and the default directory is `/tmp`, which on a television is tmpfs, which is RAM. Hence
`heapDir`, and hence the byte count in the line: on a set with 120 MB free, writing a snapshot
is a measurable share of the thing being measured.

`scripts/build-hermes.sh` now configures the webOS Hermes with
`-DHERMES_MEMORY_INSTRUMENTATION=ON`. It had been off by inheritance rather than by decision:
Hermes defaults the option to `${HERMES_ENABLE_DEBUGGER}` (`hermes/src/CMakeLists.txt:247`)
and the television build turns the debugger off. Without it `createSnapshotToFile` still links
- the `jsi::Instrumentation` virtual is always present - and throws `std::logic_error` from its
body, which is NOT a `jsi::JSINativeException` and which nothing in React Native would catch;
`HeapLog.cpp` catches `std::exception`, says so in the log, and carries on. `heapLog` itself
needs none of this: `getHeapInfo` and `collectGarbage` are ungated and already work on the
Hermes that is on the set.

Nothing is sampled and no timer exists unless one of the parameters is set:
`ReactHost::startHeapDiagnostics` reads the environment and returns.

## What the instrument said, and how much of the last two days it deleted

`heapLog` (see the section above) was run on a uh6100 against the same scenarios, the same
bundle artefact and the same workloads as the RSS-only runs. It contradicts most of them.

| scenario | `allocatedBytes` | `heapSize` | RSS | verdict |
|---|---|---|---|---|
| idle, 500-row FlatList, 120 s | 1 107 832 constant, 59 of 60 samples | 8 MB constant | +0.08 MB/min | nothing |
| FlatList soak, 440 s, 13 287 mounts | 1.154 -> 1.163 MB | 8 MB constant | **+0.11 MB/min** | collectible garbage |
| moving geometry + Text (#72) | 1 109 640 **bit-identical**, 120 samples | 8 MB constant | **+0.45 MB/min** | **not a leak** |
| the same + identity transform | 1 111 312 **bit-identical** | 8 MB constant | +0.74 MB/min | not a leak |
| 60 fps re-render, no mutations | 1 108 904 bit-identical | 8 MB constant | +0.04 MB/min | nothing |

### The control that makes it a measurement

The binary had to change to carry the instrument, so "flat" could have been the new build
rather than the forced collection. Same binary, same bundle, same scenarios, `heapLog` simply
omitted:

```
g-none  no heapLog   56.2 -> 103.6 MB over 161 s   +17.68 MB/min   aborted on MemFree
flat    no heapLog   52.7 ->  75.8 MB over 281 s   + 4.91 MB/min   2.66 kB per mount
```

Both reproduce the earlier readings. **The binary is not the variable; the forced collection
is.** Everything above a ~1.1 MB live set was garbage the collector had not reached.

And the positive controls, so the flat readings are readings rather than a dead field: a
retain loop moves `allocatedBytes` 1.38 -> 17.6 MB with `heapSize` stepping 8/12/16/20/25 MB in
exact 4 194 304 B units, and a 1 MB-per-100 ms `Uint8Array` moves `externalBytes` 5.2 -> 67.1 MB
with RSS barely stirring.

### What was wrong, in order

* **"FlatList: 2.51 kB per cell mount, 43 times the desktop's 58 bytes, and it returned
  nothing."** Wrong as a retention claim: it is **0.7 bytes per mount** of retained JavaScript
  across 13 287 cycles. The 43x gap was an artefact, and the desktop was **not** flattering
  after all - which is the opposite of what the previous section concluded. #45 is genuinely
  closed, more firmly than the desktop suggested.
* **"#72: whether it is a leak or a larger sawtooth is unresolved."** Resolved: sawtooth. #72
  is closed as not-a-leak.
* **"On hardware the identity transform grows FASTER, 33.2 against 17.4 MB/min."** The compared
  quantity was garbage in both arms. Both retain nothing; the 2x was twice the frame rate
  producing garbage twice as fast - which the per-update figures, 438 bytes against 439, had
  already said plainly and which I read past.
* **"A short run on this platform proves nothing."** True of RSS alone. With `heapLog` a 120 s
  run is conclusive.

### What survives, and where the work actually is

The behaviour is still bad. Without a forced collection an ordinary animated layout that
retains **nothing** takes the set from 56 MB to 104 MB in under three minutes and keeps going.
That is not a retention bug and no snapshot diff will find anything, because there is nothing
retained to find. It is Hades accumulating garbage under a ceiling of 256 MB
(`platform/JSRuntimeFactory.h:23`) on a television with about 120 MB free - #73, now measured.

`externalBytes` was 0 in every real scenario. Worth recording that it counts only native memory
REGISTERED with Hermes, so Qt-side image and text textures would appear as RSS minus `heapSize`
rather than there; RSS was flat under forced collection, so there is no unexplained native
residue in these scenarios either.

The set now carries the `c53173f` build and its bundle, md5 `bc488e94f78627753cbe6826b77557e5`,
rather than the older `25f56ae7…`.

## A heap sized by the machine it is on

`platform/JSRuntimeFactory.cpp` no longer configures one constant. What #73 actually
exposed was not a number that was too big but a number derived from the wrong quantity -
"a quarter of what a 1.3 GB television has", reasoning from `MemTotal`, on a set whose
`MemTotal` is 1.05 GB and whose `MemFree` is 120 MB with an app running. The rule that
replaced it, and why each figure was picked, is written at length in that file; the shape
of it is:

```
available = MemAvailable, or MemFree where the kernel has no MemAvailable
maxHeap   = clamp(available / 2, 16 MB, 256 MB)
initHeap  = clamp(maxHeap / 8,    4 MB,  32 MB)
minHeap   = 0, deliberately - a floor is memory held whether it is needed or not
```

Three of those bounds are chosen so that **a machine with memory to spare gets exactly what
it got before**: 256 MB is the old constant, and a 256 MB ceiling lands `initHeap` on
Hermes' own 32 MB default. Only a device that cannot honour 256 MB is reined in, so no host
measurement taken before this change has to be taken again.

**`MemAvailable` is the honest figure and a webOS 3 television has not got it.** It arrived
in Linux 3.14; the sets run 3.10. So the fallback branch is the one that runs on the
hardware this is for, and it is `MemFree` alone rather than the `MemFree + Buffers + Cached`
that `free` printed for twenty years - that estimate was tried, and against a uh6100's
figures it produces a **151 MB ceiling on a set with 120 MB actually free**, which is #73
again in smaller type. Swap is not counted at all: the uh6100 has 614 MB of it, `VmSwap`
read 0 in every sample ever taken there, and the memory manager kills the group rather than
waiting for the kernel to page anything out.

Derived configurations, from real and synthetic `/proc/meminfo`:

| input | `MemAvailable` | `MemFree` | ceiling | init |
|---|---|---|---|---|
| this desktop | 28 036 512 kB | - | 256 MB | 32 MB |
| uh6100, measured | absent | 120 580 kB | **58 MB** | 7 MB |
| a webOS 1-sized set | absent | 41 000 kB | 35 MB | 4 MB |
| a set under pressure | absent | 9 000 kB | 16 MB (floor) | 4 MB |
| no /proc at all | - | - | 256 MB | 32 MB |

The line is printed unconditionally at startup, before the runtime is built, so a process
that dies building its heap still says what it was trying to build:

```
[heap] config maxMb=32 initMb=4 minMb=0 occupancy=0.75 release=old availableKb=66704 \
       from=MemFree lowKb=-1 meminfoKb=66704 meminfoFrom=MemFree meminfo=/proc/meminfo \
       overrides=none
```

That is a real uh6100 line, and it is 32 MB rather than the 58 MB in the table above for the
reason the rule exists: `MemFree` on that set read 120 580 kB when the table was made and
66 704 kB when this line was printed. **The 58 MB is a snapshot, not a property of the
model.** Three readings on one afternoon: 110 436 kB idle, 66 704 kB with the app running,
87 128 kB after it closed. The arithmetic is unchanged - 66 704 / 2 = 32.6 MB - and `lowKb=-1`
says no threshold was available to cap it further, so this line is the pre-existing code path
taking the pre-existing branch on a smaller input.

`from=` is the source the ceiling was derived from and now has four values:
`memorymanager`, `MemAvailable`, `MemFree`, `none`. `meminfoKb`/`meminfoFrom` are what
`/proc` said regardless, so the two accountings can be compared in every log rather than in
a commit message. `RN_WEBOS_GC_MEMINFO` points the reader at another file, which is how a
television's numbers are exercised from a desktop with 27 GB free. It is environment-only -
no launch parameter - and the `meminfo=` field means a run configured from a fake file says
so in its own log.

### The swing, and what a desktop can and cannot decide about it

The ceiling bounds the sawtooth; it does not shrink it. `OccupancyTarget` and
`ShouldReleaseUnused` do, and both are now settable - `-p gcOccupancy=0.75`,
`-p gcRelease=youngAlways`, `-p gcMaxHeap=48`, and the `RN_WEBOS_GC_*` variables behind them.

Swept on the host over a workload that re-renders 144 views a frame and retains nothing
(`examples/apps/basic/probe-gc.js`), 60 s a cell, ceiling pinned to the uh6100's 58 MB,
`heapLog=1000,nocollect` - **the forced collection has to be off**, or every configuration
reports the same swept heap and the sweep measures the instrument:

| occupancy | release | fps | mean heapSize | mean RSS | max RSS | collections |
|---|---|---|---|---|---|---|
| 0.25 | old | 24.82 | 16.00 MB | 252.7 MB | 256.6 MB | 1026 |
| 0.25 | youngAlways | 21.39 | 16.00 MB | 252.1 MB | 255.4 MB | 889 |
| 0.50 | none | 23.94 | 12.00 MB | 235.2 MB | 238.9 MB | 1156 |
| 0.50 | old | 25.22 | 12.00 MB | 235.0 MB | 239.0 MB | 1193 |
| 0.50 | youngOnFull | 31.48 | 12.00 MB | 235.9 MB | 241.1 MB | 1459 |
| 0.50 | youngAlways | 23.33 | 12.00 MB | 235.0 MB | 238.7 MB | 1098 |
| 0.75 | old | 23.89 | 8.80 MB | 230.2 MB | 234.3 MB | 1362 |
| 0.75 | youngAlways | 23.82 | 9.12 MB | 230.6 MB | 234.8 MB | 1352 |

Frame rate on an unloaded desktop varies by 14 fps run to run, so that column is only
readable in matched triples - three runs of each occupancy, interleaved:

| occupancy | fps (3 runs) | mean fps | mean heapSize | mean RSS |
|---|---|---|---|---|
| 0.25 | 24.82 / 38.34 / 35.82 | 32.99 | 16.00 MB | 254.9 MB |
| 0.50 | 25.22 / 37.88 / 33.26 | 32.12 | 12.00 MB | 237.0 MB |
| 0.75 | 23.89 / 37.01 / 34.95 | 31.95 | 8.77 MB | 232.1 MB |

**`OccupancyTarget` is decidable here and `ShouldReleaseUnused` is not.** Occupancy is
monotonic in both heap size and RSS - 0.75 costs 8.77 MB of heap where 0.25 costs 16.00, and
23 MB less RSS - and within a matched triple the three differ by at most 1.5 fps, in no
consistent direction. Its cost is collections: 1362 against 1193, +14% for the same
allocation throughput. So **0.75 is the default, provisionally**: the only end of the range
with a measured benefit and no measured cost, marked provisional because the cost it might
have is the one a desktop running at 32 fps cannot see on a set that runs the same workload
at 13.

`ShouldReleaseUnused` stays at Hermes' `kReleaseUnusedOld`. All four values are
indistinguishable on the host - 235.2, 235.0, 235.9, 235.0 MB - and the logs say why: the
heap never grew past 12 MB, so there were never unused segments to release. That is a fact
about a desktop, not about the knob, and picking a non-default on the argument alone is
precisely how the old constant got its comment.

One thing the sweep found that is *not* GC policy: RSS rises 8-11 MB/min in every cell,
identically, while `heapSize` is pinned and `allocatedBytes` is bounded. It is not the
JavaScript heap and it is not the collector.

### Collecting on a signal instead of on a timer

Two moments now force a collection, and the pair of before/after figures is logged for each,
because a collection that recovered nothing and a collection that never ran look the same
from one reading:

```
[heap] collect cause=background collectMs=6.63 allocatedBytes=8375048->2749056 \
       heapSize=12582912->8388608 vmRssKb=239580->237492
```

**Backgrounding**, which is `ReactHost::setApplicationActive(false)`, is the free one: the
app is not drawing, the compositor has given the screen away, and it is also the moment
webOS is most likely to want the memory. It runs after `appStateDidChange` is emitted, so
the sweep sees whatever the app's own listeners dropped. `rn-host --background <ms>`
synthesises the transition, because an offscreen desktop window is never deactivated by
anything and a behaviour only reachable on hardware is a behaviour that ships untested.

**Memory pressure**, and the two services that might report it.

### Asking the documented service first

webOS OSE documents `luna://com.webos.service.memorymanager/getMemoryStatus` - subscribable,
ACG `memorymanager.query`, and it answers everything the signal below cannot: the CURRENT
level, `system.available` and `system.total`, and `threshold.low`/`threshold.critical`.
`ReactHost::probeMemoryStatus` asks for it before the runtime is built, and falls back.

**It is not on a television.** Settled by enumeration rather than by probing method names:

```
$ ls-monitor -i com.webos.service.memorymanager
Service 'com.webos.service.memorymanager' is not registered at hub

$ ls-monitor -i com.webos.memorymanager
  "/":
      "sendLowMemPopupTest": {"provides":["system","private","all","applications.internal"]}
      "getCurrentMemState":  {"provides":["private","all"]}
      "getCustomThreshold":  {"provides":["system","private","all","applications.internal"]}
      "getUnitList":         {"provides":["private","all"]}
      "getCloseAppId":       {"provides":["system","private","all","applications.internal"]}
      "memchuteReady":       {"provides":["system","private","all","applications.internal"]}
      "setRequiredMemory":   {"provides":["private","all"]}
  "/com/webos/memory":
```

So on a uh6100 the OSE service does not exist at all, and starfish's bus name carries seven
methods and the empty-looking category `/com/webos/memory`, which is the signal's.

**Units are megabytes**, and that is settled by source rather than by magnitude:
`webosose/com.webos.service.memorymanager` reads `/proc/meminfo` raw and divides by 1024
where it reports (`MemoryManager.cpp:189` and `:194`), and the thresholds are compared
against that same figure. OSE compiles the thresholds in at low 350/380 MB and critical
200/230 MB (`SettingManager.cpp:44`) - there is no config file for them.

**`threshold.low.enter` is what makes this worth preferring, and `system.available` is not.**
On OSE `system.available` *is* `MemAvailable` divided by 1024 - the same number `/proc` gives,
truncated - so preferring it buys nothing by itself. What it buys is the boundary: the
ceiling is now also held below `available - low.enter`, the distance to the point where the
platform starts choosing what to kill, instead of resting on "half of free, because half
feels safe". With a synthetic OSE reply of 400 MB available and `low.enter` 350, the half
rule would give 200 MB and the cap gives **50 MB**; the smaller wins.

**And one figure is deliberately read for nothing.** `getCurrentMemState`, the starfish
method, reports `usable` - which is the optimistic accounting #73 was filed about. Measured
on a uh6100 in the same second `/proc` read `MemFree: 110436 kB`:

```
{"usable":467,"prevLevel:":"normal","returnValue":true,"currentLevel":"normal"}
```

467 MB against 108 MB free, a factor of four; sizing a heap from it would hand a 233 MB
ceiling to a set that has 108 MB. It is logged and dropped. (The key really is spelled
`prevLevel:`, with the colon inside the name, which is why nothing reads it.)

**Neither call reaches a third-party app's hands on webOS 3**, and the log says so:

```
[heap] getMemoryStatus refused: Service does not exist: com.webos.service.memorymanager.
[heap] getCurrentMemState refused: Unknown method "getCurrentMemState" for category "/"
[heap] no memory manager answered; sizing from /proc/meminfo and watching the threshold signal
```

The second one is a PERMISSION outcome, not a routing failure, and `ls-monitor` shows why:
the call is delivered - `TX o.w.rn.example.8 > c.webos.memorymanager//getCurrentMemState {}`
followed by the service's `RX` - and refused by the service's own luna-service2. Introspection
above lists that method as `{"provides":["private","all"]}` while `registerNativeApp`, which
this app *can* call, is `{"provides":["private","applications","public","all",...]}`. The app
is in `applications`, not in `private`. On this hub generation a method outside a client's
groups is reported as "Unknown method", so the shape of a denial and the shape of an absence
are the same - which is why the fallback is triggered by `returnValue:false` rather than by
matching text, and why the text is logged instead of parsed.

Two bus round trips, both answered in single-digit milliseconds because the hub answers an
absent service immediately. It is a blocking call, and that is the decision: the ceiling is
computed inside `makeJSRuntime()` one line into `ReactHost`'s constructor and cannot be
revised once `GCConfig` is built, so the choice was between blocking for an answer and not
having one - not between blocking and getting it later. `registerWithLifeCycle` already
spends up to 2000 ms in `callSync` a few lines further down; this asks for 500 at most.

### The signal, which is what actually fires

Read out of the firmware rather than out of documentation because there is none. There is no
`memorymanager` binary on a television:
`/usr/sbin/sam` registers the extra bus name `com.webos.memorymanager` (its role file's
`allowedNames`) and emits an LS2 **signal**, not a subscribable method:

```
luna://com.webos.memorymanager/com/webos/memory/thresholdChanged
{"previous":"normal","current":"low","foregroundAppId":"...","remainCount":3}
```

The five level strings - `normal`, `medium`, `low`, `critical`, `reboot` - are a table in
`sam`'s `.rodata`. Present and identical in webOS 1 (Rockhopper 1.4.0), webOS 2 (2.2.3) and
webOS 3 (3.4.3) firmware; **webOS 4 and later are unverified**, and the failure mode there is
a subscription that never fires, which costs nothing. The same category/method pair appears
in the set's own `libcbe.so` and `libWebAppMgr.so`, which is what LG's browser drives
Chromium's `MemoryPressureListener` from - and that client's source is public
(`webosose/chromium53`, `base/memory/memory_pressure_monitor_webos.cc`), which is where
"treat `low` and `critical` as critical, `medium` as moderate" comes from rather than from a
guess. This port collects on `low` and `critical` only: at `medium` the manager is only
thinking about it, and collecting there means paying frames continuously on a set that lives
near its limit anyway.

Two details decide whether it works at all:

* **A signal is subscribed to through the bus, not the service** - `addmatch` on
  `com.palm.bus`, with the category and method in the payload. The memory manager's own
  methods (`getCloseAppId`, `listKillCandidate`, `getCustomThreshold`) are in the hub's
  `private` API group and an app cannot call them; the signal is the only reachable surface.
* **SAM sends it down `LSPalmServiceGetPrivateConnection`.** webOS 3 runs one unified
  `ls-hubd` and the public/private split is a compatibility group, so a public-bus
  subscription receives it; **webOS 1 and 2 run two separate hubs with separate signal maps**
  and only the private one carries it. Hence `LunaService::subscribe`'s new `publicBus`
  argument, and hence subscribing on *both* - neither hub charges for a subscription that
  never fires, and where both deliver, the level check makes the second a no-op. Permission
  is not the obstacle it looks like: the public hub grants `*` the group
  `signals.all.subscribe`, and the older private hubs have no subscribe check at all.

That spelling is now corroborated twice over, which it was not when it was written - it was
one binary's strings, read twice. `ls-monitor -i` lists the CATEGORY `/com/webos/memory` on
the running hub, and `webosose/com.webos.service.memorymanager`'s `SUPPORT_LEGACY_API` block
emits exactly `luna://com.webos.memorymanager/com/webos/memory/thresholdChanged` with the
same four fields (`LunaConnector.cpp:300-353`) from an independent implementation. OSE's
MODERN signal is a different thing and is deliberately not subscribed to: `levelChanged`, on
service `com.webos.service.memorymanager` under category `/com/webos/service/memorymanager` -
neither the service nor the category matches, so it is not a spelling variant. Where that
service exists, `getMemoryStatus` carries level changes already.

**The subscription installing is now observed rather than inferred.** `ls-monitor` during a
launch, on a uh6100:

```
387077.877 TX  o.w.rn.example.8  >  c.webos.memorymanager//getCurrentMemState {}
387077.877 RX  c.webos.memorymanager.8  >  o.w.rn.example//getCurrentMemState {}
387077.908 RX  c.palm.hub.12  <  o.w.rn.example {"returnValue":true}
387077.908 RX  c.palm.hub.13  <  o.w.rn.example {"returnValue":true}
```

Two replies from the hub itself, serials 12 and 13 - one `addmatch` per bus, both accepted.
The `addmatch` requests themselves do not appear because a call to the hub is not proxied
through the monitor, but its answers are.

It is edge-triggered, and starfish publishes no readable "current level" a third-party app
may ask for, so a subscriber that starts during pressure hears nothing until the next
transition. Where `getMemoryStatus` answers, that gap is closed - the probe seeds the level
before the first frame - and on webOS 3 it remains open, because the one method that would
close it is in an API group the app is not in.

The luna half is stubbed out on a desktop, so two environment-only hooks make the branches
that only a television could take runnable anyway:

```
RN_WEBOS_MEMORY_STATUS='{"returnValue":true,"system":{"level":"low","total":1076,
                         "available":300},"threshold":{"low":{"enter":350,"exit":380}}}'
RN_WEBOS_MEMORY_LEVEL='critical@2000'
```

The first stands in for the reply to `getMemoryStatus` - the parse, the unit check, the seed
and the ceiling arithmetic all run - and the second pushes one level through
`ReactHost::onMemoryLevel`, which is the same funnel the signal and the subscription both
reach. Both print `SYNTHETIC` in the log, so a run configured this way cannot be mistaken for
a measurement. That is how a startup level of `low` followed by a transition to `critical`
was seen to collect:

```
[heap] SYNTHETIC getMemoryStatus from RN_WEBOS_MEMORY_STATUS
[heap] getMemoryStatus: level=low availableMb=300 totalMb=1076 lowEnterMb=350
[heap] config maxMb=16 initMb=4 ... availableKb=307200 from=memorymanager lowKb=358400
[heap] pressure low -> critical (synthetic)
[heap] collect cause=pressure collectMs=3.77 allocatedBytes=2824752->1220800
```

Real pressure on a real set is still unverified, and cannot be induced safely.

## Not yet answered

## luna-service, through libhelpers

Every webOS API is a luna call, so this is the module that makes the port a webOS platform
rather than a renderer that happens to run on a television:

```js
const info = await NativeModules.LunaService.call(
    'luna://com.webos.service.tv.systemproperty/getSystemInfo',
    {keys: ['modelName', 'firmwareVersion']});
// {"modelName": "65UP7560AUD", "firmwareVersion": "03.53.25", "sdkVersion": "6.5.2", ...}
```

**Reached through `libhelpers`, not libluna-service2.** The NDK ships both a header and a
library for it - `webos-helpers/libhelpers.h` - and the whole API is three functions:

```c
int HLunaServiceCall(const char *uri, const char *payload, HContext *context);
int HUnregisterServiceCallback(HContext *context);
const char *HLunaServiceMessage(LSMessage *msg);
```

The first attempt went at libluna-service2 directly, and worked, but the cost was hidden:
no header in the NDK means hand-declaring `LSError`'s layout from memory, registering a
service handle, and running a GMainLoop of one's own to carry replies. A wrong guess about
a struct's layout is silent memory corruption, not a link error - and none of it was
necessary. libhelpers does the registration and the loop behind those three functions.

The lesson generalises: prefer the highest-level thing the NDK has a header for. The stub
technique in `qt5/` exists for libraries the NDK does *not* ship - and every use of it is a
place where a mistake is only caught at runtime.

LG also exposes luna to QML as a `Service` type (`/usr/lib/qml/WebOSServices`), which is
the natural route for a QML app and the wrong one here: it needs a QML engine, and this
port deliberately has none.

Replies arrive on libhelpers' own thread and are posted to the main thread before any
JavaScript sees them. `multiple = 0`, so a call gets one reply; subscriptions need a
lifetime and a cancel, and can be added when something needs one.

**Native modules beyond the C++ defaults.** `DefaultTurboModules` answers for performance,
feature flags, microtasks and DOM; `ExceptionsManager` and the key channel are ours.
What a real app still reaches for and does not find: `Clipboard`, `Share`, `PermissionsAndroid`'s equivalent, and background tasks.

**Text as a texture costs memory.** One RGBA image per paragraph, the size of the item. Fine
for a menu, wrong for a list of a thousand rows - the fix is glyph nodes, which means
private headers and a floor at whichever Qt is being built against.

**Everything below webOS 6.** Only the 65UP7560 has run any of this. The Qt stubs are
generated from webOS 6.4's dump, so that is the floor the linker enforces; whether it runs
there is untested.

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

# Catching a regression automatically

Nearly everything that has gone wrong in this port went wrong SILENTLY. The bundle built,
the app started, the screen rendered, and a feature was simply dead: a text input that could
not be focused, a list whose scrollToIndex did nothing, a hook that threw inside its own
effect, a newline that vanished, an ellipsis drawn in black on black. Not one of them would
have been caught by asking whether the app runs, which is what every check here did.

Four nets exist now, in increasing order of how much they cost to write.

**The firmware symbol check** answers "will this binary start on the televisions it claims?"
and it is free - no test to write, no example to maintain. It has caught four things that
compiled and linked perfectly: `QJsonValue::toString`, `QString::toUpper_helper`,
`QTimer::singleShotImpl` and `QtPrivate::DeprecatedRefClassBehavior::warn`. Two of those
linked in BOTH builds and only this said no. See `cmake/check-firmware.cmake`, and note that
it had to be MADE able to fail: webosbrew-ipk-verify always exits 0.

**The unhandled-command counter** answers "did anything ask the native side for something
nobody implemented?" It is also free. A command with no handler is a feature doing nothing
in silence, and `scrollTo`, `requestTVFocus`, `setDestinations` and `seek` were each exactly
that. `rn-host --smoke` now refuses a run that saw one.

**The prop audit** (`RN_WEBOS_PROPS=1`) answers "did the app set a prop nothing reads?" It is
nearly free, but it only sees what it is told to look at - it audited `textAttributes` as one
line reading Handled and was therefore blind to twenty-five fields, three of which were the
bug it should have found.

**The behavioural suite** (`examples/conformance/behaviour`) is the only one that costs
real effort, and it is the only one that can say a feature WORKS. Each assertion stands for
a regression that actually happened rather than for coverage. Its failures are
`console.error`, which `--smoke` already treats as a failed run, so it needs no runner and
no reporting protocol.

A test is worth what its failure proves, so each of these was verified in both directions -
the suite by reintroducing a JavaScript regression and a C++ one and confirming each turns
the run red, the symbol check by putting back the call that killed the app on every set.

WHAT NONE OF THEM COVER: anything that needs a television. Playback, the hardware plane,
the on-screen keyboard, and every firmware-specific answer - `naturalSize` among them - are
still checked by hand on a set.

# Where the open work lives

Open questions are tracked in the GitHub Project at
https://github.com/orgs/webosbrew/projects/2, one issue apiece, each carrying the reasoning
that used to sit at the bottom of this file. A to-do list kept in the repository goes stale
the moment something is implemented and nobody thinks to edit it, which is exactly what had
happened to three of the items that used to sit down here - `TVFocusGuideView`, the
`nextFocus*` overrides and `scrollAnimationEnabled` were all working by the time the list was
read again. What
stays here is the durable half: what was decided, what was measured, and why the code looks
the way it does.
