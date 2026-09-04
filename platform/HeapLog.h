/*
 * What the JavaScript heap is doing, measured from inside the process.
 *
 * Every memory question this port has asked so far was answered with `VmRSS` sampled from
 * outside, by a Python loop reading /proc/<pid>/status while the app ran. That instrument
 * cannot tell three different things apart, and all three happened during the same
 * afternoon:
 *
 *   Hermes says                            RSS says   and it means
 *   -----------------------------------    --------   ---------------------------------
 *   allocatedBytes rising                  rising     JavaScript is RETAINING objects
 *   heapSize rising, allocatedBytes flat    rising     the GC is holding segments it is
 *                                                     not using - issue #73
 *   both flat                              rising     something NATIVE is allocating
 *
 * From outside, those are one number going up. #72 was filed on the strength of a 16 MB/min
 * rise that later turned out to be, at least in part, a 4 MB-segment sawtooth that had not
 * yet turned over; #73 exists because the sawtooth's amplitude is a fifth of a television's
 * free memory. Neither could be settled with RSS alone, and both had to be re-run on
 * hardware before anyone noticed that the desktop's headline result was a frame-rate
 * artefact. One sample that carries the JS figures and the kernel figures TOGETHER settles
 * the question in a single run.
 *
 * Two things follow from "from inside the process", and they are the reason this file
 * exists rather than a better shell script:
 *
 *  - The two halves are SIMULTANEOUS. An external sampler reads /proc at one instant and
 *    has no way to ask Hermes anything at all; a pair of numbers taken a second apart
 *    during a 4 MB segment release describes a heap that never existed.
 *
 *  - A collection can be FORCED first. Hades is concurrent - see sampleHeap below, which is
 *    where that matters and why.
 *
 * The sample line also carries the C ALLOCATOR's own books - mallocArena, mallocUordblks,
 * mallocFordblks and mallocHblkhd, all in bytes, from glibc's mallinfo2 where the libc is
 * new enough for it and from plain mallinfo where it is not (the television's glibc is
 * 2.12, and that struct's int fields wrap past 2 GB, which a 32-bit set will not reach).
 * They exist for the row the table above calls "something NATIVE is allocating", which on
 * its own does not say whether the bytes are still WANTED. uordblks is the total handed
 * out and not given back, so uordblks climbing alongside the native residue is retention -
 * a leak with an owner to find - while a flat uordblks under a growing arena or hblkhd is
 * the allocator holding free space it has not returned to the kernel, which is
 * fragmentation or trim policy and not a leak at all. uordblks + fordblks should stay near
 * arena; where it does not, suspect the wrap before believing the number. All four are -1
 * on a libc that cannot answer, never absent, because a column that disappears halfway
 * through a series moves every column after it.
 *
 * Beside them, from malloc_info() rather than mallinfo(): mallocArenaCount,
 * mallocSystemCurrent, mallocTotalRest and mallocTotalMmap, which are the same books added
 * up across EVERY arena rather than the main one. mallinfo on an old glibc - the
 * television's is 2.12 - reports the main arena only, and the image decode pool allocates
 * from thread arenas it would therefore never see. Having both on one line settles that on
 * the device instead of by argument: mallocSystemCurrent much larger than mallocArena, with
 * mallocArenaCount above 1, means only these columns can see the pool's memory. The XML
 * malloc_info actually produces is dumped as a `[mallocinfo]` block once every sixty
 * samples - a separate prefix, so no parser can mistake it for a sample.
 *
 * And then the image loader's own stage counters - imgReqStarted, imgReqFinished,
 * imgDecodeQueued, imgDecodeDone, imgEventPosted, imgEventRun, imgCacheEntries,
 * imgCacheBytes - which say something the byte totals above cannot: whether a rise is
 * memory RETAINED or memory merely QUEUED. They are in pairs, each bracketing one object's
 * lifetime, so a growing difference names the stage that is falling behind.
 * platform/ImageStageCounters.h carries the table of what each divergence means.
 *
 * Deliberately Qt-free and in react_webos_platform rather than the Qt layer, for JsLog.h's
 * reason: a compat build compiles the Qt layer twice and seals the halves, so state kept
 * over there would be two copies with one file between them. The sequence counter and the
 * snapshot bookkeeping below are process-wide and must stay single. The TIMER that drives
 * this is Qt's and lives in ReactHost, which is the only thing here holding a
 * RuntimeExecutor to get at a jsi::Runtime with.
 *
 * Off unless asked for, and costing nothing when off - no timer is created, no vector is
 * filled, nothing is sampled. See ReactHost::startHeapDiagnostics.
 *
 *   -p heapLog=1000                on a television: a sample every second
 *   -p heapLog=1000,nocollect      the same, WITHOUT the forced collection - see below
 *   -p heapSnapshot=2000,180000    a Chrome .heapsnapshot at 2 s and at 180 s
 *   -p heapDir=/tmp/usb            where those files go, if not beside the log
 *
 *   RN_WEBOS_HEAP=1000             the same three, anywhere else
 *   RN_WEBOS_HEAP_SNAPSHOT=2000,180000
 *   RN_WEBOS_HEAP_DIR=/tmp/usb
 *
 * `nocollect` exists because the forced collection has exactly one blind spot and it is the
 * blind spot that matters for #73. Flattening the sawtooth is what makes the RETENTION
 * question answerable; it also makes the GC-POLICY question unanswerable, because heapSize
 * read immediately after a full collection is a property of the collection and not of the
 * policy. Sweeping OccupancyTarget or ShouldReleaseUnused with the collection in place
 * measures nothing at all - every configuration reports the same swept heap. So: default
 * on, for retention; `nocollect` for policy, where heapSize and VmRSS are the readings and
 * allocatedBytes is not to be believed.
 */
