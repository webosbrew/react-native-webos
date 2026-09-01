#include "JsLog.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <unistd.h>

namespace facebook::react::webos {

namespace {

// A FILE* rather than an ofstream because every caller is already writing the same line to
// stderr with fprintf, and one format string serving both is one place for the format to
// be wrong rather than two.
FILE *logFile = nullptr;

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
    logFile = fopen(path.c_str(), "a");
    if (logFile == nullptr) {
        return false;
    }
    // Line buffered. The run this file exists to explain is the run that ended badly, and a
    // buffer thrown away by a segfault or by SAM killing the app takes the last few lines
    // with it - which are the only ones that were going to say what happened.
    setvbuf(logFile, nullptr, _IOLBF, 0);
    // Which process wrote what follows. Appending means several runs share one file, and
    // nothing else in it marks where one ended and the next began.
    fprintf(logFile, "\n=== %s pid %d ===\n", stamp().c_str(), static_cast<int>(getpid()));
    return true;
}

void writeJsLog(const char *level, const std::string &text) {
    if (logFile == nullptr) {
        return;
    }
    // Fixed-width level so the messages line up under each other when the file is read by
    // eye, which is most of the time it is read at all.
    fprintf(logFile, "%s %-5s %s\n", stamp().c_str(), level, text.c_str());
}

}  // namespace facebook::react::webos
