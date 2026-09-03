/*
 * How many images are in each stage of the loader, and how many have come out the other
 * side. Eight numbers, printed on every [heap] sample line.
 *
 * WHY THESE AND NOT A TOTAL. Three soaks of one workload on one television disagreed - two
 * climbed to 129.8 and 126.1 MiB, one plateaued at 114.6 - and a total cannot tell the two
 * explanations apart, because they predict the same rising line:
 *
 *   RETENTION  something keeps a decoded image alive after everyone is done with it. Every
 *              request that started also finished, every task queued also ran; the loader
 *              is keeping up and the bytes are simply never given back.
 *   BACKLOG    requests are ISSUED faster than they COMPLETE. platform/ImageLoader.cpp has
 *              no in-flight de-duplication, no abort on unmount and no cap on concurrency
 *              (see the probe at examples/apps/basic/probe-imghttp.js), so a grid that
 *              mounts eight tiles on one url issues eight fetches, and the issue rate is a
 *              property of the app while the completion rate is a property of the network
 *              and the CPU. Any shortfall accumulates, linearly, for as long as the
 *              workload runs - and every item still in the queue is holding memory.
 *
 * So the counters come in PAIRS, and each pair brackets ONE object's lifetime: the second
 * of the pair counts the same objects the first counted, at the moment they are done with.
 * The difference is therefore exactly the number of objects IN that stage right now, and
 * that difference is the reading:
 *
 *   pair                             difference is                what a GROWING difference means
 *   ------------------------------   --------------------------   --------------------------------
 *   imgReqStarted / imgReqFinished   QNetworkReplys in flight     BACKLOG at the NETWORK stage:
 *                                    (each holding its buffered   fetches are being issued faster
 *                                    response body)               than the server answers them. This
 *                                                                 is the network path only - a file:
 *                                                                 or data: uri never gets here.
 *   imgDecodeQueued / imgDecodeDone  DecodeTasks queued on or     BACKLOG at the DECODE stage: the
 *                                    running in the global pool   pool cannot keep up. Each queued
 *                                                                 task pins its whole COMPRESSED
 *                                                                 payload - which is why this pair
 *                                                                 grows on the http path and not on
 *                                                                 the file path, where the task
 *                                                                 carries a path string and no data.
 *   imgEventPosted / imgEventRun     RunnableEvents sitting in    BACKLOG at the DELIVERY stage, and
 *                                    the main thread's queue      the expensive one: every posted-
 *                                                                 but-unrun event pins a DECODED
 *                                                                 QImage - about 1 MiB for a
 *                                                                 512x512 - so a hundred of them is
 *                                                                 a hundred megabytes that no leak
 *                                                                 detector will call a leak.
 *
 * Balanced pairs - all three differences small and NOT trending - with memory still rising
 * is the other answer: RETENTION, and the place to look is what holds an image after
 * deliver() rather than what is queued in front of it. tools/heap-analyse/analyse.py reads
 * exactly this and prints the verdict.
 *
 * TWO MORE, added when #46 (the backlog case above, made concrete: no in-flight dedup and
 * no abort on unmount) was fixed. Neither is part of a pair - each is a tally of one kind
 * of event, not a stage two objects pass through - so they are reported alongside the
 * pairs rather than folded into one.
 *
 *   imgReqDeduped   load() found an existing Flight for the key and joined it instead of
 *                   calling sendCustomRequest. Rising roughly in step with (mounts minus
 *                   imgReqStarted) is the de-dup half of #46 working: most mounts on a
 *                   shared url are contributing a waiter, not a request.
 *   imgReqAborted   onWaiterDied found the waiter list it emptied was the last thing
 *                   holding a reply open, and called QNetworkReply::abort(). Rising is the
 *                   cancellation half: a fetch nobody is left to receive is being stopped
 *                   rather than run to completion for an empty waiter list.
 *
 * ONE MORE TALLY, added when a cap on concurrent fetches (kMaxConcurrentFetches,
 * platform/ImageLoader.cpp - #46's other half, distinct keys rather than duplicate ones)
 * held DISTINCT keys in flight together to a fixed number:
 *
 *   imgReqCancelledQueued   onWaiterDied removed a PendingFetch that was still sitting in
 *                   the queue, waiting for a concurrency slot, when its last waiter died -
 *                   the cheapest possible cancellation, since nothing was ever sent.
 *                   Distinct from imgReqAborted, which is a reply that WAS already on the
 *                   wire; this one never got that far.
 *
 * The last three are not a pair but GAUGES: what the bounded decode cache holds right now,
 * and how many distinct fetches are waiting for a concurrency slot right now.
 * imgCacheBytes sitting at its 48 MB budget with imgCacheEntries bounded is the cache
 * working as designed and is not the finding; either of them climbing past the budget is.
 * imgReqQueued rising and falling back to zero as the queue drains is the concurrency cap
 * working as designed; imgReqQueued that never returns to zero is a network stage that
 * cannot keep up with kMaxConcurrentFetches, which is the same BACKLOG reading the
 * imgReqStarted/imgReqFinished pair already gives, seen one stage earlier.
 *
 * WHERE THEY LIVE, AND WHY NOT IN ImageLoader.cpp. Two reasons, both structural:
 *
 *  - platform/HeapLog.cpp prints them, and it is deliberately Qt-free so that the headless
 *    probes can link it without linking Qt. A declaration it can include therefore must not
 *    name a Qt type - hence plain <atomic> and nothing else.
 *  - a compat build compiles the Qt layer TWICE and SEALS the two halves (cmake/seal.cmake),
 *    so a counter defined over there would be two counters with one log line between them.
 *    The definitions are in ImageStageCounters.cpp, which is compiled once into
 *    react_webos_platform; the sealing pass leaves undefined references alone, so both
 *    halves increment the same eight. Same argument as platform/JsLog.h.
 *
 * COST. Relaxed fetch_add on the paths that already exist, always on: no branch on whether
 * the instrument is running, no allocation, no lock, and no ordering imposed on anything
 * around them. Relaxed is enough because nothing here synchronises anything - each counter
 * is read only by the sampler, which wants a number, not a barrier. A pair read a moment
 * apart can show a difference of -1 if a request finished between the two loads; that is
 * noise of one, against differences that are the finding when they reach the dozens.
 */
