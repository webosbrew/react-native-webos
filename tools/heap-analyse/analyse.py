#!/usr/bin/env python3
"""Summarise the ``[heap]`` sample lines written by platform/HeapLog.cpp.

The question this script exists to answer is "does the Qt/C++ side retain memory?",
and the number that answers it is the NATIVE RESIDUE:

    nativeKb = vmRssKb - (heapSize / 1024)

that is, the process's resident set minus the whole Hermes heap (heapSize, not
allocatedBytes: the unused parts of the heap are still resident pages, so
subtracting the live set instead would charge Hermes' own slack to the C++ side).
What is left is everything Hermes does not own - Qt's scene graph, the image
cache, glyph atlases, GPU staging buffers, the allocator's own arenas.

THE externalBytes CAVEAT: Hermes' ``externalBytes`` counts only native memory that
a JS object has explicitly registered with the GC. QQuickImage textures, glyph
caches and QPixmap data are allocated by Qt and never registered, so they do NOT
appear there. A zero or flat ``externalBytes`` is therefore NOT evidence that the
native side is clean - only nativeKb sees that memory. The script prints this
reminder in its output for the same reason.

Reading the verdict: the image cache is bounded (48 MB, ImageLoader.cpp), so
nativeKb rising and then FLATTENING is the expected, benign shape - a cache
filling to its ceiling. A SUSTAINED slope that does not flatten is the finding.
Hence PLATEAU and SLOPE are reported as different verdicts, and an R^2 is printed
next to every slope so a fit through noise is not read as a trend.

The stage counters - imgReqStarted/imgReqFinished, imgDecodeQueued/imgDecodeDone,
imgEventPosted/imgEventRun - are COUNTS, not bytes, and they come in pairs that
bracket one object's lifetime each. The difference within a pair is therefore how
many objects are sitting IN that stage, and that is what separates the two
explanations for a rising line that the byte totals cannot:

    a GROWING deficit    the loader is being asked for images faster than it
                         finishes them - BACKLOG - and the pair that diverges
                         names the stage. Nothing is leaked; it is queued, and
                         a queued item holds memory (a decoded image is ~1 MiB).
    BALANCED pairs       nothing is queued, so a rise is memory that was kept:
                         RETENTION if uordblks rises with it, ALLOCATOR if
                         uordblks is flat under a growing arena.

See platform/ImageStageCounters.h for what each pair brackets. The STAGE BALANCE
section below prints the deficits and the verdict.

The malloc* columns are glibc's own books (mallinfo), in bytes: uordblks is what
the program holds, arena and hblkhd are what the allocator took from the kernel
to serve it, fordblks is the free remainder. They separate the two things a
rising nativeKb can mean - uordblks rising with it is RETENTION; uordblks flat
under a growing arena/hblkhd is allocator accounting. A verdict line reports it.

Units: everything Hermes reports is in BYTES; everything from /proc is in kB and
says "Kb" in its name; mallinfo is in bytes. The summary tables normalise all to MiB.

Usage:
    tools/heap-analyse/analyse.py soak.log.1 soak.log --csv series.csv

Python 3 standard library only, on purpose: this runs wherever the log lands.
"""

import argparse
import csv
import gzip
import io
import math
import os
import re
import sys

# ---------------------------------------------------------------------------
# Parsing
# ---------------------------------------------------------------------------

# A key=value token. The value may be a float, an int, a negative number, or a
# bare word (cause=heapLog). Tokens containing "->" are deliberately NOT matched
# as plain values; see is_sample_line().
TOKEN_RE = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*)=(.*)$")

# glog's own line prefix, stripped before anything below looks at a line.
#
# Every [heap] line goes through glog now (VLOG(1), so a run that armed the instrument
# armed the log with it), and glog puts its severity, timestamp, thread and source location
# in front of the message:
#
#   I0904 12:00:00.123456  1234 HeapLog.cpp:660] [heap] ms=1000 seq=1 ...
#
# The message is unchanged, so removing the prefix is the whole of what this needs; a log
# written before that change has no prefix and passes through untouched.
GLOG_PREFIX_RE = re.compile(
    r"^[IWEF]\d{4} \d{2}:\d{2}:\d{2}\.\d{6}\s+\d+ [^\]]*\] ")

# ...and the SECOND prefix, which is the one a television actually produces.
#
# glog's own framing above is what stderr carries - a by-hand `jailer` run, or rn-host on a
# desktop. On a set the line has been through PmLog into /var/log/messages, and pmlogd
# writes its own framing in front of whatever glog handed it:
#
#   2026-09-04T07:47:10.421558Z [61989.009816] user.info rn-app [] <default> HEAPLOG {} [heap] ms=...
#
# Both prefixes have to go, and in that order, because a device line can carry both: pmlogd
# in front, and glog's if the sink ever passes one through. Anchored on the `{} ` that closes
# PmLog's key-value object rather than on the msgid, since the msgid is the source file and
# changes with whoever logged.
PMLOG_PREFIX_RE = re.compile(
    r"^\S+Z \[[\d.]+\] \S+ \S+ \[[^\]]*\] \S+ [A-Z0-9_]* ?\{\} ")

MISSING = -1  # Hermes and /proc both use -1 for "not reported".

# Fields for which -1 is a real value rather than "missing".
NEVER_MISSING = frozenset({"ms", "seq", "collectMs"})


