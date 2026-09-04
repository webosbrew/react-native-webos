/*
 * glog, on a television.
 *
 * React Native's glog_init is Android-only - ReactAndroid/src/main/jni/first-party/
 * fbgloginit routes glog into Android's liblog - but ReactCommon links the target
 * unconditionally. This is the webOS stand-in, and it does the same job against the same
 * problem: the platform's log is not stderr, and glog does not know that.
 *
 * WHY glog IS THE API AND NOT A FACILITY OF OUR OWN. ReactCommon already logs through
 * glog - a warning out of ReactInstance.cpp reached the uh6100 log as
 * `W0904 ... ReactInstance.cpp:267`, and there are hundreds more where that came from - so
 * a sink here catches React Native's output as well as this port's. A logging facility of
 * this port's own would have caught only half of it, and would have been a second thing to
 * learn beside the one every C++ file in ReactCommon already uses.
 *
 * WHERE IT GOES. platform/PmLog.h is the transport, and its header comment is the long
 * version: PmLogLib is what webOS itself logs through, it reaches /var/log/messages, and
 * it is the only route out of a SAM jail that lands somewhere anyone looks. syslog(3) also
 * escapes and puts the line in /var/log/legacy-log instead, which is the file this
 * arrangement exists to get out of.
 *
 *   ares-shell -d <tv> -r "grep REACTINSTANCE /var/log/messages"
 *
 * NOT PmLogPrint_, not a context of our own, not a link against libPmLogLib - see
 * platform/PmLog.h for each of those, all three of which were measured rather than guessed.
 */
#include "glog_init.h"

#include <mutex>

#include <glog/logging.h>

#include "PmLog.h"

namespace {

// glog's four severities onto PmLog's, which are syslog's numbers.
//
// FATAL becomes Critical rather than Error because glog's FATAL is not a message, it is an
// abort: the line is the last thing the process says. Everything else is one for one -
// ERROR to err, WARNING to warning, INFO to info - so `user.warn` in /var/log/messages
// means exactly what a W-prefixed glog line means, and a level filter set on the television
// selects the same set of lines it would select anywhere else.
int toPmLogLevel(google::LogSeverity severity) {
    switch (severity) {
    case google::GLOG_INFO:
        return kRnWebOSPmLogInfo;
    case google::GLOG_WARNING:
        return kRnWebOSPmLogWarning;
    case google::GLOG_ERROR:
        return kRnWebOSPmLogError;
    case google::GLOG_FATAL:
        return kRnWebOSPmLogCritical;
    default:
        return kRnWebOSPmLogError;
    }
}

// The source file the line came from, as PmLog's msgid: HeapLog.cpp -> HEAPLOG.
//
// The msgid is the field PmLogCtl and a grep over /var/log/messages select on, so it is
// what makes one subsystem's output findable among everything else a television is logging
// - and glog has already worked out which file a line came from, which is the answer
// nobody then has to remember to pass. Every LOG() in this port and in ReactCommon gets a
// usable one for free, and no call site carries a tag it could forget to update.
//
// Upcased by hand rather than with toupper(3), which is locale-dependent and would be a
// surprising thing for a log line to be. PmLog wants a short uppercase identifier of
// letters, digits and underscores, so anything else - the dot before the extension, the
// dashes in a vendored filename - becomes an underscore, and the extension is dropped
// because .CPP on the end of every msgid would say nothing. 32 bytes because that is
// PmLogLib's own msgid limit.
void toMsgId(const char *baseFilename, char *out, size_t size) {
    size_t used = 0;
    for (size_t i = 0; baseFilename != nullptr && baseFilename[i] != '\0' && used + 1 < size;
         ++i) {
        const char c = baseFilename[i];
        if (c == '.') {
            break;
        }
        if (c >= 'a' && c <= 'z') {
            out[used++] = static_cast<char>(c - 'a' + 'A');
        } else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            out[used++] = c;
        } else {
            out[used++] = '_';
        }
    }
    if (used == 0 && size > 0) {
        // A message with no filename is not a message with no msgid: PmLogLib rejects an
        // empty one, and the line would be dropped rather than merely hard to find.
        const char fallback[] = "GLOG";
        for (size_t i = 0; fallback[i] != '\0' && used + 1 < size; ++i) {
            out[used++] = fallback[i];
        }
    }
    out[used] = '\0';
}

