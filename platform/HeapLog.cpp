#include "HeapLog.h"

#include "ImageStageCounters.h"
#include "JSRuntimeFactory.h"
#include "Startup.h"

#include <glog/logging.h>

#include <jsi/instrumentation.h>
#include <jsi/jsi.h>

#include <sys/stat.h>
#include <unistd.h>

// mallinfo/mallinfo2 live here, and only glibc has them. mallinfo2 is glibc >= 2.33; the
// webOS NDK's is 2.12, so the television compiles the older one. __GLIBC_PREREQ itself
// comes from glibc's features.h, hence the second half of the guard - a libc that is not
// glibc must not be asked whether it is a new enough glibc.
#if defined(__GLIBC__)
#include <malloc.h>
#if defined(__GLIBC_PREREQ) && __GLIBC_PREREQ(2, 33)
#define RN_WEBOS_HAVE_MALLINFO2 1
#endif
// malloc_info(0, FILE*) is glibc >= 2.10 and dumps EVERY arena as XML, which is the whole
// reason it is here: mallinfo on an old glibc answers for the main arena only, and the
// image decode pool allocates from thread arenas that are therefore invisible to it. The
// television's 2.12 has it. See mallocInfoDocument below.
#if defined(__GLIBC_PREREQ) && __GLIBC_PREREQ(2, 10)
#define RN_WEBOS_HAVE_MALLOC_INFO 1
#endif
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iomanip>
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

// What the C ALLOCATOR thinks it is holding, in bytes, or -1 for every field where the
// libc does not offer the question.
//
// vmRssKb minus heapSize - the native residue this whole file exists to expose - says that
// something outside Hermes is holding pages. It cannot say WHOSE they are, and the two
// answers want opposite fixes:
//
//   uordblks rising with the residue      the program asked for those bytes and has not
//                                         given them back: RETENTION, a leak to be found
//   uordblks flat, arena or hblkhd rising the program's live total is unchanged and the
//                                         allocator is sitting on free space it has not
//                                         returned to the kernel: FRAGMENTATION or trim
//                                         policy, and not a leak at all
//
// fordblks is the free half of the same books, so uordblks + fordblks should stay close to
// arena; a series where it does not is a sign the numbers wrapped (below) rather than a
// discovery.
//
// THE WRAP. mallinfo2 reports size_t and is exact. Plain mallinfo's fields are `int`, so
// every one of them wraps past 2 GB and a very large arena reads as a negative number or a
// small positive one. A webOS television is 32-bit with well under 2 GB to give a single
// process, so the old struct is believable there - but a value near 2^31 on that path
// should be read as suspect rather than as a finding. Both are widened to int64_t on the
// way out so the log's columns do not change type with the build.
struct MallocAccounting {
    long long arena = -1;     // bytes obtained from the system by brk, across normal arenas
    long long uordblks = -1;  // bytes in use by the program
    long long fordblks = -1;  // bytes free inside those arenas
    long long hblkhd = -1;    // bytes in mmap'ed regions, which are outside arena entirely
};

// COST, and why this is called from exactly one place: mallinfo takes the arena locks and
// walks the bin structure of every arena, which is not free and briefly blocks every other
// thread that wants to allocate. At the sampler's rate - at most a few times a second -
// that is irrelevant. It would not be on an allocation path, so this must not be called
// from one: the sampler is its only caller and should stay so.
MallocAccounting mallocAccounting() {
    MallocAccounting accounting;
#if defined(__GLIBC__)
#if defined(RN_WEBOS_HAVE_MALLINFO2)
    const struct mallinfo2 info = mallinfo2();  // size_t fields, exact
#else
    const struct mallinfo info = mallinfo();  // int fields - see THE WRAP above
#endif
    accounting.arena = static_cast<long long>(info.arena);
    accounting.uordblks = static_cast<long long>(info.uordblks);
    accounting.fordblks = static_cast<long long>(info.fordblks);
    accounting.hblkhd = static_cast<long long>(info.hblkhd);
#endif
    // Anything that is not glibc leaves all four at -1, the same way procStatusKb reports a
    // field the kernel does not have. The keys are emitted either way - see sampleHeap -
    // because a column that vanishes mid-series breaks a parser in a way nobody notices
    // until the plot is already wrong.
    return accounting;
}