def open_text(path):
    """Open a log file for reading, transparently handling .gz and '-' (stdin)."""
    if path == "-":
        return io.TextIOWrapper(sys.stdin.buffer, errors="replace")
    if path.endswith(".gz"):
        return gzip.open(path, "rt", errors="replace")
    return open(path, "r", errors="replace")


def coerce(key, raw):
    """Return an int/float for a numeric token, or the string for a word.

    -1 becomes None ("not reported") for every field except the few where -1
    could not mean that.
    """
    try:
        if "." in raw or "e" in raw or "E" in raw:
            value = float(raw)
        else:
            value = int(raw)
    except ValueError:
        return raw
    if value == MISSING and key not in NEVER_MISSING:
        return None
    return value


def parse_sample(line):
    """Parse one '[heap] ms=... seq=... ' sample line into a dict, or None."""
    fields = {}
    for token in line.split()[1:]:  # skip the "[heap]" prefix
        match = TOKEN_RE.match(token)
        if not match:
            continue
        key, raw = match.group(1), match.group(2)
        if "->" in raw:
            # A collect event, not a sample. Caller should have filtered it, but
            # never let an arrow reach coerce().
            return None
        fields[key] = coerce(key, raw)
    if "seq" not in fields or not isinstance(fields.get("seq"), int):
        return None
    # The derived quantity this whole script is about.
    rss_kb = fields.get("vmRssKb")
    heap_size = fields.get("heapSize")
    if rss_kb is not None and heap_size is not None:
        fields["nativeKb"] = rss_kb - heap_size / 1024.0
    return fields


PROGRESS_RE = re.compile(r"^\[(img|txt)\]\s+(.*)$")


def parse_progress(line):
    """Parse an '[img] cycles=... fps=...' or '[txt] ...' progress line."""
    match = PROGRESS_RE.match(line)
    if not match:
        return None, None
    kind, rest = match.group(1), match.group(2)
    fields = {}
    for token in rest.split():
        token_match = TOKEN_RE.match(token)
        if not token_match:
            continue
        fields[token_match.group(1)] = coerce(token_match.group(1), token_match.group(2))
    if not fields:
        return None, None
    return kind, fields


class ParseResult:
    def __init__(self):
        self.samples = []            # list of field dicts, one per [heap] sample
        self.collect_events = 0      # '[heap] collect ms=... A->B' lines
        self.other_heap_lines = {}   # banner/config/watch/snapshot -> count
        self.progress = {"img": [], "txt": []}
        self.duplicate_seq = 0       # same seq seen twice, identical ms
        self.conflicting_seq = 0     # same seq seen twice with a different ms
        self.total_lines = 0
        self.files = []


def classify_other(line):
    """Name the non-sample [heap] line variants, for the skipped-lines report."""
    rest = line[len("[heap]"):].strip()
    first = rest.split()[0] if rest.split() else "?"
    if first in ("sampling", "config", "watch", "snapshot", "collect"):
        return "[heap] " + first
    return "[heap] " + first


def parse_files(paths):
    """Parse every file in order, deduplicating samples by seq.

    The log rotates at 512 KB keeping one generation, so '<log>.1 <log>' is the
    normal invocation and the two may overlap. First writer of a seq wins; a
    second line with the same seq but a different ms is counted as a conflict
    (which normally means two different runs were concatenated).
    """
    result = ParseResult()
    by_seq = {}
    for path in paths:
        result.files.append(path)
        with open_text(path) as handle:
            for line in handle:
                line = line.rstrip("\n").rstrip("\r")
                result.total_lines += 1
                stripped = PMLOG_PREFIX_RE.sub("", line.lstrip())
                stripped = GLOG_PREFIX_RE.sub("", stripped)
                if stripped.startswith("[img]") or stripped.startswith("[txt]"):
                    kind, fields = parse_progress(stripped)
                    if kind:
                        result.progress[kind].append(fields)
                    continue
                if not stripped.startswith("[heap]"):
                    continue
                # A sample is the only [heap] line with a seq= and no arrows.
                if "->" in stripped or " seq=" not in stripped:
                    name = classify_other(stripped)
                    if name == "[heap] collect":
                        result.collect_events += 1
                    else:
                        result.other_heap_lines[name] = \
                            result.other_heap_lines.get(name, 0) + 1
                    continue
                sample = parse_sample(stripped)
                if sample is None:
                    name = classify_other(stripped)
                    result.other_heap_lines[name] = \
                        result.other_heap_lines.get(name, 0) + 1
                    continue
                seq = sample["seq"]
                if seq in by_seq:
                    if by_seq[seq].get("ms") == sample.get("ms"):
                        result.duplicate_seq += 1
                    else:
                        result.conflicting_seq += 1
                    continue
                by_seq[seq] = sample
    result.samples = [by_seq[s] for s in sorted(by_seq)]
    return result


# ---------------------------------------------------------------------------
# Statistics
# ---------------------------------------------------------------------------

def linear_fit(xs, ys):
    """Least-squares fit.

    Returns (slope, intercept, r_squared, residual_std) or (None,)*4. The
    residual standard deviation is the scatter about the fitted line, in the
    same units as ys; the verdict uses it to tell "flat" from "too noisy to
    say", which R^2 alone cannot do (a genuinely flat series has R^2 ~ 0 too).
    """
    n = len(xs)
    if n < 2:
        return None, None, None, None
    mean_x = sum(xs) / n
    mean_y = sum(ys) / n
    sxx = sum((x - mean_x) ** 2 for x in xs)
    if sxx == 0:
        return None, None, None, None
    sxy = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys))
    slope = sxy / sxx
    intercept = mean_y - slope * mean_x
    syy = sum((y - mean_y) ** 2 for y in ys)
    if syy == 0:
        r2 = 1.0 if slope == 0 else 0.0
    else:
        r2 = (sxy * sxy) / (sxx * syy)
    residual_ss = max(0.0, syy - slope * sxy)
    residual_std = math.sqrt(residual_ss / (n - 1))
    return slope, intercept, r2, residual_std


