#include "JSRuntimeFactory.h"

#include <glog/logging.h>
#include <hermes/hermes.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace facebook::react::webos {

namespace {

// One field out of /proc/meminfo, in kB, or -1 when this kernel does not offer it.
//
// Deliberately a plain FILE* loop rather than anything Qt: this runs while the JavaScript
// runtime is being built, in a translation unit that must stay compilable in both halves of
// a compat build, and /proc/meminfo is four hundred bytes of "Name: 12345 kB".
long meminfoKb(const char *path, const char *field) {
    std::FILE *const meminfo = std::fopen(path, "r");
    if (meminfo == nullptr) {
        return -1;
    }
    const size_t length = std::strlen(field);
    char line[256];
    long value = -1;
    while (std::fgets(line, sizeof(line), meminfo) != nullptr) {
        if (std::strncmp(line, field, length) == 0 && line[length] == ':') {
            value = std::strtol(line + length + 1, nullptr, 10);
            break;
        }
    }
    std::fclose(meminfo);
    return value;
}

// Where the memory figures come from. /proc/meminfo everywhere that matters.
//
// RN_WEBOS_GC_MEMINFO points this at another file instead, which is how the adaptive rule
// is exercised against a television's numbers from a desktop that has thirty times as much
// memory - `printf 'MemTotal: 1101696 kB\nMemFree: 120580 kB\n' > /tmp/uh6100.meminfo`.
// It is a TEST HOOK and it is not hidden: the startup line below prints the path it read,
// so a run configured from a fake file says so in its own log rather than quietly reporting
// a ceiling nobody can reproduce. Environment only - there is deliberately no launch
// parameter for it, so nothing on a television can be pointed at a made-up file by whoever
// can type an `ares-launch -p`.
const char *meminfoPath() {
    const char *const requested = std::getenv("RN_WEBOS_GC_MEMINFO");
    if (requested != nullptr && *requested != '\0') {
        return requested;
    }
    return "/proc/meminfo";
}

// A megabyte figure from the environment, or `fallback` when unset or unparseable.
uint32_t megabytesFromEnv(const char *variable, uint32_t fallback, std::string &overrides) {
    const char *const requested = std::getenv(variable);
    if (requested == nullptr || *requested == '\0') {
        return fallback;
    }
    char *end = nullptr;
    const long parsed = std::strtol(requested, &end, 10);
    if (end == requested || parsed < 0) {
        return fallback;
    }
    // 4095 MB rather than 4096: gcheapsize_t is uint32_t, and 4096 << 20 is exactly the
    // overflow that kills React Native's own 3 GB request on a 32-bit target.
    const long clamped = std::min(parsed, 4095L);
    overrides += overrides.empty() ? "" : ",";
    overrides += variable + sizeof("RN_WEBOS_GC_") - 1;
    return static_cast<uint32_t>(clamped) << 20;
}

// What a memory manager on the bus reported, if ReactHost got an answer before it built
// the runtime. Plain globals rather than anything thread-safe: both the write and the read
// happen on the main thread during construction, in that order, and the flag below is what
// makes a violation of that order say so rather than pass.
PlatformMemory gPlatformMemory;
bool gConfigurationTaken = false;

}  // namespace

void seedPlatformMemory(const PlatformMemory &status) {
    if (gConfigurationTaken) {
        // The configuration is a cached static; there is nothing to update. Say so, because
        // the alternative is a run whose ceiling silently ignored the figure it printed.
        VLOG(1) << "[heap] platform memory arrived after the heap was configured; "
                   "ignored (availableMb="
                << status.availableMb << ")";
        return;
    }
    gPlatformMemory = status;
}