// WHAT mallinfo MAY NOT BE TELLING US, and how to find out on the device rather than by
// reading a changelog.
//
// glibc serves threads from separate ARENAS - the main one grown with brk, the rest
// mmap'ed, one per contending thread up to eight times the core count. The image decode
// pool is exactly such a set of threads, so a decode backlog holding compressed payloads
// and decoded QImages would allocate largely OUTSIDE the main arena. On older glibc,
// mallinfo() reports the MAIN ARENA ONLY: the loop over `ar_ptr` that adds the others up
// arrived later, and the television's libc is 2.12. If that is what it does there, every
// malloc* figure on this line is blind to precisely the memory being hunted, and would sit
// reassuringly flat while a hundred megabytes accumulated a thread away.
//
// That is a claim about one device's libc, and it is settled by MEASURING it: malloc_info
// walks every arena on every glibc that has it, so mallocSystemCurrent (its aggregate) next
// to mallocArena (mallinfo's) on the same line says, on the actual set, whether the two
// agree. Equal-ish with one arena means mallinfo is fine and nothing here matters; a
// systemCurrent several times the arena, with mallocArenaCount > 1, means mallinfo is
// main-arena-only on that libc and only these columns can see the pool's memory.
struct MallocArenaTotals {
    long long arenas = -1;         // <heap nr="..."> elements: how many arenas exist
    long long systemCurrent = -1;  // aggregate <system type="current">, bytes from the kernel
    long long totalRest = -1;      // aggregate <total type="rest">, bytes free in all bins
    long long totalMmap = -1;      // aggregate <total type="mmap">, bytes in mmap'ed chunks
};

// The XML, or an empty string on a libc that cannot produce it. open_memstream rather than
// a temporary file: this runs once a second on a television whose /tmp is RAM, and a file
// there would add to the number being measured - the same argument heapDir exists for.
std::string mallocInfoDocument() {
#if defined(RN_WEBOS_HAVE_MALLOC_INFO)
    char *buffer = nullptr;
    size_t size = 0;
    FILE *stream = open_memstream(&buffer, &size);
    if (stream == nullptr) {
        return std::string();
    }
    // Qualified, because sampleHeap has a local called malloc_info and this file would
    // otherwise compile differently depending on where the call sits.
    ::malloc_info(0, stream);
    std::fclose(stream);  // required before `buffer` and `size` are valid
    std::string xml(buffer == nullptr ? "" : buffer, buffer == nullptr ? 0 : size);
    std::free(buffer);
    return xml;
#else
    return std::string();
#endif
}

// The number in `attribute` at or after `from`, or -1. Deliberately a text scan and not a
// parser: this is glibc's own fixed output, it is a few kilobytes, and pulling in an XML
// parser to read four integers out of it would be the larger cost by far.
long long numberAfter(const std::string &xml, size_t from, const char *attribute) {
    const size_t at = xml.find(attribute, from);
    if (at == std::string::npos) {
        return -1;
    }
    return std::strtoll(xml.c_str() + at + std::strlen(attribute), nullptr, 10);
}

// The LAST occurrence of an element, which is how the aggregates are found: malloc_info
// prints one block per arena and then repeats the same element names once more, outside
// every <heap>, for the whole process. The final <system type="current"> is therefore the
// total and the ones before it are per-arena.
long long lastElementNumber(const std::string &xml, const char *element,
                            const char *attribute) {
    const size_t at = xml.rfind(element);
    if (at == std::string::npos) {
        return -1;
    }
    return numberAfter(xml, at, attribute);
}

MallocArenaTotals parseMallocInfo(const std::string &xml) {
    MallocArenaTotals totals;
    if (xml.empty()) {
        return totals;  // all -1, like mallocAccounting on a libc that cannot answer
    }
    long long arenas = 0;
    for (size_t at = xml.find("<heap nr="); at != std::string::npos;
         at = xml.find("<heap nr=", at + 1)) {
        ++arenas;
    }
    totals.arenas = arenas;
    totals.systemCurrent = lastElementNumber(xml, "<system type=\"current\"", "size=\"");
    totals.totalRest = lastElementNumber(xml, "<total type=\"rest\"", "size=\"");
    totals.totalMmap = lastElementNumber(xml, "<total type=\"mmap\"", "size=\"");
    return totals;
}