class Stats:
    __slots__ = ("name", "count", "first", "last", "minimum", "maximum",
                 "mean", "slope", "r2", "residual_std", "distinct", "duration_min")

    def __init__(self, name):
        self.name = name
        self.count = 0
        self.first = self.last = self.minimum = self.maximum = None
        self.mean = self.slope = self.r2 = self.residual_std = None
        self.distinct = 0
        self.duration_min = 0.0


# metric name -> divisor turning the raw value into MiB
METRIC_UNITS = {
    "allocatedBytes": 1024.0 * 1024.0,
    "heapSize": 1024.0 * 1024.0,
    "totalAllocatedBytes": 1024.0 * 1024.0,
    "externalBytes": 1024.0 * 1024.0,
    "vmRssKb": 1024.0,
    "vmDataKb": 1024.0,
    "vmSwapKb": 1024.0,
    "nativeKb": 1024.0,
    # mallinfo reports bytes; scaled to MiB like everything else in the tables.
    "mallocArena": 1024.0 * 1024.0,
    "mallocUordblks": 1024.0 * 1024.0,
    "mallocFordblks": 1024.0 * 1024.0,
    "mallocHblkhd": 1024.0 * 1024.0,
    # malloc_info's aggregate over every arena - bytes as well.
    "mallocSystemCurrent": 1024.0 * 1024.0,
    "mallocTotalRest": 1024.0 * 1024.0,
    "mallocTotalMmap": 1024.0 * 1024.0,
    # The decode cache's own size. A byte figure that lives among the counters on
    # the sample line, and is reported with the byte figures here.
    "imgCacheBytes": 1024.0 * 1024.0,
}

# The allocator's own accounting, in the order the sample line writes it.
MALLOC_METRICS = ["mallocArena", "mallocUordblks", "mallocFordblks", "mallocHblkhd"]

# The same books read across EVERY arena, from malloc_info rather than mallinfo.
# mallocArenaCount is a count and is handled with the counters below.
MALLOC_INFO_METRICS = ["mallocSystemCurrent", "mallocTotalRest", "mallocTotalMmap"]

# The image loader's stage counters, in the order the sample line writes them, and
# then the pairs they form. Each pair is (issued, completed): the FIRST counts an
# object entering the stage and the SECOND counts the same object leaving it, so
# first - second is how many are in that stage right now.
STAGE_PAIRS = [
    ("network", "imgReqStarted", "imgReqFinished",
     "QNetworkReplys in flight, each holding its response body"),
    ("decode", "imgDecodeQueued", "imgDecodeDone",
     "DecodeTasks on the pool, each holding a COMPRESSED payload"),
    ("delivery", "imgEventPosted", "imgEventRun",
     "events queued on the main thread, each pinning a DECODED image"),
]

# imgReqDeduped, imgReqAborted and imgReqCancelledQueued are standalone tallies - #46's
# de-dup and cancellation, and the concurrency cap's cancellation of a fetch that never
# left the queue - not part of a pair, so they are not in STAGE_PAIRS above; they still
# belong in the reported counts alongside the pairs and the two gauges.
# imgReqQueued is a gauge, not a tally - the depth of the pending-fetch queue right now,
# same treatment as imgCacheEntries next to it.
STAGE_COUNTERS = [name for pair in STAGE_PAIRS for name in pair[1:3]] \
    + ["imgCacheEntries", "imgReqDeduped", "imgReqAborted", "imgReqCancelledQueued",
       "imgReqQueued"]

# Counts, not bytes. Reported as they are: dividing a request total by 1024*1024
# would produce a number in units of nothing.
COUNT_METRICS = frozenset(STAGE_COUNTERS + ["mallocArenaCount"])


def to_mib(name, value):
    if name in COUNT_METRICS:
        return float(value)
    return value / METRIC_UNITS.get(name, 1024.0 * 1024.0)


def summarise(samples, name):
    """Stats for one metric over the given samples, in MiB, slope in MiB/min."""
    stats = Stats(name)
    pairs = [(s.get("ms"), s.get(name)) for s in samples]
    pairs = [(ms, v) for ms, v in pairs if v is not None and ms is not None]
    if not pairs:
        return stats
    raw_values = [v for _, v in pairs]
    values = [to_mib(name, v) for v in raw_values]
    minutes = [ms / 60000.0 for ms, _ in pairs]
    stats.count = len(values)
    stats.first = values[0]
    stats.last = values[-1]
    stats.minimum = min(values)
    stats.maximum = max(values)
    stats.mean = sum(values) / len(values)
    stats.distinct = len(set(raw_values))
    stats.duration_min = minutes[-1] - minutes[0]
    stats.slope, _, stats.r2, stats.residual_std = linear_fit(minutes, values)
    return stats


def tail(samples, fraction):
    """The last `fraction` of the series by sample index (0.75 -> last 75%)."""
    if not samples:
        return []
    keep = max(2, int(math.ceil(len(samples) * fraction)))
    return samples[-keep:] if keep < len(samples) else list(samples)


