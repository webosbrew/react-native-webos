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

// A Chrome DevTools heap snapshot, written under heapDir. Chrome's Comparison view diffs
// two of these and names what was retained between them and by what - which is the only
// instrument that answers "WHICH objects" rather than "how many bytes".
//
// Says so and returns if the linked Hermes was built without HERMES_MEMORY_INSTRUMENTATION,
// which is how the television's Hermes was built until scripts/build-hermes.sh was changed.
// Never throws.
void writeHeapSnapshot(jsi::Runtime &runtime, double requestedAtMs);

}  // namespace facebook::react::webos