// Every glog line, into PmLog.
//
// send() is called with glog's own log mutex held, and glog's documentation is explicit
// that it may not LOG() or CHECK() from in here. Nothing below does: it formats into a
// stack buffer and hands the result to dlopen'd PmLogLib, which is the whole of it.
//
// The message arrives WITHOUT glog's prefix and without the trailing newline - glog strips
// both before calling a sink - so what reaches /var/log/messages is the message text, with
// the file in the msgid and the timestamp, process and priority supplied by pmlogd. The
// full `W0904 12:00:00.123456 805 ReactInstance.cpp:267]` prefix is still on the stderr
// copy, which is where a person watching a by-hand run reads it.
class PmLogSink : public google::LogSink {
public:
    void send(google::LogSeverity severity, const char *fullFilename,
              const char *baseFilename, int line, const struct ::tm *tmTime,
              const char *message, size_t messageLength) override {
        (void)fullFilename;
        (void)line;
        (void)tmTime;

        // Fixed buffer, truncating, on the stack. A log line is not worth a malloc, and
        // the lines most worth reading are the ones written while something is already
        // going wrong - where an allocation is a new way for the reporting of a failure to
        // fail. 1 KB is more than any line this port or ReactCommon writes.
        char text[1024];
        snprintf(text, sizeof(text), "%.*s", static_cast<int>(messageLength), message);

        char msgid[32];
        toMsgId(baseFilename, msgid, sizeof(msgid));
        rn_webos_pmlog(toPmLogLevel(severity), msgid, text);
    }
};

}  // namespace

namespace facebook::react::gloginit {

void initialize(const char *programName) {
    // Once, whoever asks. In a compat build app/main.cpp is compiled twice into two sealed
    // halves and only the half matching the television's Qt ABI ever runs, so in practice
    // this is called exactly once - but the halves are sealed object files and libglog.a is
    // linked into the executable ONCE, after them, so the glog they share is one copy with
    // one sink list. call_once is what makes that safe to say rather than merely likely.
    static std::once_flag flag;
    std::call_once(flag, [programName]() {
        // Before anything else, because glog says so itself: a LOG() before this prints
        // `WARNING: Logging before InitGoogleLogging() is written to STDERR` and then goes
        // to stderr, which on a television is /dev/null. That warning was in the uh6100
        // log, which is how this was noticed.
        google::InitGoogleLogging(programName != nullptr ? programName : "rn-app");

        // Never a file. glog's default destination is /tmp/<program>.<severity>.<date>,
        // one file per severity, unrotated and uncapped - which on webOS is tmpfs, so it
        // is the same mistake the /tmp/<appid>.log redirect was making and this port has
        // just stopped making. logtostderr also happens to be the flag that keeps sinks
        // working: glog's SendToLog takes the `FLAGS_logtostderr || !initialised` branch,
        // which writes stderr and calls LogToSinks and touches no file at all
        // (third-party/src/glog/glog-0.3.5/src/logging.cc:1374).
        //
        // So one flag buys both halves of what is wanted - PmLog through the sink, and a
        // stderr copy with glog's full prefix on it for the by-hand case, which is
        // `jailer -t native_devmode -i <appid> -p <appdir> <appdir>/rn-app` and is the one
        // situation where somebody is actually watching a console. Under SAM that copy
        // costs a write to /dev/null; with RN_WEBOS_LOG=<path> it goes to the file.
        FLAGS_logtostderr = true;

        // Leaked deliberately, and it is not a leak that grows: glog holds the pointer in
        // a process-wide list for the life of the process, RemoveLogSink is never called,
        // and a sink destroyed while glog still had it would be a use-after-free on the
        // next line anyone logged - including the ones written on the way out.
        google::AddLogSink(new PmLogSink());
    });
}

}  // namespace facebook::react::gloginit