def seq_gaps(samples):
    """Missing seq numbers, as a list of (start, end) inclusive ranges."""
    seqs = [s["seq"] for s in samples]
    gaps = []
    for previous, current in zip(seqs, seqs[1:]):
        if current > previous + 1:
            gaps.append((previous + 1, current - 1))
    return gaps


# ---------------------------------------------------------------------------
# Verdict
# ---------------------------------------------------------------------------

def verdict(full_stats, tail_stats, late_stats, flat_eps, r2_min):
    """Classify the nativeKb trend.

    FLAT         - no meaningful slope anywhere.
    PLATEAU      - it moved earlier but has flattened: a bounded cache filling.
    SLOPE        - it keeps rising (or falling) to the last sample, and the fit
                   supports that. This is the finding.
    INCONCLUSIVE - the slope is big enough to matter but the scatter is too big
                   to call it a trend. Soak for longer rather than reading it.

    `late_stats` covers the last half of the tail window. It is what separates a
    hockey stick from a straight line: a plateau whose knee falls inside the tail
    window still fits a nonzero line with a poor R^2, so the tail slope alone
    would call a filling cache INCONCLUSIVE (or, with a longer ramp, a SLOPE).
    Asking whether the LAST half of the window is flat answers "has it stopped
    growing?", which is the actual question.
    """
    if tail_stats.slope is None:
        return "FLAT", "not enough samples to fit a line"
    tail_slope = tail_stats.slope
    full_slope = full_stats.slope if full_stats.slope is not None else 0.0

    if abs(tail_slope) < flat_eps:
        if abs(full_slope) < flat_eps:
            return "FLAT", ("no trend over the whole series "
                            "(|slope| < %.3f MiB/min everywhere)" % flat_eps)
        return "PLATEAU", ("moved early (%+.3f MiB/min over the whole series) then "
                           "flattened to %+.4f MiB/min - the shape of a bounded cache "
                           "filling up" % (full_slope, tail_slope))

    # The tail is not flat. Did it flatten WITHIN the tail, or is it still going?
    if late_stats is not None and late_stats.slope is not None \
            and abs(late_stats.slope) < flat_eps:
        # Only believe the flattening if it is bigger than the noise it sits in:
        # the modelled rise across the tail must clear the scatter of the late
        # window. Otherwise a late half that reads flat is just jitter.
        modelled_rise = abs(tail_slope) * max(tail_stats.duration_min, 1e-9)
        scatter = late_stats.residual_std if late_stats.residual_std is not None else 0.0
        if scatter < 0.5 * modelled_rise:
            return "PLATEAU", ("rose %+.3f MiB/min across the window but the last half "
                               "is flat at %+.4f MiB/min (scatter %.3f MiB) - it has "
                               "stopped growing"
                               % (tail_slope, late_stats.slope, scatter))

    if tail_stats.r2 is not None and tail_stats.r2 < r2_min:
        return "INCONCLUSIVE", ("tail slope %+.3f MiB/min but R^2=%.3f < %.2f and the "
                                "last half is not flat either - the fit is noise, not a "
                                "trend; soak for longer"
                                % (tail_slope, tail_stats.r2, r2_min))
    return "SLOPE", ("sustained %+.3f MiB/min to the last sample (R^2=%.3f) = "
                     "%+.1f MiB/hour" % (tail_slope, tail_stats.r2 or 0.0,
                                         tail_slope * 60.0))


def interpret_malloc(native, uordblks, arena, hblkhd, flat_eps):
    """One line saying what the allocator's books make of the native residue.

    uordblks is what the program asked for and has not freed; arena and hblkhd
    are what the allocator took from the kernel to serve it. Growth in the first
    is retention; growth only in the second two is the allocator not giving free
    space back. Compared over the tail window, on the same MiB/min scale.
    """
    def rising(stats):
        return stats.slope is not None and stats.slope > flat_eps

    if native.slope is None or uordblks.slope is None:
        return "                     (not enough samples to compare the two.)"
    if rising(native) and rising(uordblks):
        share = uordblks.slope / native.slope
        if share >= 0.5:
            return ("                     uordblks TRACKS nativeKb (%+.3f vs %+.3f "
                    "MiB/min, %.0f%%): genuine RETENTION."
                    % (uordblks.slope, native.slope, 100.0 * share))
        return ("                     uordblks rises but covers only %.0f%% of nativeKb "
                "(%+.3f vs %+.3f MiB/min): part retention, the rest allocator or mmap."
                % (100.0 * share, uordblks.slope, native.slope))
    if rising(native) and not rising(uordblks) and (rising(arena) or rising(hblkhd)):
        return ("                     uordblks FLAT (%+.4f MiB/min) while arena/hblkhd "
                "grow: allocator accounting, not a leak." % uordblks.slope)
    if rising(native) and not rising(uordblks):
        return ("                     uordblks FLAT (%+.4f MiB/min) while nativeKb rises: "
                "the bytes are not malloc's - mmap, GPU or kernel." % uordblks.slope)
    if rising(uordblks):
        return ("                     uordblks rising (%+.3f MiB/min) with nativeKb flat: "
                "retention masked by a falling heap." % uordblks.slope)
    return ("                     uordblks and nativeKb both flat over the tail window: "
            "nothing retained.")


def deficit_series(samples, issued, completed):
    """[(minutes, issued - completed)] over the samples that carry both."""
    series = []
    for sample in samples:
        ms = sample.get("ms")
        a = sample.get(issued)
        b = sample.get(completed)
        if ms is None or a is None or b is None:
            continue
        series.append((ms / 60000.0, a - b))
    return series


