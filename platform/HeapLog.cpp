#include "HeapLog.h"

#include "Startup.h"

#include <jsi/instrumentation.h>
#include <jsi/jsi.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react::webos {

namespace {

// The environment is read ONCE, at the first call, and every later call answers from the
// cache. Not for speed - getenv is cheap - but because a diagnostic that could be turned on
// halfway through a run would produce a series with a hole in it and no way to see that
// from the log.
int readIntervalMs() {
    const char *const requested = std::getenv("RN_WEBOS_HEAP");
    if (requested == nullptr || *requested == '\0') {
        return 0;
    }
    // Off, said explicitly. Worth honouring rather than treating any value as "on", because
    // the launch parameter and the environment variable can both be set by something that
    // writes flags rather than intervals, and `heapLog=false` meaning "sample every second"
    // would be a trap.
    if (std::strcmp(requested, "0") == 0 || std::strcmp(requested, "false") == 0 ||
        std::strcmp(requested, "off") == 0) {
        return 0;
    }
    const long parsed = std::strtol(requested, nullptr, 10);
    // A bare `-p heapLog=1` - or `heapLog=true`, which parses as nothing - is somebody
    // asking for the diagnostic in the spelling every other diagnostic in this port uses,
    // not asking for a sample every millisecond. One second is the interval every external
    // sampler in the history above used, so it is also the interval against which the
    // existing series can be compared.
    if (parsed < 50) {
        return 1000;
    }
    // Bounded at an hour because each sample FORCES A FULL COLLECTION, which is not free:
    // there is no interval at which this is invisible, and a number large enough to overflow
    // QTimer's int would be worse than useless.
    return static_cast<int>(std::min(parsed, 3600000L));
}

// `heapLog=1000,nocollect`. A suffix on the interval rather than a parameter of its own,
// because the two are meaningless apart: there is no such thing as asking for the
// collection without asking for a sample, and a second parameter would make an illegal
// combination expressible. strstr rather than a split - the value is a dozen characters and
// this is read once.
bool readCollectsFirst() {
    const char *const requested = std::getenv("RN_WEBOS_HEAP");
    if (requested == nullptr) {
        return true;
    }
    return std::strstr(requested, "nocollect") == nullptr;
}

std::vector<double> readSnapshotTimesMs() {
    std::vector<double> times;
    const char *const requested = std::getenv("RN_WEBOS_HEAP_SNAPSHOT");
    if (requested == nullptr || *requested == '\0') {
        return times;
    }
    // "2000,180000" - a before and an after, from ONE run. Two runs cannot be diffed
    // usefully: a second process has a different bundle evaluation, different string
    // interning and different object identities, so Chrome's Comparison view would report
    // the whole heap as new.
    const char *cursor = requested;
    while (*cursor != '\0') {
        char *end = nullptr;
        const double value = std::strtod(cursor, &end);
        if (end == cursor) {
            break;
        }
        if (value >= 0) {
            times.push_back(value);
        }
        cursor = end;
        while (*cursor == ',' || *cursor == ' ') {
            ++cursor;
        }
    }
    std::sort(times.begin(), times.end());
    return times;
}

// Where the snapshots go. /tmp by default because that is where this port's log already is
// and it is writable on every set - but /tmp on webOS is tmpfs, which is RAM, and a heap
// snapshot of a real app is megabytes. Writing one there ADDS to the number being measured,
// which is why the size of each file is logged and why heapDir exists to point somewhere
// else - a USB stick mounted under /tmp/usb, most usefully.
std::string snapshotDirectory() {
    const char *const requested = std::getenv("RN_WEBOS_HEAP_DIR");
    if (requested != nullptr && *requested != '\0') {
        return requested;
    }
    return "/tmp";
}

// One field out of /proc/self/status, in kB, or -1 when the kernel does not offer it.
//
// Self rather than <pid>: the point of this whole file is that the JavaScript figures and
// the kernel figures describe the same instant, and an external reader cannot have that.
// VmSwap in particular is absent on some kernels and was 0 for every sample ever taken on a
// uh6100 - which is worth logging as a fact rather than assuming, because "RSS fell" and
// "RSS fell because the pages went to swap" are different findings.
long procStatusKb(const char *field) {
    std::FILE *const status = std::fopen("/proc/self/status", "r");
    if (status == nullptr) {
        return -1;
    }
    const size_t length = std::strlen(field);
    char line[256];
    long value = -1;
    while (std::fgets(line, sizeof(line), status) != nullptr) {
        if (std::strncmp(line, field, length) == 0 && line[length] == ':') {
            value = std::strtol(line + length + 1, nullptr, 10);
            break;
        }
    }
    std::fclose(status);
    return value;
}

// Sample number. Not a collection count: one collectGarbage on this Hades increments
// Hermes' own numCollections by four in an idle app and by a hundred under heavy churn -
// it collects until it converges - so seq is what makes a series countable, and
// numCollections is a figure the instrument has demonstrably changed.
int &sampleCount() {
    static int count = 0;
    return count;
}

}  // namespace