#pragma once

#include <string>
#include <vector>

namespace facebook::jsi {
class Runtime;
}

namespace facebook::react::webos {

// How often to sample, in milliseconds, or 0 when nothing asked. Read from the environment
// once and cached, because it is consulted on a timer.
int heapLogIntervalMs();

// Whether each sample forces a full collection first. True unless `nocollect` was asked
// for; see the note above for why turning it off is a different instrument rather than a
// cheaper one.
bool heapLogCollectsFirst();

// The times, in milliseconds since process start, at which a heap snapshot was asked for.
// Empty - and allocating nothing - when none was.
const std::vector<double> &heapSnapshotTimesMs();

// One line, describing the heap and the process at the same instant.
//
// Forces a full collection FIRST; see the comment in HeapLog.cpp for why removing that is
// not the optimisation it looks like.
void sampleHeap(jsi::Runtime &runtime, const char *cause);

// A collection asked for by something that is not the sampler - the app going to the
// background being the one that exists - with one line saying what it recovered.
//
// Separate from sampleHeap because the two are for different readers. A sample belongs to a
// series and is parsed by a script; this is an EVENT, it happens perhaps twice in the life
// of a process, and its whole content is the pair of before/after figures that say whether
// collecting at this moment was worth anything. It also runs when no diagnostic was asked
// for at all - the collection is a feature, not an instrument - which is why it does not
// consult heapLogIntervalMs.
void collectOnSignal(jsi::Runtime &runtime, const char *cause);

// THE SELF-WATCHING COLLECTION TRIGGER - the app noticing its own bloat.
//
// Everything above is an instrument. This is a feature, and it exists because the two
// signals this port already had are both signals about the MACHINE and the pathology is a
// property of the APP:
//
//   thresholdChanged  fires when webOS is already short, and in every measured run of the
//                     workload below the set was NEVER short - MemFree sat at 66-110 MB
//                     while the app went 56 -> 104 MB in under three minutes.
//   background        fires when the app is not being used, which is exactly when its
//                     garbage costs nothing.
//
// Neither notices an app banking 40 MB of collectible garbage on a healthy television, and
// that is the measured behaviour: a ~1.1 MB live set inside a heap that keeps growing at
// 17.68 MB/min because Hades sizes the heap from OCCUPANCY - a ratio - and a ratio knows
// nothing about a set with 120 MB free.
//
// That 17.68 MB/min is a control rather than an anecdote. The same binary and the same
// bundle with heapLog simply not asked for took a uh6100 from 56.2 to 103.6 MB in 161 s and
// had to be aborted on MemFree, while the same workload sampled WITH the forced collection
// held allocatedBytes bit-identical - 1 109 640 bytes across 120 samples - and heapSize
// pinned at 8 MB. So the binary is not the variable, the collection is: everything above a
// ~1.1 MB live set was garbage nobody had reached, no snapshot diff can find it because
// there is nothing retained to find, and #72 closed as a sawtooth on the strength of it.
//
// So: sample the heap occasionally, and when the heap is much bigger than the live set,
// collect. The four constraints that make this a feature rather than a frame-eater, and
// what each costs if got wrong, are written in HeapLog.cpp beside the numbers.
//
//   -p heapWatch=off               turn it off, which is how it is measured against its
//                                  own absence
//   -p heapWatch=5000              check every 5 s (the default)
//   -p heapWatch=5000,8            ... with an 8 MB budget rather than the derived one
//   -p heapWatch=5000,8,15000      ... and at most one collection per 15 s
//
//   RN_WEBOS_HEAP_WATCH=off        the same, anywhere else
//
// WHAT IT DID WHEN IT WAS MEASURED, because that is not what this comment above promises.
// On a uh6100 running this build, the condition it fires on DOES NOT OCCUR: over three
// paired 175 s runs of an animated layout at 25 fps, `heapSize` sat at 8 388 608 bytes from
// the first sample to the last with a live set of 1-5 MB, VmRSS moved +0.01 to +0.04 MB/min,
// and the watcher collected NOTHING. Forcing the ceiling back to the 256 MB of #73, and then
// forcing OccupancyTarget down to 0.25 as well, did not move `heapSize` off 8 MB either.
// Whatever produced 17.68 MB/min on this set in the #73 session no longer reproduces here.
//
// So what the device runs actually priced was the COST, by forcing the budget to 1 MB:
// three collections in 175 s (not eleven - the back-off below caught that they were
// recovering no heapSize and doubled the gap twice), 18.0/28.4/24.1 ms each, and 25.47 fps
// against 25.37 and 25.40 with the watcher off and absent. The mechanism is affordable. It
// is the pathology that could not be produced to point it at.
//
// Whether the watcher runs at all. False when `off` was asked for; read once and cached,
// so tick() pays one predictable branch a frame for it.
bool heapWatchEnabled();

// One switch, not two.
//
// Every [heap] line this port writes is VLOG(1), which glog drops unless FLAGS_v >= 1. That
// is what makes the instrument free on the runs nobody asked for it on - a VLOG that is off
// does not even format its arguments - but on its own it would mean two things to turn on,
// and somebody who set RN_WEBOS_HEAP and got a sampler running against a silent log would
// have no reason to guess that GLOG_v was the other half.
//
// So this raises FLAGS_v to 1 if, and only if, the environment asked for the instrument at
// all - the same read of RN_WEBOS_HEAP, RN_WEBOS_HEAP_SNAPSHOT and RN_WEBOS_HEAP_WATCH that
// decides whether anything is sampled. Raised, never lowered: a run that asked for more
// with GLOG_v keeps what it asked for.
//
// Called once, as early as there is anything to call it from - ReactHost's constructor,
// which is before makeJSRuntime() writes the heap config line. Idempotent, so a second
// caller is harmless.
void heapLogArmVerbosity();

// One line saying what the watcher was configured with, printed once at startup for the
// same reason heapConfiguration() prints its working: a heap swept by a rule nobody can see
// is worse than a heap swept by a constant.
void logHeapWatchConfiguration();

// Called from ReactHost::tick, on the JavaScript queue, every frame. Returns after one
// clock comparison except on the few frames where a check is due, and collects on fewer
// frames still - see the rate limit in HeapLog.cpp.
void watchHeap(jsi::Runtime &runtime);

// A Chrome DevTools heap snapshot, written under heapDir. Chrome's Comparison view diffs
// two of these and names what was retained between them and by what - which is the only
// instrument that answers "WHICH objects" rather than "how many bytes".
//
// Says so and returns if the linked Hermes was built without HERMES_MEMORY_INSTRUMENTATION,
// which is how the television's Hermes was built until scripts/build-hermes.sh was changed.
// Never throws.
void writeHeapSnapshot(jsi::Runtime &runtime, double requestedAtMs);

}  // namespace facebook::react::webos