class StageBalance:
    """One pair's deficit: where it started, where it ended, and whether it grows.

    `slope` is fitted over the TAIL window rather than the whole series, for the
    reason the nativeKb verdict uses a tail: the first seconds of a run are a
    burst of mounts against a cold cache and every stage is briefly behind. What
    matters is whether it is still falling behind at the end.
    """
    __slots__ = ("name", "issued", "completed", "holds", "count", "first", "last",
                 "maximum", "slope", "r2", "total_issued", "total_completed")

    def __init__(self, name, issued, completed, holds):
        self.name = name
        self.issued = issued
        self.completed = completed
        self.holds = holds
        self.count = 0
        self.first = self.last = self.maximum = None
        self.slope = self.r2 = None
        self.total_issued = self.total_completed = None

    @property
    def growing(self):
        return self.slope is not None and self.slope > 0


def stage_balance(samples, tail_samples, pair):
    """Measure one (issued, completed) pair over the run and its tail window.

    No threshold is applied here: whether a slope counts as growth is the
    verdict's business (--deficit-eps), and the table prints the number either
    way so a borderline one can be seen rather than rounded away.
    """
    name, issued, completed, holds = pair
    balance = StageBalance(name, issued, completed, holds)
    series = deficit_series(samples, issued, completed)
    if not series:
        return balance
    balance.count = len(series)
    balance.first = series[0][1]
    balance.last = series[-1][1]
    balance.maximum = max(value for _, value in series)
    balance.total_issued = samples[-1].get(issued)
    balance.total_completed = samples[-1].get(completed)
    window = deficit_series(tail_samples, issued, completed)
    if len(window) >= 2:
        slope, _, r2, _ = linear_fit([m for m, _ in window], [v for _, v in window])
        balance.slope = slope
        balance.r2 = r2
    return balance


def stage_verdict(balances, eps, uord_stats, arena_stats, flat_eps):
    """BACKLOG / RETENTION / ALLOCATOR, from the pairs and the allocator's books.

    The order is not arbitrary. A growing deficit is checked FIRST because it is
    the only one of the three that is directly observed rather than inferred: it
    says memory is queued, in a named stage, and no amount of allocator
    accounting can explain it away. Only with every pair balanced does the
    question "where did the bytes go" become "who is keeping them".
    """
    growing = [b for b in balances
               if b.slope is not None and b.slope > eps and (b.last or 0) > (b.first or 0)]
    if growing:
        worst = max(growing, key=lambda b: b.slope)
        return ("BACKLOG", worst,
                "%s deficit grows %+.2f/min (%d -> %d over the run, peak %d): %s. "
                "Requests are being issued faster than they complete - the memory is "
                "QUEUED, not leaked."
                % (worst.name, worst.slope, worst.first, worst.last, worst.maximum,
                   worst.holds))

    measured = [b for b in balances if b.count]
    if not measured:
        return ("UNAVAILABLE", None,
                "no img* counters in these samples (a log from a build before the stage "
                "counters, or no images were loaded).")

    balanced = ("every pair balanced (deficits %s at the last sample)"
                % ", ".join("%s %d" % (b.name, b.last) for b in measured))
    if uord_stats is not None and uord_stats.slope is not None \
            and uord_stats.slope > flat_eps:
        return ("RETENTION", None,
                "%s, and uordblks still rises %+.3f MiB/min (R^2 %s): nothing is queued, "
                "so the bytes are being KEPT. Look at what holds an image after "
                "deliver(), not at what is queued in front of it - and rule out the "
                "bounded cache first, which rises exactly like this while it fills."
                % (balanced, uord_stats.slope,
                   "%.3f" % uord_stats.r2 if uord_stats.r2 is not None else "-"))
    if arena_stats is not None and arena_stats.slope is not None \
            and arena_stats.slope > flat_eps:
        return ("ALLOCATOR", None,
                "%s and uordblks is flat, but arena grows %+.3f MiB/min: the program's "
                "live total is unchanged and the allocator is holding free space it has "
                "not returned - fragmentation or trim policy, not a leak."
                % (balanced, arena_stats.slope))
    return ("CLEAR", None,
            "%s, uordblks flat and arena flat: the loader is keeping up and nothing is "
            "accumulating in it." % balanced)


# ---------------------------------------------------------------------------
# Reporting
# ---------------------------------------------------------------------------

METRICS = ["allocatedBytes", "heapSize", "vmRssKb", "vmDataKb", "nativeKb"] \
    + MALLOC_METRICS + MALLOC_INFO_METRICS + ["imgCacheBytes"]

COUNT_HEADER = ("%-22s %8s %9s %9s %9s %11s"
                % ("counter (count)", "n", "first", "last", "delta", "per min"))


def print_counts_table(samples, out):
    """The stage counters, raw. Never scaled - see COUNT_METRICS."""
    rows = [summarise(samples, name) for name in STAGE_COUNTERS + ["mallocArenaCount"]]
    rows = [r for r in rows if r.count]
    if not rows:
        return False
    print("STAGE COUNTERS (counts, not bytes)", file=out)
    print(COUNT_HEADER, file=out)
    print("-" * len(COUNT_HEADER), file=out)
    for stats in rows:
        delta = "%9s" % "-" if stats.first is None \
            else "%9.0f" % (stats.last - stats.first)
        slope = "%11s" % "-" if stats.slope is None else "%+11.1f" % stats.slope
        print("%-22s %8d %9.0f %9.0f %s %s"
              % (stats.name, stats.count, stats.first, stats.last, delta, slope),
              file=out)
    print("", file=out)
    return True