// One XML dump every this many samples. At the usual one sample a second that is once a
// minute, which is the rate this is for: the four parsed figures are on EVERY sample line
// and answer the question above on their own, while the document itself is only wanted
// occasionally, to see the per-arena split and the bin histogram behind them.
//
// Not every sample, because it is bulky and the log rotates at 512 KB keeping one
// generation - a dump a second would push the samples it exists to explain out of the file.
constexpr int kMallocInfoEverySamples = 60;

// The document, every line prefixed so one grep finds it and no line of it can be mistaken
// for a sample. `[mallocinfo]` and not `[heap] ...`, because tools/heap-analyse/analyse.py
// treats every `[heap]` line carrying a seq= as a sample to parse, and this block carries a
// seq= on purpose - to say which sample it belongs beside.
//
// The per-bin <size .../> and <unsorted .../> entries are dropped: they are the bulk of the
// document, they are a histogram nothing here reads, and the count of what was dropped is
// on the header line so their absence is stated rather than silent. Everything structural -
// the heaps, the totals, the system and aspace figures - is kept verbatim.
void writeMallocInfo(const std::string &xml, int sequence, double ms,
                     const MallocArenaTotals &totals) {
    if (xml.empty()) {
        return;
    }
    std::string block;
    block.reserve(xml.size() + 512);
    char header[224];
    long long elided = 0;
    std::string body;
    size_t at = 0;
    while (at < xml.size()) {
        size_t end = xml.find('\n', at);
        if (end == std::string::npos) {
            end = xml.size();
        }
        const std::string entry = xml.substr(at, end - at);
        at = end + 1;
        if (entry.empty()) {
            continue;
        }
        // The bin entries are indented by two spaces inside <sizes>, so the comparison
        // starts past the indent. "<size " with the space, not "<sizes>": the wrapper stays
        // so the block is still well-formed XML and can be handed to anything that reads it.
        const size_t text = entry.find_first_not_of(" \t");
        if (text != std::string::npos &&
            (entry.compare(text, 6, "<size ") == 0 ||
             entry.compare(text, 10, "<unsorted ") == 0)) {
            ++elided;
            continue;
        }
        body += "[mallocinfo] ";
        body += entry;
        body += '\n';
    }
    std::snprintf(header, sizeof(header),
                  "[mallocinfo] seq=%d ms=%.0f arenas=%lld systemCurrent=%lld"
                  " totalRest=%lld totalMmap=%lld elidedSizeLines=%lld\n",
                  sequence, ms, totals.arenas, totals.systemCurrent, totals.totalRest,
                  totals.totalMmap, elided);
    block += header;
    block += body;
    // One write for the whole block, for the reason the sample line is one write: stderr is
    // shared with glog and with every console.log the app makes.
    std::fwrite(block.data(), 1, block.size(), stderr);
}

// Sample number. Not a collection count: one collectGarbage on this Hades increments
// Hermes' own numCollections by four in an idle app and by a hundred under heavy churn -
// it collects until it converges - so seq is what makes a series countable, and
// numCollections is a figure the instrument has demonstrably changed.
int &sampleCount() {
    static int count = 0;
    return count;
}

// One figure out of a getHeapInfo map, or -1 when this Hermes does not report it. Hermes
// prefixes every key with "hermes_"; every caller here wants the unprefixed name.
long long heapField(const std::unordered_map<std::string, int64_t> &info, const char *name) {
    const auto found = info.find(std::string("hermes_") + name);
    return found == info.end() ? -1LL : static_cast<long long>(found->second);
}

// One collection, timed, with the before and after figures on one line. Shared by the
// pressure/background signal and by the watcher below, because the pair of readings IS the
// record - a collection that recovered nothing and a collection that never ran look
// identical from a single number, and that difference is the whole question about whether
// collecting at this moment was worth anything.
struct CollectionResult {
    long long allocatedBefore = -1;
    long long allocatedAfter = -1;
    long long heapBefore = -1;
    long long heapAfter = -1;
    double collectMs = 0;
};