// THE DERIVATION, which is the part of this file worth reading.
//
// #73 was filed because the ceiling was a constant with a comment that reasoned from the
// wrong quantity - "a quarter of what a 1.3 GB television has" - and nobody noticed for
// months, because a number with a justification beside it looks settled. So: which figure,
// and why that one.
//
// WHICH FIGURE. Not MemTotal. Total is what the machine was sold with; a television is
// running a compositor, a media pipeline, the application manager and whatever the viewer
// last opened, and none of that memory is available to be grown into. On a uh6100 the two
// differ by an order of magnitude: MemTotal 1 101 696 kB against MemFree 120 580 kB with an
// app running.
//
// MemAvailable is the honest figure where it exists - it is the kernel's own estimate of
// what can be handed out to a new allocation without pushing the machine into swap or
// reclaim, which is precisely the question a heap ceiling asks. It arrived in Linux 3.14
// (commit 34e431b0ae39, 2014) and a webOS 3 television runs 3.10, so on the sets this port
// most cares about IT IS SIMPLY NOT THERE, and a rule that depends on it would silently
// take the fallback branch on exactly the hardware it was written for. Hence both paths,
// and hence the log line saying which one was taken.
//
// The fallback is MemFree ALONE, and the obvious alternative was tried and rejected. What
// `free` printed for the twenty years before MemAvailable existed was
// MemFree + Buffers + Cached, and that estimate OVERESTIMATES: not all page cache is
// reclaimable, and on a television a good deal of it is mapped firmware that will not be
// given back under any pressure short of the one that kills the app. Run against a uh6100's
// figures it produces a 151 MB ceiling on a set with 120 MB actually free - which is the
// same error #73 is about, in smaller type. The fallback branch is taken on old kernels,
// which here means old televisions, which are exactly the machines least able to survive an
// optimistic answer; so it is the branch that errs LOW. MemFree understates, deliberately,
// and the floor below is what stops it understating into an unusable heap.
//
// It is worth knowing which direction the other accounting on this platform errs, because
// the two figures will be compared: SAM logged {"free":495} MB at a moment when MemFree read
// 140 MB, because SAM counts cache and 614 MB of swap. A number from this log will always
// look pessimistic beside one from a system service. That is the intent.
//
// SWAP IS NOT COUNTED, on purpose. The uh6100 has 614 396 kB of it and VmSwap read 0 in
// every sample ever taken on that set - not one page was ever written there. Untested
// headroom is not headroom, and a television's memory manager is watching RSS and kills the
// group (memorymanager-conf.json's GroupKillTimeout) rather than waiting for the kernel to
// page anything out. Growing into swap on this platform means being killed slightly later.
//
// HALF OF IT, for the ceiling. The JavaScript heap is not the app's only claim on memory
// and is not even the largest: with an 8 MB heapSize this port's RSS measures 47-56 MB on a
// set, because the scene graph, the textures, Qt, glib and the bytecode are all in there
// too, and every one of them grows with the app rather than staying still. Half leaves the
// native side room of the same order, and leaves the rest of the machine what it had.
// A fraction rather than a subtraction because the two sets this must serve differ by more
// than any fixed reserve would survive.
//
// THE CAP is 256 MB - kMaxHeapSizeBytes, the number this port shipped before #73. A machine
// with memory to spare therefore gets bit-identical behaviour to the old constant, which is
// what makes this change safe to land without re-measuring every host result. It is also
// far more than anything has ever needed: the largest heapSize ever recorded in a real
// scenario on hardware was 25 MB, against a live set of 1.1 MB.
//
// THE FLOOR is 16 MB, four of Hades' 4 MB segments. A ceiling below what the collector
// needs in order to converge is not a small heap, it is an OOM abort - Hermes dies rather
// than degrading - and the floor is what stops a webOS 1 set that happens to be under
// pressure at launch from being handed a heap it cannot start React in. It bounds the
// adaptive rule from below in the same way the cap bounds it from above: an input this
// function does not trust cannot produce a configuration that cannot run.
//
// INIT is a eighth of the ceiling, bounded to Hermes' own 32 MB default at the top and to
// 4 MB - one segment - at the bottom. Hermes reserves InitHeapSize up front; the default of
// 32 MB is a phone's number, and on a set with 120 MB free it spends a quarter of what is
// left before a line of JavaScript runs, for a heap whose steady state was measured at
// 8 MB. The eighth is chosen so that a 256 MB ceiling lands exactly on Hermes' 32 MB
// default (the host changes nothing) and a ~60 MB television ceiling lands on ~8 MB, which
// is the size those sets actually settle at.
//
// MIN STAYS 0, which is Hermes' default, and that is a decision rather than an omission.
// MinHeapSize is a FLOOR THE COLLECTOR WILL NOT SHRINK BELOW - memory this process holds
// whether it needs it or not - and #73 is a complaint about holding too much, so deriving a
// large one from available memory would work against the very thing being fixed. It is
// settable (RN_WEBOS_GC_MIN_MB) because the sweep may find that a floor buys back the
// map/unmap churn that ShouldReleaseUnused causes, and that is a measurement, not a guess.
//
// THE PLATFORM'S OWN ACCOUNTING, added after #73 and preferred over /proc where a memory
// manager answers - see ReactHost::probeMemoryStatus for who asks and what answers.
//
// UNITS ARE MEGABYTES, and that is settled by source rather than inferred from magnitude:
// webosose/com.webos.service.memorymanager's MemoryManager::print() reads /proc/meminfo raw
// (Proc.cpp keeps the kB string) and divides by 1024 at the point of reporting -
// MemoryManager.cpp:189 for `total` and :194 for `available` - and the thresholds are
// compared against that same MB figure, so they share the scale. The starfish
// getCurrentMemState's `usable` is MB too, by magnitude: 467 against a MemTotal of 1076 MB
// on a uh6100. The multiplication back to kB below is therefore exact, not a guess; the
// SANITY CHECK on totalMb is what catches a firmware that reports something else, because
// a kB figure fed in as MB would exceed MemTotal by three orders of magnitude and would
// otherwise buy the app a 256 MB ceiling on a machine that has nothing.
//
// WHY THIS IS WORTH PREFERRING is NOT that the number is better. On OSE `system.available`
// IS MemAvailable, divided by 1024 - the same figure /proc gives, truncated. What the API
// has that /proc does not is `threshold.low.enter`: the level below which the platform
// itself starts calling the machine short and choosing what to kill. OSE compiles that in
// at 350 MB (SettingManager.cpp:44) and there is no way to read it off /proc at all. So the
// ceiling stops being "half of what is free, because half feels safe" and becomes "not
// more than the distance to the point where the platform starts killing things", which is
// a boundary rather than a fraction.
//
// AND ONE FIGURE IS DELIBERATELY NOT USED. Starfish's getCurrentMemState reports `usable`,
// and `usable` is the optimistic accounting #73 warned about: measured on a uh6100 at 467 MB
// in the same second /proc reported MemFree 110 436 kB - a factor of four. Sizing a heap
// from it would hand a 233 MB ceiling to a set with 108 MB free, which is precisely the bug
// #73 was filed about. ReactHost reads it for the LEVEL, which is what it is good for, and
// leaves the arithmetic to /proc. The rule is that the platform's number is preferred where
// it is derived from MemAvailable and rejected where it is derived from wishful thinking,
// and the two are told apart by which service answered, not by inspecting the value.
const HeapConfiguration &heapConfiguration() {
    static const HeapConfiguration configuration = []() {
        HeapConfiguration derived;
        derived.meminfoPath = meminfoPath();
        const long memTotal = meminfoKb(derived.meminfoPath.c_str(), "MemTotal");

        const long memAvailable = meminfoKb(derived.meminfoPath.c_str(), "MemAvailable");
        if (memAvailable >= 0) {
            derived.meminfoKb = memAvailable;
            derived.meminfoField = "MemAvailable";
        } else {
            const long memFree = meminfoKb(derived.meminfoPath.c_str(), "MemFree");
            if (memFree >= 0) {
                derived.meminfoKb = memFree;
                derived.meminfoField = "MemFree";
            } else {
                // No /proc at all, or a file that is not a meminfo. SAFE DEGRADATION here
                // means the behaviour this port already shipped and every host measurement
                // was taken against - not a guess at a smaller number, which on a machine
                // with memory would be a new and untested constraint. The log says the
                // field is "none", which is the signal that the adaptive rule did not run.
                derived.meminfoField = "none";
            }
        }

        // The platform's figure wins where there is one and it survives the check. `<= 0` on
        // totalMb rather than `< 0`: a memory manager reporting a total of zero has told us
        // nothing, and dividing by nothing later would be worse than falling back.
        const bool platformPlausible =
                gPlatformMemory.availableMb >= 0 && gPlatformMemory.totalMb > 0 &&
                (memTotal < 0 ||
                 gPlatformMemory.totalMb * 1024LL <= static_cast<long long>(memTotal) * 2LL);
        if (gPlatformMemory.availableMb >= 0 && !platformPlausible) {
            VLOG(1) << "[heap] memory manager reported availableMb="
                    << gPlatformMemory.availableMb
                    << " totalMb=" << gPlatformMemory.totalMb << " against MemTotal "
                    << memTotal << " kB; not in megabytes, falling back to "
                    << derived.meminfoPath;
        }
        if (platformPlausible) {
            derived.availableKb = gPlatformMemory.availableMb * 1024L;
            derived.availableField = "memorymanager";
            if (gPlatformMemory.lowEnterMb >= 0) {
                derived.lowThresholdKb = gPlatformMemory.lowEnterMb * 1024L;
            }
        } else {
            derived.availableKb = derived.meminfoKb;
            derived.availableField = derived.meminfoField;
        }

        // ADAPTIVE SIZING IS OPT-IN, and that is a decision about evidence rather than about
        // the code below, which works and is measured. The condition it was built for -
        // #73's 17.68 MB/min - could not be reproduced on a uh6100 afterwards: heapSize sat
        // at 8 388 608 bytes from the first sample to the last in every arm, INCLUDING with
        // the ceiling forced back to 256 MB and OccupancyTarget forced to 0.25. So nothing
        // was ever near either ceiling, and no benefit was ever demonstrated.
        //
        // What was demonstrated is the risk on the other side. Deriving from free memory
        // takes the limit from 256 MB to about 32 MB on a television - and that number moves
        // run to run, because MemFree reads 110 MB idle and 66 MB with the app already
        // running. An app with a genuinely large live set would meet a wall it did not meet
        // before, and that case was never tested. A change with an unproven benefit and an
        // untested downside is the wrong way round, so the default stays where it was and
        // this is armed deliberately.
        //
        // RN_WEBOS_GC_ADAPTIVE=1, or the explicit RN_WEBOS_GC_MAX_MB below, turns it on for
        // whoever reproduces the growth. See #73.
        const char *const adaptive = std::getenv("RN_WEBOS_GC_ADAPTIVE");
        const bool adaptiveRequested =
                adaptive != nullptr && *adaptive != '\0' && std::strcmp(adaptive, "0") != 0 &&
                std::strcmp(adaptive, "false") != 0 && std::strcmp(adaptive, "off") != 0;
        if (adaptiveRequested) {
            derived.overrides = derived.overrides.empty() ? "adaptive"
                                                          : derived.overrides + ",adaptive";
        }
        if (adaptiveRequested && derived.availableKb >= 0) {
            // kB -> bytes with the halving folded in, in a 64-bit intermediate: 512 rather
            // than 1024, and `long long` because a desktop's MemAvailable in kB times 1024
            // overflows a 32-bit long.
            long long ceiling = static_cast<long long>(derived.availableKb) * 512LL;
            // THE HEADROOM CAP. Where the platform published the boundary it calls "low",
            // the ceiling is also held to the distance between here and there: growing into
            // that gap is what makes the manager start choosing which app to kill, and this
            // app is a candidate. Both terms are kept - the half is still the rule, this is
            // an additional bound, because on a machine with lots of headroom the distance
            // to the threshold is larger than half of free and the half is the tighter of
            // the two. A negative distance, meaning the set is already under pressure, is
            // not special-cased: it lands under the floor and the floor answers it.
            if (derived.lowThresholdKb >= 0) {
                const long long headroom =
                        (static_cast<long long>(derived.availableKb) - derived.lowThresholdKb) *
                        1024LL;
                ceiling = std::min(ceiling, headroom);
            }
            static constexpr long long kFloorBytes = 16LL << 20;
            derived.maxHeapBytes = static_cast<uint32_t>(
                    std::min(std::max(ceiling, kFloorBytes),
                             static_cast<long long>(kMaxHeapSizeBytes)));
            derived.initHeapBytes = static_cast<uint32_t>(
                    std::min<long long>(std::max<long long>(derived.maxHeapBytes / 8, 4LL << 20),
                                        32LL << 20));
        }

        // The knobs. Every one of them defaults to what the block above derived, or to
        // Hermes' own default where nothing is derived, so an unset environment produces
        // exactly the configuration described in the comment - see the log line, which is
        // the same in both cases apart from `overrides=`.
        derived.maxHeapBytes =
                megabytesFromEnv("RN_WEBOS_GC_MAX_MB", derived.maxHeapBytes, derived.overrides);
        derived.initHeapBytes =
                megabytesFromEnv("RN_WEBOS_GC_INIT_MB", derived.initHeapBytes, derived.overrides);
        derived.minHeapBytes =
                megabytesFromEnv("RN_WEBOS_GC_MIN_MB", derived.minHeapBytes, derived.overrides);

        // OccupancyTarget: the fraction of the heap Hermes aims to have LIVE after a
        // collection, and therefore the direct control on the sawtooth's amplitude. 0.5,
        // Hermes' default, means "size the heap at twice the live set"; 0.75 means a
        // tighter heap and more collections to keep it that way. It is a double rather than
        // a percentage because that is what GCConfig takes, and it is clamped to a range
        // where both ends still describe a working collector - 0.05 would be a heap twenty
        // times its live set, and 1.0 would be a collector asked to leave no free space at
        // all, which is an OOM by arithmetic.
        //
        // THE DEFAULT IS 0.75 AND IT IS PROVISIONAL. Swept on the host over 0.25 / 0.5 /
        // 0.75, three 60 s runs each, on a workload that re-renders 144 views a frame and
        // retains nothing (examples/apps/basic/probe-gc.js), with `heapLog=1000,nocollect`
        // so the reading is the policy rather than the instrument:
        //
        //     occupancy   mean heapSize   mean RSS   mean fps (3 runs, paired)
        //     0.25            16.00 MB     254.9 MB    32.99
        //     0.50            12.00 MB     237.0 MB    32.12
        //     0.75             8.77 MB     232.1 MB    31.95
        //
        // Monotonic in the heap, monotonic in RSS, and FLAT IN FRAMES: run to run the frame
        // rate varied by 14 fps on an unloaded desktop, while within a matched pair the
        // three configurations differed by at most 1.5 fps and not in a consistent
        // direction. What it does cost is collections - 1362 against 1193 over the same
        // minute, +14% - and THAT is the number the device sweep has to price, because the
        // host runs this workload at thirty frames a second and a uh6100 runs it at
        // thirteen. A 14% increase in collection work is a different proposition on each.
        //
        // So: 0.75 is chosen because it is the only end of the range with a measured
        // benefit and no measured cost, and it is marked provisional because the cost it
        // might have is exactly the one this machine cannot see.
        if (const char *const requested = std::getenv("RN_WEBOS_GC_OCCUPANCY")) {
            char *end = nullptr;
            const double parsed = std::strtod(requested, &end);
            if (end != requested && parsed > 0.0) {
                derived.occupancyTarget = std::min(std::max(parsed, 0.05), 0.95);
                derived.overrides += derived.overrides.empty() ? "" : ",";
                derived.overrides += "OCCUPANCY";
            }
        }

        // ShouldReleaseUnused: whether, having collected, Hermes hands the pages back to
        // the kernel or keeps them mapped for next time. This is the other half of #73 -
        // the default is kReleaseUnusedOld, "only the old generation, and only on a full
        // collection", and Hades under an ordinary animated workload rarely does a full
        // collection at all, so in practice almost nothing is returned and RSS ratchets.
        // Spelled in words rather than as the enum's integer because a log line reading
        // `release=3` would need this file open beside it to be read at all.
        //
        // THE DEFAULT IS LEFT AT kReleaseUnusedOld, deliberately and against the argument
        // above, because the host cannot discriminate it and choosing on an argument alone
        // is how #73's constant got its comment. Swept over none / old / youngOnFull /
        // youngAlways at occupancy 0.5, the four are indistinguishable - mean RSS 235.2,
        // 235.0, 235.9, 235.0 MB - and the reason is visible in the same logs: the heap
        // never grew past 12 MB, so there were never unused segments to release and the
        // knob had nothing to act on. That is a property of a desktop with 27 GB free
        // running a 60 s workload, not a property of the knob. On a set the heap swings to
        // 25 MB and the staircase is 4 MB at a time, which is where it should be decided.
        if (const char *const requested = std::getenv("RN_WEBOS_GC_RELEASE")) {
            int chosen = -1;
            if (std::strcmp(requested, "none") == 0) {
                chosen = ::hermes::vm::kReleaseUnusedNone;
            } else if (std::strcmp(requested, "old") == 0) {
                chosen = ::hermes::vm::kReleaseUnusedOld;
            } else if (std::strcmp(requested, "youngOnFull") == 0) {
                chosen = ::hermes::vm::kReleaseUnusedYoungOnFull;
            } else if (std::strcmp(requested, "youngAlways") == 0) {
                chosen = ::hermes::vm::kReleaseUnusedYoungAlways;
            }
            if (chosen >= 0) {
                derived.releaseUnused = chosen;
                derived.overrides += derived.overrides.empty() ? "" : ",";
                derived.overrides += "RELEASE";
            }
        }

        // NORMALISED AFTER the knobs rather than before, and in this direction, because
        // Hermes' own normalisation runs the other way: GCConfig's constructor raises
        // MaxHeapSize to InitHeapSize and InitHeapSize to MinHeapSize, so `-p gcMaxHeap=20`
        // against a derived 32 MB init would be answered by quietly restoring a 32 MB
        // ceiling - the one knob a sweep most needs to trust, silently ignored, with a log
        // line still claiming 20. Whichever field was asked for LAST is not the point; the
        // point is that the ceiling is the constraint and the other two are hints, so the
        // hints give way. Logged after this, so the line says what Hermes was actually
        // given.
        derived.initHeapBytes = std::min(derived.initHeapBytes, derived.maxHeapBytes);
        derived.minHeapBytes = std::min(derived.minHeapBytes, derived.initHeapBytes);

        if (derived.overrides.empty()) {
            derived.overrides = "none";
        }
        gConfigurationTaken = true;
        return derived;
    }();
    return configuration;
}

