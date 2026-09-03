#include "ImageStageCounters.h"

namespace facebook::react::webos {

// ONE definition of each, in react_webos_platform, for the reason ImageStageCounters.h
// gives under WHERE THEY LIVE: the Qt layer that increments them is compiled twice in a
// compat build and sealed, so it must only ever REFERENCE these.
std::atomic<long long> imgReqStarted{0};
std::atomic<long long> imgReqFinished{0};
std::atomic<long long> imgDecodeQueued{0};
std::atomic<long long> imgDecodeDone{0};
std::atomic<long long> imgEventPosted{0};
std::atomic<long long> imgEventRun{0};
std::atomic<long long> imgReqDeduped{0};
std::atomic<long long> imgReqAborted{0};
std::atomic<long long> imgReqCancelledQueued{0};
std::atomic<long long> imgCacheEntries{0};
std::atomic<long long> imgCacheBytes{0};
std::atomic<long long> imgReqQueued{0};

ImageStageCounts imageStageCounts() {
    ImageStageCounts counts;
    // In the order the log line writes them, so the two lists are read together.
    counts.reqStarted = imgReqStarted.load(std::memory_order_relaxed);
    counts.reqFinished = imgReqFinished.load(std::memory_order_relaxed);
    counts.decodeQueued = imgDecodeQueued.load(std::memory_order_relaxed);
    counts.decodeDone = imgDecodeDone.load(std::memory_order_relaxed);
    counts.eventPosted = imgEventPosted.load(std::memory_order_relaxed);
    counts.eventRun = imgEventRun.load(std::memory_order_relaxed);
    counts.reqDeduped = imgReqDeduped.load(std::memory_order_relaxed);
    counts.reqAborted = imgReqAborted.load(std::memory_order_relaxed);
    counts.reqCancelledQueued = imgReqCancelledQueued.load(std::memory_order_relaxed);
    counts.cacheEntries = imgCacheEntries.load(std::memory_order_relaxed);
    counts.cacheBytes = imgCacheBytes.load(std::memory_order_relaxed);
    counts.reqQueued = imgReqQueued.load(std::memory_order_relaxed);
    return counts;
}

}  // namespace facebook::react::webos