CollectionResult performCollection(jsi::Runtime &runtime, const char *cause, const char *extra) {
    jsi::Instrumentation &instrumentation = runtime.instrumentation();

    // Two getHeapInfo calls around one collection. The `false` is the same trade sampleHeap
    // makes: mallocSizeEstimate walks every cell, and this runs at moments - the app going
    // to the background, or a frame the watcher chose - when nobody is waiting for a heap
    // census.
    const std::unordered_map<std::string, int64_t> before = instrumentation.getHeapInfo(false);
    const long rssBeforeKb = procStatusKb("VmRSS");
    const auto started = std::chrono::steady_clock::now();
    instrumentation.collectGarbage(cause);
    const double collectMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                    .count();
    const std::unordered_map<std::string, int64_t> after = instrumentation.getHeapInfo(false);

    CollectionResult result;
    result.allocatedBefore = heapField(before, "allocatedBytes");
    result.allocatedAfter = heapField(after, "allocatedBytes");
    result.heapBefore = heapField(before, "heapSize");
    result.heapAfter = heapField(after, "heapSize");
    result.collectMs = collectMs;

    // Assembled with snprintf and then logged, rather than streamed. This is a key=value
    // line a script reads (tools/heap-analyse/analyse.py counts it), and every column's
    // width is part of that contract - ms to the millisecond, collectMs to two places - so
    // the format string stays the place those are stated.
    // 512, sized rather than guessed: the fixed text and the numbers come to a little
    // over 200 bytes at their widest, and `extra` is watchHeap's own 192-byte buffer.
    char collected[512];
    std::snprintf(collected, sizeof(collected),
                  "[heap] collect ms=%.0f cause=%s collectMs=%.2f allocatedBytes=%lld->%lld "
                  "heapSize=%lld->%lld vmRssKb=%ld->%ld%s",
                  millisecondsSinceStart(), cause, collectMs, result.allocatedBefore,
                  result.allocatedAfter, result.heapBefore, result.heapAfter, rssBeforeKb,
                  procStatusKb("VmRSS"), extra);
    VLOG(1) << collected;
    return result;
}

// THE FOUR NUMBERS THE WATCHER IS, AND WHY EACH IS THAT NUMBER.
//
// Every one of them is a defence against a way this feature could be worse than not having
// it. They are stated here rather than at the point of use because they are only meaningful
// against each other.
//
// kCheckIntervalMs = 5000. What it costs to LOOK: getHeapInfo builds an
// unordered_map<std::string,int64_t> of a dozen-odd entries, so the instrument that asks
// "am I bloated" allocates, and asking every frame would be a garbage source of its own.
// Five seconds against a measured worst case of 17.68 MB/min is 1.5 MB of growth unnoticed,
// which is nothing next to the budget below. The latency of NOTICING is not the quantity
// that matters here; the growth being bounded at all is.
//
// kCollectGapMs = 15000. What it costs to ACT, and the number this whole design turns on. A
// full collection was expected to cost 10-16 ms on a uh6100 and MEASURED 18.0, 28.4 and
// 24.1 ms there under an animated layout, against 10.0-10.2 ms for the one the background
// signal takes on an app that has just started. Take 28 ms as the worst case: one per 15 s
// is 0.19% of wall clock, and at the 25 fps that workload got - a 39 ms frame - it is
// most of one frame dropped every 15 s, one frame in roughly 375. Against that, 15 s at the
// 17.68 MB/min of #73 would bound the sawtooth's amplitude at about 4.4 MB above the budget,
// a thirtieth of what the set had free. A shorter gap buys a tighter bound at a linear cost
// in frames; a longer one stops bounding anything an operator would notice.
//
// kBudgetFraction = 1/4 of the CEILING, clamped to [4 MB, 32 MB]. Not a byte count, because
// the ceiling is now derived from the machine (platform/JSRuntimeFactory.cpp: half of
// available, floor 16 MB, cap 256 MB) and a constant that is right on a uh6100 - which
// derives 32 MB, so a budget of 8 MB - would be a quarter of the whole heap on a set under
// pressure and an irrelevance on a desktop. A quarter says: a heap may carry garbage worth a
// quarter of everything it is ever allowed, and no more. The clamps stop the rule from
// asking a 16 MB heap to run with 4 MB of slack it needs, and from letting a 256 MB desktop
// ceiling licence 64 MB of banked garbage.
//
// kIdleAllocationBytes = 1 MB per check. THE IDLE GATE, and the cheapest of the four to get
// wrong: an app sitting on a menu with a large heap and a flat allocatedBytes needs no
// collection however large that heap is, because nothing is producing garbage and the next
// allocation will reuse the space. The measured idle runs were flat TO THE KILOBYTE over
// 120 s, and the workload that is the target allocates over a hundred megabytes a second, so
// there are three orders of magnitude between the two cases and the threshold's exact value
// is not delicate. totalAllocatedBytes is the field to read for this - it is cumulative and
// monotonic, so it says "JavaScript did work" independently of what the collector has got
// round to, which allocatedBytes on a concurrent Hades does not.
constexpr int kCheckIntervalMs = 5000;
constexpr int kCollectGapMs = 15000;
constexpr long long kBudgetFloorBytes = 4LL << 20;
constexpr long long kBudgetCapBytes = 32LL << 20;
constexpr long long kIdleAllocationBytes = 1LL << 20;
// Three doublings: 15 s, 30 s, 60 s, 120 s. Past two minutes the watcher has established
// that this app's live set really is that big and there is nothing left for it to recover;
// it keeps checking, because a live set can shrink again, but it stops paying frames to
// find out.
constexpr int kMaxBackOffDoublings = 3;