HEADER = ("%-22s %8s %9s %9s %9s %9s %9s %11s %7s"
          % ("metric (MiB)", "n", "first", "last", "min", "max", "mean",
             "MiB/min", "R^2"))


def format_row(stats):
    def number(value, spec="%9.3f"):
        return "%9s" % "-" if value is None else spec % value
    slope = "%11s" % "-" if stats.slope is None else "%+11.4f" % stats.slope
    r2 = "%7s" % "-" if stats.r2 is None else "%7.3f" % stats.r2
    return "%-22s %8d %s %s %s %s %s %s %s" % (
        stats.name, stats.count, number(stats.first), number(stats.last),
        number(stats.minimum), number(stats.maximum), number(stats.mean), slope, r2)


def print_table(title, samples, out):
    print(title, file=out)
    print(HEADER, file=out)
    print("-" * len(HEADER), file=out)
    for metric in METRICS:
        stats = summarise(samples, metric)
        if stats.count == 0 and metric != "nativeKb":
            continue
        print(format_row(stats), file=out)
    external = summarise(samples, "externalBytes")
    if external.count:
        print(format_row(external), file=out)
    print("", file=out)


def format_gaps(gaps):
    parts = []
    for start, end in gaps[:10]:
        parts.append(str(start) if start == end else "%d-%d" % (start, end))
    if len(gaps) > 10:
        parts.append("... and %d more" % (len(gaps) - 10))
    return ", ".join(parts)


