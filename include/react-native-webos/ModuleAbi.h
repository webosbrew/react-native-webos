/*
 * The contract between this runtime and a native module shipped as a .so.
 *
 * A module is a shared object staged at <appdir>/lib/modules/, dlopened once before the
 * bundle is evaluated, and never unloaded. It hands the runtime TurboModules built against
 * React Native's own headers - the same jsi::Runtime, TurboModule and CallInvoker the
 * runtime's own modules use - so a module author writes what they would write on any other
 * platform, and codegen's NativeFooCxxSpec works unchanged.
 *
 * That convenience is bought with a hard constraint, and this header exists to make the
 * constraint checkable rather than discoverable: passing C++ types across a .so boundary
 * requires both sides to have been built the same way. Not merely the same React Native
 * version - the same compiler, standard library, language dialect, RTTI and exception
 * policy. TurboModule embeds std::string, std::shared_ptr and unordered_map; two builds
 * that disagree on any of those read each other's memory wrongly, and disagreeing inline
 * hash implementations can make insertion and lookup disagree even when every layout
 * matches and every symbol resolves.
 *
 * So: this is a VERSION-LOCKED SDK, not a stable ABI. A module is built against one
 * runtime and runs against that runtime. The tag below does not make mismatch impossible -
 * nothing can, since it cannot prove every translation unit obeyed the flags it claims -
 * it makes the SUPPORTED cases explicit and everything else a refusal with both sides
 * named.
 *
 * THIS HEADER IS THE PUBLIC SURFACE. It is staged into the runtime as
 * <runtime>/include/react-native-webos/ModuleAbi.h (cmake/Runtime.cmake) and shipped in
 * the npm package, so a module author compiles against an installed package rather than a
 * checkout. It therefore includes nothing of this port's - <stdint.h> plus two forward
 * declarations of React Native's own classes, which the author already has.
 *
 * WHERE THE CHECK HAPPENS, and why there are two of them:
 *
 *   1. From the SIDECAR .json beside the .so, read BEFORE dlopen. This is the check that
 *      can actually refuse: dlopen runs the module's static constructors before it
 *      returns, so by the time rn_module_abi() can be called, incompatible code has
 *      already executed - a symbol exported for the runtime to read is too late to promise
 *      a clean refusal. platform/ModuleLoader.cpp reads it first and skips the .so
 *      entirely when it disagrees. The same file is what a packaging step should compare
 *      on the developer's machine, where the terminal is not /dev/null; nothing does that
 *      yet.
 *
 *   2. At LOAD time, through rn_module_abi() below. A second line of defence for the
 *      sidecar that lied - the module swapped after packaging, the .json copied from
 *      another build. It cannot be relied on for safety, see above, but it costs one dlsym
 *      and turns a class of crash into a PmLog line, the way app/abiguard.cpp already does
 *      for the qreal fork.
 *
 * THE SIDECAR IS THIS STRUCT, FIELD FOR FIELD. foo.so is described by foo.json, a flat
 * object whose keys are the member names below - revision, abiFlags, qrealWidth,
 * reactNative, target, cxxStd, minGlibcxx, minCxxabi, minGlibc, compiler, stdlib - plus
 * "name", which the .so cannot carry because a name is a property of the file rather than
 * of the ABI. `magic`, `structSize` and `reserved` are absent: they guard a struct being
 * read out of memory, and JSON has no such hazard. One vocabulary for both halves of the
 * check, so a refusal reads the same whichever half produced it.
 *
 * ON qreal: a module that calls ANY Qt API taking or returning qreal must ship twice, once
 * per ABI, because qreal is part of the mangled name and the two spellings never coexist -
 * Qt 5.0.0 sets export the float ones, Qt 5.2.1 and later the double ones. Such a module
 * declares its half in qrealWidth and ships one file per ABI, and the loader skips the one
 * that does not match the runtime, exactly as app/compat.cpp picks its own. A module that
 * touches no Qt - luna, sockets, files, JSI alone, which is most of them - has no qreal
 * anywhere in its signatures, says RN_QREAL_ANY, and ships one file for all fourteen
 * firmwares.
 */
#pragma once

#include <stdint.h>

#include <memory>
#include <string>

namespace facebook::react {
class CallInvoker;
class TurboModule;
}  // namespace facebook::react