int heapLogIntervalMs() {
    static const int interval = readIntervalMs();
    return interval;
}

bool heapLogCollectsFirst() {
    static const bool collects = readCollectsFirst();
    return collects;
}

const std::vector<double> &heapSnapshotTimesMs() {
    static const std::vector<double> times = readSnapshotTimesMs();
    return times;
}

void sampleHeap(jsi::Runtime &runtime, const char *cause) {
    jsi::Instrumentation &instrumentation = runtime.instrumentation();

    // THE COLLECTION BEFORE THE READING IS THE POINT OF THIS FUNCTION. It looks like an
    // optimisation waiting to be removed. It is not.
    //
    // This build's GC is Hades - HERMESVM_GC_HADES, in both the host and the television
    // Hermes - and Hades is CONCURRENT: the old generation is collected on a background
    // thread while JavaScript keeps running, and garbage stays counted in allocatedBytes
    // until that thread gets to it. Sampling without forcing a collection therefore
    // measures the collector's LAG, not the live set. Two runs of identical code sampled a
    // second apart give different answers depending on where in a background sweep the
    // sample landed, and the difference is easily tens of megabytes - which is the same
    // order as the effect being looked for.
    //
    // That is not a hypothetical. It is exactly how #72 came to be filed on a rise that
    // then turned over and gave 20 MB back, and how the same workload measured three times
    // in one session told three different stories. With the collect here, allocatedBytes is
    // the LIVE SET after a full collection - a number that means "JavaScript is still
    // holding this" and nothing else, and which is flat for a workload that merely churns.
    //
    // What it costs, and why that is the right trade: a forced full collection perturbs the
    // process it measures. The app pauses, and heapSize afterwards reflects a heap that has
    // just been swept rather than one running freely, so `heapLog` cannot be used to observe
    // the GC's own policy - the sawtooth of #73 is exactly what this flattens out. It is an
    // instrument for the RETENTION question.
    //
    // For the POLICY question - which is what a sweep of OccupancyTarget or
    // ShouldReleaseUnused asks, and what #73 is actually about - `heapLog=1000,nocollect`
    // turns it off, and then heapSize and vmRssKb are the readings that mean something
    // while allocatedBytes means "what the concurrent collector has got round to so far".
    // The collectMs column is 0 in that mode, which is how a series says which instrument
    // it came from without anyone having to remember.
    double collectMs = 0;
    if (heapLogCollectsFirst()) {
        const auto beforeCollect = std::chrono::steady_clock::now();
        instrumentation.collectGarbage(cause);
        collectMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - beforeCollect)
                            .count();
    }

    // false: the expensive figure is mallocSizeEstimate, which walks every cell to add up
    // the native memory hanging off it. That walk is O(heap) on top of the collection above
    // and would make a one-second interval untenable on a television. Nothing here needs it
    // - the native question is answered by VmRSS minus heapSize, from the same line.
    std::unordered_map<std::string, int64_t> info = instrumentation.getHeapInfo(false);

    const int sequence = ++sampleCount();

    // key=value, space separated, one sample per line, because this is fed to a script
    // rather than read. `[heap]` matches the prefix every other diagnostic in this port
    // uses, so one grep separates it from the console output it shares a file with.
    //
    // Units: everything Hermes reports is BYTES, everything from /proc is kB and says kb in
    // its name. Milliseconds are milliseconds since process start, the same clock
    // [startup] uses, so a sample can be lined up against the first frame.
    std::string line = "[heap]";
    char field[128];
    std::snprintf(field, sizeof(field), " ms=%.0f seq=%d cause=%s collectMs=%.2f",
                  millisecondsSinceStart(), sequence, cause, collectMs);
    line += field;

    // The four that answer the question, in a fixed order and always present even if a
    // future Hermes stops reporting one - a column that silently disappears breaks a parser
    // in a way that is very hard to see. Hermes prefixes every key with "hermes_"; the
    // prefix is stripped here because it is the same on every key and adds nothing to a
    // file that already says [heap].
    static const char *const kLeading[] = {"allocatedBytes", "heapSize", "totalAllocatedBytes",
                                           "numCollections"};
    for (const char *const name : kLeading) {
        const auto found = info.find(std::string("hermes_") + name);
        std::snprintf(field, sizeof(field), " %s=%lld", name,
                      found == info.end() ? -1LL
                                          : static_cast<long long>(found->second));
        line += field;
        if (found != info.end()) {
            info.erase(found);
        }
    }

    // Then everything else this Hermes carries, sorted so the columns are stable from
    // sample to sample and from build to build - an unordered_map's order is not. What is
    // in here depends on how Hermes was configured: va, externalBytes, peakAllocatedBytes,
    // peakLiveAfterGC, numMarkStackOverflows always; the per-generation full_/yg_ timings;
    // and in a debug build a dozen object counts that a release build does not have. Rather
    // than name them, log whatever is offered - the next Hermes may add one.
    const std::map<std::string, int64_t> sorted(info.begin(), info.end());
    for (const auto &entry : sorted) {
        const char *name = entry.first.c_str();
        if (entry.first.rfind("hermes_", 0) == 0) {
            name += 7;
        }
        std::snprintf(field, sizeof(field), " %s=%lld", name,
                      static_cast<long long>(entry.second));
        line += field;
    }

    // And the kernel's side of the same instant. VmRSS is what every earlier measurement in
    // this port reported; VmData is where the Hermes segments show up, moving in 4 MB steps
    // roughly 1:1 with RSS; VmSwap says whether a fall in RSS was a release or a page-out.
    std::snprintf(field, sizeof(field), " vmRssKb=%ld vmDataKb=%ld vmSwapKb=%ld\n",
                  procStatusKb("VmRSS"), procStatusKb("VmData"), procStatusKb("VmSwap"));
    line += field;

    // One fwrite of one assembled line, rather than a dozen fprintfs. stderr is unbuffered
    // in this process - app/main.cpp sets _IONBF - and on a television it is a file on
    // tmpfs shared with glog and with every console.log the app makes, so a sample built up
    // by parts could be interleaved with another writer's output and arrive as two half
    // lines that no parser can put back together.
    std::fwrite(line.data(), 1, line.size(), stderr);
}