def report(result, args, out=sys.stdout):
    samples = result.samples
    print("=" * len(HEADER), file=out)
    print("[heap] analysis of %s" % ", ".join(os.path.basename(p) for p in result.files),
          file=out)
    print("=" * len(HEADER), file=out)
    print("lines read           %d" % result.total_lines, file=out)
    print("samples              %d" % len(samples), file=out)

    if not samples:
        print("\nNo [heap] sample lines found (a sample is the line carrying seq=).",
              file=out)
        report_progress(result, out)
        return 1

    first_ms = samples[0].get("ms") or 0.0
    last_ms = samples[-1].get("ms") or 0.0
    duration_min = (last_ms - first_ms) / 60000.0
    print("seq range            %d..%d" % (samples[0]["seq"], samples[-1]["seq"]), file=out)
    print("duration             %.2f min (ms %.0f .. %.0f)"
          % (duration_min, first_ms, last_ms), file=out)
    causes = sorted({str(s.get("cause")) for s in samples})
    print("cause(s)             %s" % ", ".join(causes), file=out)
    collect_ms = [s["collectMs"] for s in samples
                  if isinstance(s.get("collectMs"), (int, float))]
    if collect_ms:
        forced = any(c > 0 for c in collect_ms)
        print("collectMs            mean %.2f ms, max %.2f ms  (%s)"
              % (sum(collect_ms) / len(collect_ms), max(collect_ms),
                 "forced collection before each sample - allocatedBytes is the LIVE SET"
                 if forced else
                 "nocollect mode - allocatedBytes includes uncollected garbage"),
              file=out)

    gaps = seq_gaps(samples)
    if gaps:
        missing = sum(end - start + 1 for start, end in gaps)
        print("seq gaps             %d gap(s), %d missing sample(s): %s"
              % (len(gaps), missing, format_gaps(gaps)), file=out)
    else:
        print("seq gaps             none", file=out)
    if result.duplicate_seq:
        print("duplicate seq        %d line(s) deduplicated (rotated log overlap)"
              % result.duplicate_seq, file=out)
    if result.conflicting_seq:
        print("CONFLICTING seq      %d line(s) reused a seq with a different ms - the "
              "inputs probably span two runs; first occurrence kept"
              % result.conflicting_seq, file=out)
    print("collect events       %d ('[heap] collect ...A->B' lines; not samples)"
          % result.collect_events, file=out)
    if result.other_heap_lines:
        print("other [heap] lines   %s"
              % ", ".join("%s x%d" % (name, count)
                          for name, count in sorted(result.other_heap_lines.items())),
              file=out)
    print("", file=out)

    tail_samples = tail(samples, args.tail)
    print_table("WHOLE SERIES (%d samples)" % len(samples), samples, out)
    print_table("LAST %d%% (%d samples, startup transient excluded)"
                % (round(args.tail * 100), len(tail_samples)), tail_samples, out)

    # allocatedBytes stability - the headline result of the earlier runs.
    allocated = [s["allocatedBytes"] for s in samples if s.get("allocatedBytes") is not None]
    if allocated:
        distinct = sorted(set(allocated))
        print("allocatedBytes       %d distinct value(s) across %d samples"
              % (len(distinct), len(allocated)), file=out)
        if len(distinct) == 1:
            print("                     BIT-IDENTICAL at %s bytes across %d samples - "
                  "JavaScript retains nothing." % ("{:,}".format(distinct[0]), len(allocated)),
                  file=out)
        else:
            print("                     range %s .. %s bytes (spread %s)"
                  % ("{:,}".format(distinct[0]), "{:,}".format(distinct[-1]),
                     "{:,}".format(distinct[-1] - distinct[0])), file=out)
    print("", file=out)

    # The image loader's stages. Printed before the byte verdicts because it can
    # settle the question on its own: if a stage is falling behind, the bytes are
    # queued and every slope below is a symptom of that rather than a leak.
    have_counters = print_counts_table(samples, out)
    balances = [stage_balance(samples, tail_samples, pair) for pair in STAGE_PAIRS]
    if have_counters:
        print("STAGE BALANCE (deficit = issued - completed = objects in that stage now)",
              file=out)
        header = ("%-10s %-33s %7s %7s %7s %10s"
                  % ("stage", "issued - completed", "first", "last", "max", "per min"))
        print(header, file=out)
        print("-" * len(header), file=out)
        for balance in balances:
            if not balance.count:
                continue
            slope = "%10s" % "-" if balance.slope is None else "%+10.2f" % balance.slope
            print("%-10s %-33s %7d %7d %7d %s"
                  % (balance.name, "%s - %s" % (balance.issued, balance.completed),
                     balance.first, balance.last, balance.maximum, slope), file=out)
            print("%-10s   holds: %s" % ("", balance.holds), file=out)
        cache_entries = samples[-1].get("imgCacheEntries")
        cache_bytes = samples[-1].get("imgCacheBytes")
        if cache_entries is not None and cache_bytes is not None:
            # Not a pair but a gauge: the cache is BOUNDED (48 MB, ImageLoader.cpp),
            # so sitting at the budget is the design working and not a finding.
            print("%-10s %-33s %7.1f MiB in %d entries (bounded: 48 MB budget)"
                  % ("cache", "imgCacheBytes / imgCacheEntries",
                     cache_bytes / (1024.0 * 1024.0), cache_entries), file=out)
        print("", file=out)

    # The verdict.
    full_native = summarise(samples, "nativeKb")
    tail_native = summarise(tail_samples, "nativeKb")
    late_native = summarise(tail(tail_samples, 0.5), "nativeKb")
    print("-" * len(HEADER), file=out)
    if tail_native.count == 0:
        print("VERDICT nativeKb     UNAVAILABLE - vmRssKb and/or heapSize were not "
              "reported in these samples.", file=out)
    else:
        label, why = verdict(full_native, tail_native, late_native,
                             args.flat_eps, args.r2_min)
        print("VERDICT nativeKb     %s: %s" % (label, why), file=out)
        print("                     whole %s | tail %+.4f MiB/min (R^2 %s) | last half of "
              "tail %s MiB/min"
              % ("%+.4f" % full_native.slope if full_native.slope is not None else "-",
                 tail_native.slope or 0.0,
                 "%.3f" % tail_native.r2 if tail_native.r2 is not None else "-",
                 "%+.4f" % late_native.slope if late_native.slope is not None else "-"),
              file=out)
        print("                     nativeKb %.1f -> %.1f MiB (min %.1f, max %.1f)"
              % (full_native.first, full_native.last,
                 full_native.minimum, full_native.maximum), file=out)

    # The allocator's side of the same question: are those bytes still in use?
    full_uord = summarise(samples, "mallocUordblks")
    tail_uord = summarise(tail_samples, "mallocUordblks")
    late_uord = summarise(tail(tail_samples, 0.5), "mallocUordblks")
    if tail_uord.count == 0:
        print("VERDICT uordblks     UNAVAILABLE - mallocUordblks was not reported (a log "
              "from a build", file=out)
        print("                     before mallinfo sampling, or a non-glibc libc).",
              file=out)
    else:
        label, why = verdict(full_uord, tail_uord, late_uord, args.flat_eps, args.r2_min)
        print("VERDICT uordblks     %s: %s" % (label, why), file=out)
        print("                     whole %s | tail %+.4f MiB/min (R^2 %s) | last half of "
              "tail %s MiB/min"
              % ("%+.4f" % full_uord.slope if full_uord.slope is not None else "-",
                 tail_uord.slope or 0.0,
                 "%.3f" % tail_uord.r2 if tail_uord.r2 is not None else "-",
                 "%+.4f" % late_uord.slope if late_uord.slope is not None else "-"),
              file=out)
        print(interpret_malloc(tail_native, tail_uord,
                               summarise(tail_samples, "mallocArena"),
                               summarise(tail_samples, "mallocHblkhd"),
                               args.flat_eps), file=out)

    # BACKLOG / RETENTION / ALLOCATOR - the reading the counters were added for.
    label, worst, why = stage_verdict(
        balances, args.deficit_eps,
        tail_uord if tail_uord.count else None,
        summarise(tail_samples, "mallocArena"), args.flat_eps)
    print("VERDICT stages       %s: %s" % (label, why), file=out)
    if label == "BACKLOG" and worst is not None:
        print("                     %s totalled %s issued and %s completed - the "
              "difference is what is still in that stage."
              % (worst.name, "{:,}".format(worst.total_issued or 0),
                 "{:,}".format(worst.total_completed or 0)), file=out)

    # mallinfo against malloc_info, which is the only way to find out whether the
    # malloc* columns above can see the decode pool's arenas at all on this libc.
    arena_count = summarise(samples, "mallocArenaCount")
    last_arena = samples[-1].get("mallocArena")
    last_system = samples[-1].get("mallocSystemCurrent")
    if arena_count.count and last_arena and last_system:
        ratio = float(last_system) / float(last_arena)
        print("ARENAS               mallocArenaCount %d -> %d (max %d)"
              % (arena_count.first, arena_count.last, arena_count.maximum), file=out)
        print("                     mallinfo arena %.1f MiB vs malloc_info systemCurrent "
              "%.1f MiB on the last sample (x%.2f)"
              % (last_arena / (1024.0 * 1024.0), last_system / (1024.0 * 1024.0), ratio),
              file=out)
        if arena_count.last > 1 and ratio >= 1.5:
            print("                     mallinfo is MAIN-ARENA-ONLY on this libc: the "
                  "malloc* columns cannot see the decode", file=out)
            print("                     pool's arenas, and only mallocSystemCurrent "
                  "counts them.", file=out)
        else:
            print("                     the two agree, so mallinfo sums every arena "
                  "here and the malloc* columns are whole.", file=out)
    print("-" * len(HEADER), file=out)
    print("nativeKb = vmRssKb - heapSize/1024: RSS minus the whole Hermes heap.", file=out)
    print("REMINDER: Qt image and glyph textures never register with Hermes, so they do "
          "NOT appear", file=out)
    print("in externalBytes. A zero or flat externalBytes says nothing about the native "
          "side; only", file=out)
    print("nativeKb sees that memory. A bounded cache (48 MB, ImageLoader.cpp) filling up "
          "is a", file=out)
    print("PLATEAU and is benign; a SLOPE that does not flatten is the finding.", file=out)

    report_progress(result, out)
    return 0