struct WatchSettings {
    // OFF unless asked for, and that is a measurement rather than caution. The condition it
    // guards against - #73's 17.68 MB/min - could not be reproduced on a uh6100 with this
    // build: heapSize sat at 8 388 608 bytes from the first sample to the last in every arm,
    // including with the ceiling forced back to the old 256 MB and OccupancyTarget forced to
    // 0.25. So the watcher is a cheap, correct guard against something nobody can currently
    // produce, and default-on would have every app paying a getHeapInfo every five seconds
    // forever for it. `heapWatch=on` arms it for whoever next reproduces that growth - which
    // is the run that would decide the budget fraction, since that number is still a guess.
    bool enabled = false;
    int checkMs = kCheckIntervalMs;
    long long budgetBytes = 0;
    int gapMs = kCollectGapMs;
    bool overridden = false;
};

// `heapWatch=off`, `heapWatch=5000`, `heapWatch=5000,8`, `heapWatch=5000,8,15000`.
//
// Read once and cached, for readIntervalMs' reason: a feature that could be turned on
// halfway through a run would produce a measurement with a hole in it. The comma fields are
// there because the two knobs that decide whether this trade is worth taking cannot be
// chosen from a desktop - the host has thirty times a television's memory and three times
// its frame rate - so they have to be sweepable on the set, which means settable on the set.
WatchSettings readWatchSettings() {
    WatchSettings settings;

    // The budget, before any override: a quarter of the ceiling the machine's own memory
    // produced, held inside the clamps above.
    settings.budgetBytes =
            std::min(std::max(static_cast<long long>(heapConfiguration().maxHeapBytes) / 4,
                              kBudgetFloorBytes),
                     kBudgetCapBytes);

    const char *const requested = std::getenv("RN_WEBOS_HEAP_WATCH");
    if (requested == nullptr || *requested == '\0') {
        return settings;
    }
    if (std::strcmp(requested, "0") == 0 || std::strcmp(requested, "false") == 0 ||
        std::strcmp(requested, "off") == 0) {
        settings.enabled = false;
        return settings;
    }
    // Anything else asked for it, so arm it; the interval parse below only refines how often.
    settings.enabled = true;

    // "on"/"true"/"1" - the spelling every other switch in this port uses - means the
    // defaults, not a check every millisecond. Same trap readIntervalMs guards against.
    const char *cursor = requested;
    char *end = nullptr;
    const long checkMs = std::strtol(cursor, &end, 10);
    if (end != cursor && checkMs >= 250) {
        settings.checkMs = static_cast<int>(std::min(checkMs, 3600000L));
        settings.overridden = true;
    }
    const char *comma = std::strchr(requested, ',');
    if (comma != nullptr) {
        const long budgetMb = std::strtol(comma + 1, nullptr, 10);
        if (budgetMb > 0) {
            settings.budgetBytes = static_cast<long long>(budgetMb) << 20;
            settings.overridden = true;
        }
        const char *second = std::strchr(comma + 1, ',');
        if (second != nullptr) {
            const long gapMs = std::strtol(second + 1, nullptr, 10);
            if (gapMs >= 0) {
                settings.gapMs = static_cast<int>(std::min(gapMs, 3600000L));
                settings.overridden = true;
            }
        }
    }
    return settings;
}