namespace {

const char *releaseUnusedName(int value) {
    switch (value) {
    case ::hermes::vm::kReleaseUnusedNone:
        return "none";
    case ::hermes::vm::kReleaseUnusedOld:
        return "old";
    case ::hermes::vm::kReleaseUnusedYoungOnFull:
        return "youngOnFull";
    case ::hermes::vm::kReleaseUnusedYoungAlways:
        return "youngAlways";
    default:
        return "?";
    }
}

class HermesJSRuntime : public JSRuntime {
public:
    explicit HermesJSRuntime(std::unique_ptr<facebook::hermes::HermesRuntime> runtime)
        : runtime_(std::move(runtime)) {}

    jsi::Runtime &getRuntime() noexcept override { return *runtime_; }

private:
    std::unique_ptr<facebook::hermes::HermesRuntime> runtime_;
};

}  // namespace

std::unique_ptr<JSRuntime> makeJSRuntime() {
    const HeapConfiguration &configuration = heapConfiguration();

    // UNCONDITIONALLY, and before the runtime exists rather than after, so that a process
    // that dies building its heap still says what it was trying to build. One line,
    // key=value, matching [heap] so that one grep collects this and the sampler's output
    // from the same file. A heap sized by a rule nobody can see is worse than a heap sized
    // by a constant, because the constant at least appears in the source next to the
    // reasoning; the rule's inputs exist only at run time, on the machine that ran it.
    // snprintf and then log, for the reason performCollection gives: this is a key=value
    // line meant to be read by a script and by eye alongside the samples, and occupancy to
    // two places is part of what it says.
    // 640, for the same reason the collect line's buffer is what it is: the fixed text and
    // the numbers are under 400 bytes at their widest, and the rest is headroom for the two
    // variable parts - the overrides list and the /proc/meminfo path, which a test can
    // point somewhere else.
    char config[640];
    std::snprintf(config, sizeof(config),
                  "[heap] config maxMb=%u initMb=%u minMb=%u occupancy=%.2f release=%s "
                  "availableKb=%ld from=%s lowKb=%ld meminfoKb=%ld meminfoFrom=%s "
                  "meminfo=%s overrides=%s",
                  configuration.maxHeapBytes >> 20, configuration.initHeapBytes >> 20,
                  configuration.minHeapBytes >> 20, configuration.occupancyTarget,
                  releaseUnusedName(configuration.releaseUnused), configuration.availableKb,
                  configuration.availableField.c_str(), configuration.lowThresholdKb,
                  configuration.meminfoKb, configuration.meminfoField.c_str(),
                  configuration.meminfoPath.c_str(), configuration.overrides.c_str());
    VLOG(1) << config;

    auto gcBuilder = ::hermes::vm::GCConfig::Builder();
    gcBuilder.withMaxHeapSize(configuration.maxHeapBytes)
            .withInitHeapSize(configuration.initHeapBytes)
            .withOccupancyTarget(configuration.occupancyTarget)
            .withShouldReleaseUnused(
                    static_cast<::hermes::vm::ReleaseUnused>(configuration.releaseUnused))
            .withName("webOS");
    // Only when something asked for one. Hermes normalises InitHeapSize UP to MinHeapSize
    // whenever Min is set at all, so calling withMinHeapSize(0) is not the same as not
    // calling it - it is a promise this port has no reason to make by default.
    if (configuration.minHeapBytes > 0) {
        gcBuilder.withMinHeapSize(configuration.minHeapBytes);
    }
    auto gcConfig = gcBuilder.build();

    auto runtimeConfig = ::hermes::vm::RuntimeConfig::Builder()
                                 .withGCConfig(gcConfig)
                                 // Bridgeless React Native requires the microtask queue,
                                 // and React 19 renders inside a microtask.
                                 .withMicrotaskQueue(true)
                                 .build();
    return std::make_unique<HermesJSRuntime>(
            facebook::hermes::makeHermesRuntime(runtimeConfig));
}

}  // namespace facebook::react::webos