def report_progress(result, out):
    for kind in ("img", "txt"):
        rows = result.progress[kind]
        if not rows:
            continue
        print("", file=out)
        fps = [r["fps"] for r in rows if isinstance(r.get("fps"), (int, float))]
        cycles = [r["cycles"] for r in rows if isinstance(r.get("cycles"), int)]
        print("[%s] workload         %d progress line(s)" % (kind, len(rows)), file=out)
        if cycles:
            print("                     cycles %d -> %d (total %d)"
                  % (min(cycles), max(cycles), max(cycles)), file=out)
        if fps:
            print("                     fps mean %.2f, min %.2f, max %.2f"
                  % (sum(fps) / len(fps), min(fps), max(fps)), file=out)
        for extra in ("mounts", "unmounts", "remeasures", "window"):
            values = [r[extra] for r in rows if isinstance(r.get(extra), int)]
            if values:
                print("                     %-11s max %d" % (extra, max(values)), file=out)
        if cycles and max(cycles) == min(cycles) and len(rows) > 1:
            print("                     WARNING: cycles never advanced - the workload "
                  "stalled.", file=out)


def write_csv(samples, path):
    """Dump the parsed series for plotting. Raw units, plus derived nativeKb."""
    leading = ["ms", "seq", "cause", "collectMs", "allocatedBytes", "heapSize",
               "totalAllocatedBytes", "numCollections"]
    trailing = ["vmRssKb", "vmDataKb", "vmSwapKb"] + MALLOC_METRICS \
        + ["mallocArenaCount"] + MALLOC_INFO_METRICS + STAGE_COUNTERS \
        + ["imgCacheBytes", "nativeKb"]
    keys = set()
    for sample in samples:
        keys.update(sample)
    extras = sorted(keys - set(leading) - set(trailing))
    columns = leading + extras + trailing
    with open(path, "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(columns)
        for sample in samples:
            writer.writerow(["" if sample.get(c) is None else sample.get(c)
                             for c in columns])
    return columns


def main(argv=None):
    parser = argparse.ArgumentParser(
        prog="analyse.py",
        description="Summarise [heap] sample lines from platform/HeapLog.cpp and say "
                    "whether the native (Qt/C++) residue is flat, plateauing, or "
                    "sloping.",
        epilog="nativeKb = vmRssKb - heapSize/1024. Qt image and glyph textures never "
               "register with Hermes, so they do NOT show up in externalBytes - only in "
               "nativeKb. Pass the rotated generation first: analyse.py app.log.1 app.log",
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("logs", nargs="+", metavar="LOG",
                        help="log file(s), in order, oldest first ('-' for stdin, "
                             ".gz accepted); samples are deduplicated and ordered by seq")
    parser.add_argument("--csv", metavar="PATH",
                        help="write the parsed series to PATH for plotting")
    parser.add_argument("--tail", type=float, default=0.75, metavar="F",
                        help="fraction of the series treated as the steady-state "
                             "window, excluding startup (default 0.75)")
    parser.add_argument("--flat-eps", type=float, default=0.10, metavar="MB_PER_MIN",
                        help="|slope| below this counts as flat (default 0.10 MiB/min)")
    parser.add_argument("--deficit-eps", type=float, default=1.0, metavar="PER_MIN",
                        help="a stage deficit must grow by more than this many items "
                             "per minute over the tail window before it is called a "
                             "BACKLOG (default 1.0/min)")
    parser.add_argument("--r2-min", type=float, default=0.30, metavar="R2",
                        help="minimum R^2 before a non-flat slope is called a SLOPE "
                             "rather than INCONCLUSIVE (default 0.30)")
    args = parser.parse_args(argv)

    if not 0.0 < args.tail <= 1.0:
        parser.error("--tail must be in (0, 1]")

    missing = [p for p in args.logs if p != "-" and not os.path.exists(p)]
    if missing:
        parser.error("no such file: %s" % ", ".join(missing))

    result = parse_files(args.logs)
    status = report(result, args)

    if args.csv:
        columns = write_csv(result.samples, args.csv)
        print("\nwrote %d rows x %d columns to %s"
              % (len(result.samples), len(columns), args.csv))
    return status


if __name__ == "__main__":
    sys.exit(main())