const WatchSettings &watchSettings() {
    static const WatchSettings settings = readWatchSettings();
    return settings;
}

struct WatchState {
    bool started = false;
    std::chrono::steady_clock::time_point lastCheck{};
    std::chrono::steady_clock::time_point lastCollect{};
    // Cumulative bytes ever allocated, at the previous check. The idle gate's input.
    long long previousTotalAllocated = -1;
    // allocatedBytes read immediately after the watcher's own last collection, which is the
    // only moment this process ever knows the LIVE SET: at any other instant allocatedBytes
    // is the live set plus whatever the concurrent collector has not reached. -1 until the
    // first collection, and the estimate below is deliberately conservative until then.
    long long liveSetBytes = -1;
    int consecutiveFailures = 0;
};

WatchState &watchState() {
    static WatchState state;
    return state;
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
    std::snprintf(field, sizeof(field), " vmRssKb=%ld vmDataKb=%ld vmSwapKb=%ld",
                  procStatusKb("VmRSS"), procStatusKb("VmData"), procStatusKb("VmSwap"));
    line += field;

    // And the allocator's own books for that same instant, which is what tells a retained
    // byte from a merely un-returned one. See mallocAccounting above for the reading and
    // for why it is called here and nowhere else. Its own buffer because four 64-bit
    // decimals with their keys do not fit in `field`.
    const MallocAccounting malloc_info = mallocAccounting();
    char mallocFields[192];
    std::snprintf(mallocFields, sizeof(mallocFields),
                  " mallocArena=%lld mallocUordblks=%lld mallocFordblks=%lld"
                  " mallocHblkhd=%lld",
                  malloc_info.arena, malloc_info.uordblks, malloc_info.fordblks,
                  malloc_info.hblkhd);
    line += mallocFields;

    // And the same books read the OTHER way, across every arena rather than the main one.
    // On every sample rather than only on the dump, because the comparison against
    // mallocArena above is only worth anything if both are from the same instant - and
    // because a column that appears once a minute is not a column. See MallocArenaTotals.
    const std::string mallocInfoXml = mallocInfoDocument();
    const MallocArenaTotals arenaTotals = parseMallocInfo(mallocInfoXml);
    char arenaFields[192];
    std::snprintf(arenaFields, sizeof(arenaFields),
                  " mallocArenaCount=%lld mallocSystemCurrent=%lld mallocTotalRest=%lld"
                  " mallocTotalMmap=%lld",
                  arenaTotals.arenas, arenaTotals.systemCurrent, arenaTotals.totalRest,
                  arenaTotals.totalMmap);
    line += arenaFields;

    // The image loader's stages, in pairs, plus three standalone tallies (imgReqDeduped,
    // imgReqAborted, imgReqCancelledQueued - #46's de-dup and cancellation, and #74's
    // never-sent cancellation, none paired with anything) and the queue depth gauge
    // (imgReqQueued, alongside imgCacheEntries/imgCacheBytes). Which stage a difference
    // opens up in is the whole reading - see platform/ImageStageCounters.h for the table,
    // and tools/heap-analyse/analyse.py for the verdict it produces. Twelve relaxed loads,
    // so this costs about as much as the snprintf that formats them.
    const ImageStageCounts images = imageStageCounts();
    // 400 was sized for the previous ten fields (worst case ~355 bytes at 20 digits
    // apiece). Twelve fields at the same worst case - each "name=" plus up to 20 digits
    // plus a leading space, names counted below - is:
    //   imgReqStarted= (14) imgReqFinished= (16) imgDecodeQueued= (17) imgDecodeDone= (15)
    //   imgEventPosted= (16) imgEventRun= (13) imgReqDeduped= (14) imgReqAborted= (15)
    //   imgReqCancelledQueued= (23) imgCacheEntries= (17) imgCacheBytes= (15)
    //   imgReqQueued= (14)
    // = 189 bytes of names, + 12 leading spaces + 12*20 digits + trailing '\n' + NUL
    // = 189 + 12 + 240 + 1 + 1 = 443. Rounded up past that, not guessed: 480.
    char imageFields[480];
    std::snprintf(imageFields, sizeof(imageFields),
                  " imgReqStarted=%lld imgReqFinished=%lld imgDecodeQueued=%lld"
                  " imgDecodeDone=%lld imgEventPosted=%lld imgEventRun=%lld"
                  " imgReqDeduped=%lld imgReqAborted=%lld imgReqCancelledQueued=%lld"
                  " imgCacheEntries=%lld imgCacheBytes=%lld imgReqQueued=%lld\n",
                  images.reqStarted, images.reqFinished, images.decodeQueued,
                  images.decodeDone, images.eventPosted, images.eventRun,
                  images.reqDeduped, images.reqAborted, images.reqCancelledQueued,
                  images.cacheEntries, images.cacheBytes, images.reqQueued);
    line += imageFields;

    // One log call for one assembled line, rather than a dozen. The line shares its
    // destination with every console.log the app makes and with the rest of glog, so a
    // sample built up by parts could be interleaved with another writer's output and arrive
    // as two half lines that no parser can put back together; glog emits a message in a
    // single write under its own lock, which is the property this needs.
    //
    // The trailing newline the last field carries is dropped: glog ends its own lines, and
    // the sink in compat/glog_init.cpp is handed the message without one.
    if (!line.empty() && line.back() == '\n') {
        line.pop_back();
    }
    VLOG(1) << line;

    // And, occasionally, the document those four aggregates were read out of - after the
    // sample, so the sample line is still the first thing under a given seq.
    if (sequence % kMallocInfoEverySamples == 1) {
        writeMallocInfo(mallocInfoXml, sequence, millisecondsSinceStart(), arenaTotals);
    }
}

