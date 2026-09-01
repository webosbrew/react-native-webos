#include "JsLog.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>

namespace facebook::react::webos {

namespace {

// A FILE* rather than an ofstream because every caller is already writing the same line to
// stderr with fprintf, and one format string serving both is one place for the format to
// be wrong rather than two.
FILE *logFile = nullptr;
// What openJsLogFile was given, so that a roll can reopen the same path, and how much has
// been written since it was opened - counted rather than stat'd because every write goes
// through writeJsLog and fprintf already returns the number.
std::string logFilePath;
long logFileSize = 0;

// Where the redirected stdout went, for the same reason. Empty when nothing was redirected,
// which is the whole of the desktop case: rn-host keeps its console.
std::string stdioPath;

// The ceiling both logs are held to, in bytes, and the one knob for it.
//
// 512 KB because of what the file is FOR. It is read after something went wrong, by eye or
// by grep, and the last few hundred kilobytes is already more than anyone reads; a
// television has a few hundred megabytes free in total, and a log is not what they are for.
// RN_WEBOS_LOG_MAX overrides it - a bigger number to catch something slow, or 0 to turn the
// cap off entirely for a run where the whole history matters and the RAM does not.
long ceiling() {
    static const long bytes = []() {
        const char *requested = getenv("RN_WEBOS_LOG_MAX");
        if (requested == nullptr || *requested == '\0') {
            return 512L * 1024L;
        }
        char *end = nullptr;
        const long parsed = strtol(requested, &end, 10);
        // A number that is not a number is a typo, and silently running uncapped because
        // someone wrote RN_WEBOS_LOG_MAX=1M is the failure this is meant to prevent.
        return (end != nullptr && *end == '\0' && parsed >= 0) ? parsed : 512L * 1024L;
    }();
    return bytes;
}

// One generation, and no more. The alternative - truncating in place - throws away the
// beginning of the run, which on this platform is the part that says why an app never got
// to its first frame; keeping the previous window costs one more file and bounds the pair
// at twice the ceiling, which is still a number. Nothing rotates .1 to .2: two windows of
// history is what a log on RAM can afford.
void rollAside(const std::string &path) {
    const std::string previous = path + ".1";
    std::remove(previous.c_str());
    std::rename(path.c_str(), previous.c_str());
}

// The size of whatever `stream` is pointed at, from the descriptor rather than from any
// count of our own: the stdio log is written by fprintf calls all over this port and by
// glog underneath it, and none of them report back.
long sizeOf(FILE *stream) {
    struct stat details {};
    if (stream == nullptr || fstat(fileno(stream), &details) != 0) {
        return 0;
    }
    return static_cast<long>(details.st_size);
}

// Local time, not UTC, and to the millisecond. Local because the reason to open this file
// is to line its entries up against something else that happened - a grab, an ares-launch,
// a note about when the screen went black - and all of those are wall clock. Milliseconds
// because React's work is measured in frames and a whole second of them is fifty.
std::string stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      now.time_since_epoch()) % 1000;
    std::tm parts{};
    localtime_r(&seconds, &parts);
    char buffer[32];
    const size_t used = strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &parts);
    snprintf(buffer + used, sizeof(buffer) - used, ".%03d",
             static_cast<int>(milliseconds.count()));
    return buffer;
}

}  // namespace

bool openJsLogFile(const std::string &path) {
    if (logFile != nullptr) {
        fclose(logFile);
        logFile = nullptr;
    }
    // Appended, never truncated. A television restarts an app that died, and the log worth
    // reading is the one from the run BEFORE the one now running - truncating on open would
    // delete the evidence at the exact moment someone came back to look for it.
    //
    // Which is also why the ceiling is checked here, before the append: a file inherited
    // already at the ceiling is rolled aside now rather than a few lines into this run, so
    // the previous run survives in <path>.1 instead of being the thing the roll discards.
    if (ceiling() > 0) {
        struct stat details {};
        if (stat(path.c_str(), &details) == 0 &&
            static_cast<long>(details.st_size) >= ceiling()) {
            rollAside(path);
        }
    }
    logFile = fopen(path.c_str(), "a");
    if (logFile == nullptr) {
        return false;
    }
    logFilePath = path;
    logFileSize = sizeOf(logFile);
    // Line buffered. The run this file exists to explain is the run that ended badly, and a
    // buffer thrown away by a segfault or by SAM killing the app takes the last few lines
    // with it - which are the only ones that were going to say what happened.
    setvbuf(logFile, nullptr, _IOLBF, 0);
    // Which process wrote what follows. Appending means several runs share one file, and
    // nothing else in it marks where one ended and the next began.
    logFileSize += fprintf(logFile, "\n=== %s pid %d ===\n", stamp().c_str(),
                           static_cast<int>(getpid()));
    return true;
}

void writeJsLog(const char *level, const std::string &text) {
    if (logFile == nullptr) {
        return;
    }
    // Fixed-width level so the messages line up under each other when the file is read by
    // eye, which is most of the time it is read at all.
    const int written = fprintf(logFile, "%s %-5s %s\n", stamp().c_str(), level, text.c_str());
    if (written > 0) {
        logFileSize += written;
    }
    // Checked here rather than on a timer because this file, unlike the stdio one, has
    // exactly one writer - so the count is exact and the ceiling is not approximate.
    if (ceiling() > 0 && logFileSize >= ceiling()) {
        fclose(logFile);
        logFile = nullptr;
        rollAside(logFilePath);
        logFile = fopen(logFilePath.c_str(), "a");
        logFileSize = 0;
        if (logFile != nullptr) {
            setvbuf(logFile, nullptr, _IOLBF, 0);
            logFileSize += fprintf(logFile, "=== continued, pid %d ===\n",
                                   static_cast<int>(getpid()));
        }
    }
}

bool redirectStdioToFile(const std::string &path) {
    // Truncating, not appending, and deliberately: this is the whole of the app's output,
    // it is the run in front of you that is being debugged, and the previous run's copy is
    // in <path>.1 the moment this one grows past the ceiling. Appending here would mean a
    // television that restarts an app in a loop hands you a file whose first megabyte is
    // about a process that died an hour ago.
    if (std::freopen(path.c_str(), "w", stdout) == nullptr) {
        return false;
    }
    // stderr onto the same descriptor rather than a second freopen: one file, one offset,
    // and the two streams stay interleaved in the order they were written - which is the
    // only way to line a [js error] up against the glog line that preceded it.
    dup2(fileno(stdout), fileno(stderr));
    stdioPath = path;
    return true;
}

void capRedirectedStdio() {
    if (stdioPath.empty() || ceiling() <= 0 || sizeOf(stdout) < ceiling()) {
        return;
    }
    // The open descriptor follows the rename, so everything written between here and the
    // freopen below lands in the .1 rather than in nothing.
    rollAside(stdioPath);
    if (std::freopen(stdioPath.c_str(), "w", stdout) == nullptr) {
        // Rare, and there is nothing useful to do about it: the old descriptor is gone and
        // saying so has nowhere to go either. Forget the path so this stops trying.
        stdioPath.clear();
        return;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    dup2(fileno(stdout), fileno(stderr));
    fprintf(stderr, "=== %s log rolled, the previous %ld KB is in %s.1 ===\n",
            stamp().c_str(), ceiling() / 1024, stdioPath.c_str());
}

}  // namespace facebook::react::webos