void collectOnSignal(jsi::Runtime &runtime, const char *cause) {
    jsi::Instrumentation &instrumentation = runtime.instrumentation();

    // Two getHeapInfo calls around one collection. The `false` is the same trade sampleHeap
    // makes: mallocSizeEstimate walks every cell, and this runs at a moment - the app going
    // to the background - when the viewer is already waiting for something else to happen.
    const std::unordered_map<std::string, int64_t> before = instrumentation.getHeapInfo(false);
    const long rssBeforeKb = procStatusKb("VmRSS");
    const auto started = std::chrono::steady_clock::now();
    instrumentation.collectGarbage(cause);
    const double collectMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                    .count();
    const std::unordered_map<std::string, int64_t> after = instrumentation.getHeapInfo(false);

    const auto read = [](const std::unordered_map<std::string, int64_t> &info,
                         const char *name) -> long long {
        const auto found = info.find(std::string("hermes_") + name);
        return found == info.end() ? -1LL : static_cast<long long>(found->second);
    };

    // Before AND after, both figures, on one line. A collection that recovered nothing and a
    // collection that never ran look identical from a single reading, and the difference
    // decides whether this signal is worth having at all - which is a question the device
    // sweep still has to answer, and cannot if the log only says "collected".
    fprintf(stderr,
            "[heap] collect cause=%s collectMs=%.2f allocatedBytes=%lld->%lld "
            "heapSize=%lld->%lld vmRssKb=%ld->%ld\n",
            cause, collectMs, read(before, "allocatedBytes"), read(after, "allocatedBytes"),
            read(before, "heapSize"), read(after, "heapSize"), rssBeforeKb,
            procStatusKb("VmRSS"));
}

void writeHeapSnapshot(jsi::Runtime &runtime, double requestedAtMs) {
    char path[512];
    std::snprintf(path, sizeof(path), "%s/heap-%d-%.0fms.heapsnapshot",
                  snapshotDirectory().c_str(), static_cast<int>(getpid()), requestedAtMs);

    try {
        // Hermes collects before it walks, so this figure is a live set for the same reason
        // sampleHeap's is.
        runtime.instrumentation().createSnapshotToFile(path);
    } catch (const std::exception &failure) {
        // A Hermes built without HERMES_MEMORY_INSTRUMENTATION still LINKS this method -
        // the virtual is always present - and throws std::logic_error from its body:
        // "Cannot create heap snapshots if Hermes isn't built with memory instrumentation."
        // Not a jsi::JSINativeException, so nothing in React Native's JSI machinery
        // translates it and nothing above would catch it; an uncaught std::logic_error out
        // of a timer callback is std::terminate, which on a television is a fault dialog in
        // front of a viewer. Hence std::exception, which covers both that and the
        // std::system_error a read-only directory produces.
        //
        // Saying so and carrying on is the whole contract: the run that asked for a
        // snapshot still produces its heapLog series, and the log says why there is no file
        // rather than leaving somebody to look for one.
        fprintf(stderr, "[heap] snapshot %s NOT written: %s\n", path, failure.what());
        return;
    }

    // The size, because it is not incidental: this file was just written to tmpfs on a set
    // with ~120 MB free, and it counts against the very memory being measured. Also the
    // cheapest confirmation that the path is real and non-empty.
    struct stat written {};
    const long long bytes = stat(path, &written) == 0 ? static_cast<long long>(written.st_size)
                                                      : -1;
    fprintf(stderr, "[heap] snapshot ms=%.0f bytes=%lld path=%s\n", millisecondsSinceStart(),
            bytes, path);
}

}  // namespace facebook::react::webos