void collectOnSignal(jsi::Runtime &runtime, const char *cause) {
    performCollection(runtime, cause, "");
}

void heapLogArmVerbosity() {
    // Once, and only ever upwards. The three readers below are the cached ones every other
    // caller goes through, so this asks the same question the instrument itself asks and
    // cannot drift from it - and asking it here is also what fixes the environment before
    // the first sample, since they cache on first use.
    //
    // The reasoning for raising FLAGS_v at all is in HeapLog.h.
    static const bool armed = []() {
        const bool wanted = heapLogIntervalMs() > 0 || !heapSnapshotTimesMs().empty() ||
                            watchSettings().enabled;
        if (wanted && FLAGS_v < 1) {
            FLAGS_v = 1;
        }
        return wanted;
    }();
    (void)armed;
}

bool heapWatchEnabled() {
    return watchSettings().enabled;
}

void logHeapWatchConfiguration() {
    const WatchSettings &settings = watchSettings();
    if (!settings.enabled) {
        VLOG(1) << "[heap] watch off; nothing will collect but pressure and background";
        return;
    }
    VLOG(1) << "[heap] watch every " << settings.checkMs << " ms, budget "
            << settings.budgetBytes << " B of a " << heapConfiguration().maxHeapBytes
            << " B ceiling, at most one collection per " << settings.gapMs << " ms"
            << (settings.overridden ? " (overridden)" : "");
}