extern "C" {

// Bumped when anything in this header changes shape. Checked first and on its own, so a
// module built against a different revision of the CONTRACT is refused before any field
// below is interpreted - the struct's layout is only meaningful once both sides agree on
// which revision they are speaking.
#define RN_MODULE_ABI_REVISION 1

// 'RNM\0' - guards against a .so that exports the symbol by coincidence, and against
// reading a struct that a different tool wrote.
#define RN_MODULE_ABI_MAGIC 0x524E4D00U

// The qreal halves, matching what app/compat.cpp probes for at startup.
#define RN_QREAL_DOUBLE 8
#define RN_QREAL_FLOAT 4
// A module touching no Qt API is indifferent and loads against either half.
#define RN_QREAL_ANY 0

/*
 * THREE CLASSES OF FIELD, and the difference is the whole design.
 *
 * MUST MATCH EXACTLY. Ordering is meaningless for these - "newer" is not "compatible".
 * React Native offers no ABI guarantee between any two versions; a target's float ABI is
 * not a version at all; and RTTI, exceptions, the libstdc++ dual ABI and debug containers
 * each change layout or type identity outright.
 *
 * FLOOR, compared with >=. These are genuinely ordered because the things they name
 * promise backward compatibility: libstdc++ keeps every old symbol version when it adds a
 * new one, so a module needing GLIBCXX_3.4.20 runs against the 3.4.33 we ship. Note the
 * two floors are checked against DIFFERENT things - GLIBCXX and CXXABI against the
 * libstdc++ this runtime ships in lib/ (ours, and we control it), GLIBC against the oldest
 * television we claim to support (theirs, and we do not).
 *
 * DIAGNOSTIC ONLY, never compared. Which compiler built a module is a correlate of ABI,
 * not a determinant: GCC and Clang both implement the Itanium C++ ABI for this target, and
 * refusing "GNU 14.2.1" against "GNU 14.2.0" would reject a module that is bit-for-bit
 * compatible. What actually differs between toolchains is already covered above, by things
 * that are checkable rather than merely correlated. These fields exist so a refusal can
 * name both sides in a way a human can act on.
 *
 * Fixed-width, fixed arrays, no pointers into the module's heap: this struct is read by the
 * runtime, by the packager, and by whatever someone writes next, so it has to survive all
 * three reading it with different toolchains, and be writable to the sidecar as-is.
 */
typedef struct RNModuleAbi {
    // --- must match exactly -------------------------------------------------
    uint32_t magic;         // RN_MODULE_ABI_MAGIC
    uint32_t revision;      // RN_MODULE_ABI_REVISION
    uint32_t abiFlags;      // RN_ABI_* - each one changes layout or type identity
    uint32_t qrealWidth;    // RN_QREAL_*; ANY matches either half
    char reactNative[32];   // "react-native-tvos 0.86.2-0" - the PACKAGE and the version,
                            // because react-native-tvos and react-native are not the same
                            // ABI at the same version number: the fork adds nextFocusUp,
                            // trapFocus* and the rest to ViewProps, so a module built
                            // against stock 0.86.2 lays out a ViewProps differently. See
                            // cmake/flags.cmake, which refuses to configure without them.
    char target[64];        // "arm-linux softfp" - architecture and float ABI, which is
                            // what actually decides how arguments are passed. Not the
                            // vendor triple: a module cross-compiled for arm-linux-gnueabi
                            // softfp against these headers is compatible, and demanding
                            // the word "webos" in it would reject it for a spelling.

    // --- floor, compared with >= --------------------------------------------
    uint32_t cxxStd;        // __cplusplus the module was built with; must be at least
                            // what React Native's own headers require
    char minGlibcxx[16];    // "3.4.20" - against the libstdc++ WE ship (3.4.33 today)
    char minCxxabi[16];     // "1.3.8"  - likewise (1.3.15 today)
    char minGlibc[16];      // "2.12"   - against the glibc the process is ACTUALLY running
                            // on, asked at load time. Not a constant naming the oldest set
                            // we support: that would refuse on a desktop a module that a
                            // desktop can run, and would still be wrong on the day
                            // somebody installs on a set older than the constant.
                            // Empty means UNSTATED and is not compared - see the defaults
                            // below for why an unstated floor is the honest default.

    // --- diagnostic only, never compared ------------------------------------
    char compiler[64];      // "GNU 14.2.0", "Clang 18.1.8"
    char stdlib[64];        // "libstdc++ 20240801"

    uint32_t structSize;    // sizeof(RNModuleAbi), so a later revision can grow
    uint32_t reserved[8];   // zeroed; structSize says whether they are really here
} RNModuleAbi;

// Each of these changes layout, type identity or unwinding, so each is part of the
// exact-match set rather than advisory.
#define RN_ABI_RTTI 0x1u              // -frtti; mixing breaks dynamic_cast and catch-by-type
#define RN_ABI_EXCEPTIONS 0x2u        // -fexceptions
#define RN_ABI_CXX11_STRING 0x4u      // _GLIBCXX_USE_CXX11_ABI=1
#define RN_ABI_DEBUG_CONTAINERS 0x8u  // _GLIBCXX_DEBUG changes container representation.
                                      // _GLIBCXX_ASSERTIONS is NOT this: it only adds
                                      // checks, and is allowed to differ.

/*
 * FILLING THE TAG IN, which a module author must not have to do by hand.
 *
 * Every exact-match field above is something the compiler already knows about the
 * translation unit being compiled, so it is read out of predefined macros rather than
 * written down - a hand-written `abiFlags` is a claim about the build, and the whole point
 * of the exact-match set is that these are facts about it. The two the compiler does NOT
 * know are the React Native package and the floors; the first comes from the build system
 * and the second only from the finished object, so each has its own note below.
 *
 * RN_MODULE_ABI_REACT_NATIVE is defined by cmake/NativeModule.cmake for everything this
 * repository compiles, read out of the installed node_modules/react-native. A module built
 * outside this tree gets the literal below, and that same file refuses to configure if the
 * two ever disagree - so the fallback here cannot go stale unnoticed.
 */
#ifndef RN_MODULE_ABI_REACT_NATIVE
#define RN_MODULE_ABI_REACT_NATIVE "react-native-tvos 0.86.2-0"
#endif

// The architecture and the float ABI, which together decide how arguments are passed.
// softfp is the openlgtv NDK's, and it is neither of the two macros ARM defines: hard float
// sets __ARM_PCS_VFP, pure soft float sets __SOFTFP__, and softfp sets neither - it passes
// in core registers like soft and computes in VFP like hard. So the absence of both IS the
// answer rather than an unknown.
#if defined(__aarch64__)
#define RN_MODULE_ABI_ARCH "aarch64-linux"
#elif defined(__arm__)
#define RN_MODULE_ABI_ARCH "arm-linux"
#elif defined(__x86_64__)
#define RN_MODULE_ABI_ARCH "x86_64-linux"
#elif defined(__i386__)
#define RN_MODULE_ABI_ARCH "i386-linux"
#else
#define RN_MODULE_ABI_ARCH "unknown"
#endif
#if defined(__ARM_PCS_VFP)
#define RN_MODULE_ABI_FLOAT "hard"
#elif defined(__SOFTFP__)
#define RN_MODULE_ABI_FLOAT "soft"
#elif defined(__arm__)
#define RN_MODULE_ABI_FLOAT "softfp"
#else
// Everything that is not ARM has one calling convention for floats and no word for it.
#define RN_MODULE_ABI_FLOAT "native"
#endif
#ifndef RN_MODULE_ABI_TARGET
#define RN_MODULE_ABI_TARGET RN_MODULE_ABI_ARCH " " RN_MODULE_ABI_FLOAT
#endif

#define RN_MODULE_ABI_STRINGIFY_(x) #x
#define RN_MODULE_ABI_STRINGIFY(x) RN_MODULE_ABI_STRINGIFY_(x)

#if defined(__clang__)
// Not __clang_version__, which carries the vendor's branch and git hash and would fill the
// field with a string nobody can compare by eye.
#define RN_MODULE_ABI_COMPILER                                                \
    "Clang " RN_MODULE_ABI_STRINGIFY(__clang_major__) "." RN_MODULE_ABI_STRINGIFY( \
            __clang_minor__) "." RN_MODULE_ABI_STRINGIFY(__clang_patchlevel__)
#elif defined(__GNUC__)
#define RN_MODULE_ABI_COMPILER "GNU " __VERSION__
#else
#define RN_MODULE_ABI_COMPILER "unknown"
#endif

// libstdc++ has no version number an application can print - _GLIBCXX_RELEASE is the GCC
// major and __GLIBCXX__ is the release DATE, which is the finer of the two and the one
// that distinguishes two builds of the same major.
#if defined(_GLIBCXX_RELEASE)
#define RN_MODULE_ABI_STDLIB "libstdc++ " RN_MODULE_ABI_STRINGIFY(__GLIBCXX__)
#elif defined(_LIBCPP_VERSION)
#define RN_MODULE_ABI_STDLIB "libc++ " RN_MODULE_ABI_STRINGIFY(_LIBCPP_VERSION)
#else
#define RN_MODULE_ABI_STDLIB "unknown"
#endif

// The floors, and why they default to saying nothing.
//
// A translation unit cannot know which symbol versions the symbols IT CALLS were tagged
// with: that is a property of the LINKED OBJECT - `readelf -V foo.so` reads it off the
// version-requirement table - and it is not decided until the link, long after this header
// has been preprocessed. So a value baked in here would be a guess dressed as a fact, and a
// guess that is too high refuses a module that would have run.
//
// Empty therefore means UNSTATED, and the loader compares nothing it was not told. What
// fills these in properly is whatever writes the sidecar, which has the finished .so in
// hand and can simply read the answer out of it - cmake/NativeModule.cmake does exactly
// that, so a module built with the helper states floors that are measured rather than
// claimed.
#ifndef RN_MODULE_ABI_MIN_GLIBCXX
#define RN_MODULE_ABI_MIN_GLIBCXX ""
#endif
#ifndef RN_MODULE_ABI_MIN_CXXABI
#define RN_MODULE_ABI_MIN_CXXABI ""
#endif
#ifndef RN_MODULE_ABI_MIN_GLIBC
#define RN_MODULE_ABI_MIN_GLIBC ""
#endif

// The qreal half this object was compiled for. A module that never names a Qt type leaves
// it alone and loads against either; one that does defines it to RN_QREAL_DOUBLE or
// RN_QREAL_FLOAT before including this header - or, inside this tree, lets the Qt layer's
// own `sizeof(qreal)` say so.
#ifndef RN_MODULE_ABI_QREAL
#define RN_MODULE_ABI_QREAL RN_QREAL_ANY
#endif

// Each of the four exact-match build switches, as an integer this header owns rather than
// as the compiler's own macro. An undefined macro is 0 inside a preprocessor `#if` and a
// syntax error anywhere else, so the test has to happen up here; and #defining
// __cpp_rtti or _GLIBCXX_USE_CXX11_ABI to paper over the absence would be reserving a name
// the standard library reads for itself.
#if defined(__cpp_rtti) || defined(__GXX_RTTI)
#define RN_MODULE_ABI_HAS_RTTI 1
#else
#define RN_MODULE_ABI_HAS_RTTI 0
#endif
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
#define RN_MODULE_ABI_HAS_EXCEPTIONS 1
#else
#define RN_MODULE_ABI_HAS_EXCEPTIONS 0
#endif
// Absent under libc++, where the question does not arise; 0 there is the honest answer,
// and the compiler and stdlib fields say which world the module came from.
#if defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI
#define RN_MODULE_ABI_HAS_CXX11_STRING 1
#else
#define RN_MODULE_ABI_HAS_CXX11_STRING 0
#endif
#ifdef _GLIBCXX_DEBUG
#define RN_MODULE_ABI_HAS_DEBUG_CONTAINERS 1
#else
#define RN_MODULE_ABI_HAS_DEBUG_CONTAINERS 0
#endif

#define RN_MODULE_ABI_FLAGS                                                          \
    ((uint32_t)((RN_MODULE_ABI_HAS_RTTI ? RN_ABI_RTTI : 0u) |                        \
                (RN_MODULE_ABI_HAS_EXCEPTIONS ? RN_ABI_EXCEPTIONS : 0u) |            \
                (RN_MODULE_ABI_HAS_CXX11_STRING ? RN_ABI_CXX11_STRING : 0u) |        \
                (RN_MODULE_ABI_HAS_DEBUG_CONTAINERS ? RN_ABI_DEBUG_CONTAINERS : 0u)))

/*
 * The whole tag, as one initialiser. A module's implementation is then:
 *
 *     static const RNModuleAbi kAbi = RN_MODULE_ABI_INIT;
 *     extern "C" const RNModuleAbi *rn_module_abi(void) { return &kAbi; }
 *
 * Designated initialisers, so the order of the members is this header's business and not
 * the module's, and so that a revision that adds a field zero-fills it in every module
 * that has not been rebuilt. The char arrays are copied by the compiler from string
 * literals and truncate silently if one is ever made too long, which is why every field is
 * generously sized.
 */
#define RN_MODULE_ABI_INIT                            \
    {                                                 \
        .magic = RN_MODULE_ABI_MAGIC,                 \
        .revision = RN_MODULE_ABI_REVISION,           \
        .abiFlags = RN_MODULE_ABI_FLAGS,              \
        .qrealWidth = (uint32_t)RN_MODULE_ABI_QREAL,  \
        .reactNative = RN_MODULE_ABI_REACT_NATIVE,    \
        .target = RN_MODULE_ABI_TARGET,               \
        .cxxStd = (uint32_t)(__cplusplus),            \
        .minGlibcxx = RN_MODULE_ABI_MIN_GLIBCXX,      \
        .minCxxabi = RN_MODULE_ABI_MIN_CXXABI,        \
        .minGlibc = RN_MODULE_ABI_MIN_GLIBC,          \
        .compiler = RN_MODULE_ABI_COMPILER,           \
        .stdlib = RN_MODULE_ABI_STDLIB,               \
        .structSize = (uint32_t)sizeof(RNModuleAbi),  \
        .reserved = {0},                              \
    }

// The only two symbols a module must export, both extern "C" so dlsym has a name it can
// spell.
//
// Returns a pointer to storage with static duration in the module. Called before anything
// else and before any C++ type crosses; safe to call on a module that will be rejected,
// which is the point of it being POD.
const RNModuleAbi *rn_module_abi(void);

// Called once, after the tag is accepted, on the thread that owns the runtime. Everything
// the module registers is owned by the runtime from here on.
struct RNRegistrar;
void rn_module_register(struct RNRegistrar *reg);

/*
 * What the module is given.
 *
 * Function pointers rather than an abstract class with virtuals: the tag has already
 * established that both sides agree on C++ layout, but a vtable is the one thing that
 * would break silently and unfixably if that assumption ever slipped, and there is no cost
 * to not relying on it.
 *
 * LIFETIME, which is the part that bites. The runtime holds every registered module for
 * exactly as long as the jsi::Runtime lives, and releases them before it - see the map at
 * the end of ReactHost (declared last, so destroyed first). A module must not outlive that
 * and must not keep a jsi reference past its own destructor: JSI permits destruction on
 * any thread but forbids concurrent runtime access, and a HostFunction's captures may be
 * destroyed during GC on a thread that is not the one JavaScript runs on. If a module owns
 * a thread, a subscription or a queue, stop it in the destructor - platform/NetInfo.cpp is
 * the worked example, and the commit that added it (c153bb3) is what happens when a module
 * is collected earlier than its author assumed.
 *
 * The library itself is NEVER dlclose'd, even after every module it registered is gone.
 * Unloading would invalidate vtables, HostFunction bodies and shared_ptr control blocks
 * that JSI may still call during collection.
 */
struct RNRegistrar {
    void *context;

    // Hands the runtime a module. `name` is what TurboModuleRegistry.get() looks up from
    // JavaScript. Returns whether it was taken: a name the runtime already serves, or that
    // another module has already claimed, is REFUSED and logged rather than replacing the
    // incumbent - a module cannot shadow NetInfo by claiming to be it.
    bool (*addModule)(void *context, const char *name,
                      std::shared_ptr<facebook::react::TurboModule> module);

    // The invoker to hand a TurboModule's constructor. It holds a WEAK reference to the
    // scheduler: keeping it alive does not keep the runtime alive, and a call scheduled
    // after teardown is dropped rather than crashing.
    std::shared_ptr<facebook::react::CallInvoker> (*callInvoker)(void *context);

    // Where the app's files are, since a module cannot assume the working directory.
    const char *(*appDir)(void *context);

    // Optional: called when the runtime is going away, before the modules are released.
    // For stopping producers - a thread, a luna subscription, a timer - while the runtime
    // is still valid enough to be told about it. Separate from the module destructor
    // because "the runtime is ending" and "this object is being freed" are not the same
    // moment and a module that conflates them races.
    void (*onRuntimeTeardown)(void *context, void (*fn)(void *user), void *user);
};

}  // extern "C"