#pragma once

#include <atomic>

namespace facebook::react::webos {

// Monotonic since process start, in pairs - see the table above. long long rather than int
// because a 45 minute soak at eight requests per mount is already millions, and a column
// that wraps mid-series is worse than one that is absent.
extern std::atomic<long long> imgReqStarted;    // sendCustomRequest called
extern std::atomic<long long> imgReqFinished;   // that reply's finished lambda entered
extern std::atomic<long long> imgDecodeQueued;  // DecodeTask handed to the global pool
extern std::atomic<long long> imgDecodeDone;    // that task's run() body returned
extern std::atomic<long long> imgEventPosted;   // RunnableEvent posted to the main thread
extern std::atomic<long long> imgEventRun;      // that event dispatched by ImageLoader::event

// Not a pair - see TWO MORE above. Each is its own tally.
extern std::atomic<long long> imgReqDeduped;    // load() found an existing Flight and joined it
extern std::atomic<long long> imgReqAborted;    // onWaiterDied called reply->abort()
extern std::atomic<long long> imgReqCancelledQueued;  // onWaiterDied removed a never-sent PendingFetch

// Gauges, not counters: the size of the decode cache right now, and the depth of the
// pending-fetch queue right now. Written by remember() and by load()/startFetch()/
// dispatchNextQueuedFetch() respectively, and only ever from the main thread.
extern std::atomic<long long> imgCacheEntries;
extern std::atomic<long long> imgCacheBytes;
extern std::atomic<long long> imgReqQueued;

// The increment, spelled once. Relaxed: see COST above.
inline void countImageStage(std::atomic<long long> &counter) {
    counter.fetch_add(1, std::memory_order_relaxed);
}

inline void setImageStage(std::atomic<long long> &gauge, long long value) {
    gauge.store(value, std::memory_order_relaxed);
}

// One consistent-enough read of all of them, for the sampler. Not a snapshot in any strict
// sense - a dozen relaxed loads, taken microseconds apart - and it does not need to be: see
// the last paragraph of COST.
struct ImageStageCounts {
    long long reqStarted;
    long long reqFinished;
    long long decodeQueued;
    long long decodeDone;
    long long eventPosted;
    long long eventRun;
    long long reqDeduped;
    long long reqAborted;
    long long reqCancelledQueued;
    long long cacheEntries;
    long long cacheBytes;
    long long reqQueued;
};

ImageStageCounts imageStageCounts();

}  // namespace facebook::react::webos