void watchHeap(jsi::Runtime &runtime) {
    const WatchSettings &settings = watchSettings();
    if (!settings.enabled) {
        return;
    }

    // Everything above this line is one predictable branch and everything below it happens on
    // one frame in three hundred. This runs from ReactHost::tick, so it is on the hot path
    // sixty times a second and the cost of merely HAVING the watcher has to round to nothing.
    WatchState &state = watchState();
    const auto now = std::chrono::steady_clock::now();
    if (!state.started) {
        state.started = true;
        state.lastCheck = now;
        // Not the epoch: the first collection is held off for one full gap. Startup is the
        // one moment when a large heap is expected and legitimate - the bundle has just been
        // evaluated - and collecting into the first frames is exactly where a dropped frame
        // is most visible.
        state.lastCollect = now;
        return;
    }
    if (now - state.lastCheck < std::chrono::milliseconds(settings.checkMs)) {
        return;
    }
    state.lastCheck = now;

    const std::unordered_map<std::string, int64_t> info =
            runtime.instrumentation().getHeapInfo(false);
    const long long heapSize = heapField(info, "heapSize");
    const long long allocated = heapField(info, "allocatedBytes");
    const long long totalAllocated = heapField(info, "totalAllocatedBytes");
    if (heapSize < 0 || allocated < 0) {
        // A Hermes that does not report the two figures the rule is made of. Nothing to
        // decide with, so decide nothing rather than collect blindly.
        return;
    }

    // THE IDLE GATE. See kIdleAllocationBytes.
    const long long allocatedSince =
            (totalAllocated < 0 || state.previousTotalAllocated < 0)
                    ? -1
                    : totalAllocated - state.previousTotalAllocated;
    state.previousTotalAllocated = totalAllocated;
    if (allocatedSince >= 0 && allocatedSince < kIdleAllocationBytes) {
        return;
    }

    // THE LIVE SET, ESTIMATED. heapSize minus allocatedBytes is not the banked garbage - on a
    // concurrent Hades, allocatedBytes at an arbitrary instant is the live set PLUS whatever
    // has not been swept yet, so that difference is free capacity and it is smallest exactly
    // when the garbage is worst. The live set is knowable only just after a collection, so
    // that is what is remembered; the min with the current reading keeps the estimate from
    // going stale high after the app drops a screen, and before the first collection the
    // reading itself is used, which OVERSTATES the live set and so understates the excess.
    // Erring that way means the watcher's first act is never a collection it did not need.
    const long long live =
            state.liveSetBytes >= 0 ? std::min(state.liveSetBytes, allocated) : allocated;
    const long long excess = heapSize - live;
    if (excess <= settings.budgetBytes) {
        return;
    }

    // THE RATE LIMIT, doubled per consecutive failure. See kCollectGapMs.
    const int gapMs = settings.gapMs << state.consecutiveFailures;
    if (now - state.lastCollect < std::chrono::milliseconds(gapMs)) {
        return;
    }

    char extra[192];
    std::snprintf(extra, sizeof(extra), " excess=%lld budget=%lld live=%lld gapMs=%d backoff=%d",
                  excess, settings.budgetBytes, live, gapMs, state.consecutiveFailures);
    const CollectionResult result = performCollection(runtime, "watch", extra);

    // From after the collection, not from before it: the gap is time the app gets to keep,
    // and a 16 ms collection charged to the previous frame should not also be charged to the
    // next interval.
    state.lastCollect = std::chrono::steady_clock::now();
    state.liveSetBytes = result.allocatedAfter;
    // previousTotalAllocated was already set from this check's reading, above, and is
    // deliberately not re-read here: the two getHeapInfo calls performCollection makes do
    // allocate, and charging the watcher's own instrumentation to the app would be the idle
    // gate measuring itself.

    // THE BACK-OFF. What was asked for was a smaller heap, so what is judged is the heap: if
    // collecting did not give back at least half a budget's worth of heapSize, the live set
    // really is that large - or these are segments Hermes means to keep - and collecting
    // again in fifteen seconds would buy the same nothing at the same price in frames.
    const long long recovered =
            (result.heapBefore >= 0 && result.heapAfter >= 0) ? result.heapBefore - result.heapAfter
                                                              : 0;
    if (recovered >= settings.budgetBytes / 2) {
        state.consecutiveFailures = 0;
    } else if (state.consecutiveFailures < kMaxBackOffDoublings) {
        ++state.consecutiveFailures;
    }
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
        VLOG(1) << "[heap] snapshot " << path << " NOT written: " << failure.what();
        return;
    }

    // The size, because it is not incidental: this file was just written to tmpfs on a set
    // with ~120 MB free, and it counts against the very memory being measured. Also the
    // cheapest confirmation that the path is real and non-empty.
    struct stat written {};
    const long long bytes = stat(path, &written) == 0 ? static_cast<long long>(written.st_size)
                                                      : -1;
    VLOG(1) << "[heap] snapshot ms=" << std::fixed << std::setprecision(0)
            << millisecondsSinceStart() << " bytes=" << bytes << " path=" << path;
}

}  // namespace facebook::react::webos
