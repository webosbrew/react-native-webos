/*
 * The one line that has to get out when nothing else can.
 *
 * Two places in this port have something to say that the person who needs to read it will
 * never see on a console: app/abiguard.cpp refusing to start on the wrong qreal ABI, and
 * app/main.cpp failing to open the log file that everything else in the process writes to.
 * SAM gives a native app no console - stdout is whatever the launcher handed over and
 * stderr is /dev/null - so on a television both of those are a black screen and no
 * explanation anywhere. Both used to call syslog(3), and syslog does get out of the jail,
 * but it lands in /var/log/legacy-log. Measured on uh6100 (webOS 3.4.0): a SAM-launched
 * app's syslog line is in legacy-log and is NOT in /var/log/messages, which is the file
 * everyone actually greps and the first place anyone looks. A diagnostic nobody finds is
 * not much better than one that was never written.
 *
 * PmLogLib is where webOS itself logs, and it is what reaches /var/log/messages. That is
 * the whole reason for this file. compat/glog_init.cpp carries the same intent as a TODO
 * for React Native's own glog output; this is only the two startup diagnostics, not that.
 *
 * WHICH ENTRY POINT, and why NOT the deprecated one. Checked against all 14 firmware dumps
 * in /usr/share/webosbrew/compat-checker/data, which is every set this port claims to run
 * on: PmLogGetContext, PmLogPrint_, PmLogString_, PmLogVPrint_ AND _PmLogMsgKV are exported
 * by all 14, webOS 1's libPmLogLib.so.3.0.2 included. libPmLogLibCpp is missing from five of
 * them, so the C++ wrapper is out.
 *
 * PmLogPrint_ was the obvious pick - simplest signature, and "deprecated" looked like a
 * style objection. It is not. PmLogPrint_ and PmLogString_ are the LEGACY api, and pmlogd
 * files everything that arrives through them under the context named "legacy-log", which
 * default.conf routes to /var/log/legacy-log - the same place plain syslog(3) ends up, and
 * the file this whole exercise exists to get out of. Measured on uh6100, the refusal came
 * out as:
 *
 *   user.err rn-app [] legacy-log  [abi] refusing to start: built for qreal=float ...
 *
 * in legacy-log, and was absent from messages. The third field is the context, and it says
 * legacy-log no matter what context is passed in. So _PmLogMsgKV it is - the one the
 * PmLogError/PmLogMsg macros expand to - which respects the context it is given.
 *
 *   libPmLogLib.so is on all 14, SONAME libPmLogLib.so.3 on every one of them - the file
 *   is 3.0.2 on the oldest (webOS 1, 03.23.06.01) and 3.3.0 on current firmware, and the
 *   SONAME did not move across that. So the version to dlopen is not a guess.
 *
 *   libPmLogLibCpp is NOT on all of them - it is missing from five, the webOS 1 set among
 *   them - so the C++ wrapper is not available to this port at all.
 *
 *   PmLogGetContext, PmLogPrint_, PmLogString_ and PmLogVPrint_ are exported by all 14.
 *
 * PmLogPrint_ is marked deprecated in PmLogLib.h in favour of the key-value macros. It is
 * used anyway, because it and PmLogString_ are the only message entry points that exist
 * everywhere this port runs, and because a fixed pair of one-off startup failures has no
 * key-value structure to express. There is no version check here and no fallback between
 * two APIs: one call that works on all 14 is simpler than two that each work on some.
 *
 * WHY dlopen RATHER THAN A LINK. app/abiguard.cpp runs before Qt exists and has to stay
 * free of heavy headers for the reason its own comment gives; app/compat.cpp beside it and
 * platform/WebOSGL.cpp both already reach system libraries this way and include nothing
 * but <dlfcn.h>. A DT_NEEDED would additionally need the .so in the SDK sysroot and a stub
 * in the qt5-tv style to link against, and would turn a missing library into a process
 * that does not start - for a diagnostic. dlopen needs neither and degrades to syslog.
 *
 * WHY HEADER-ONLY, static inline. In a compat build app/main.cpp is compiled TWICE, once
 * against each Qt ABI, and each copy is sealed so that everything it defines is local to
 * it and invisible to the other (cmake/seal.cmake, wired up in app/CMakeLists.txt under
 * `if (RN_WEBOS_COMPAT)`). A shared .cpp exporting one rn_webos_report that both halves
 * called is precisely the shape the sealing exists to prevent. static inline gives every
 * translation unit its own copy of the code and its own statics, so there is nothing to
 * collide and nothing for objcopy to have an opinion about.
 */
#pragma once

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <syslog.h>

// Declared here rather than by including <PmLogLib.h>, which is the same rule as the rest
// of this file: no header of anybody else's. PmLogContext is a typedef for a pointer to an
// opaque struct, so void * is the same thing by another name, and PmLogErr is an enum -
// int under the C ABI these were compiled with. kPmLogLevel_Error is 3.
// _PmLogMsgKV, spelled out from PmLogLib.h:1073. The zero-key-value wrapper in PmLogMsg.h
// expands to _PmLogMsgKV(ctx, level, 0, msgid, 0, NULL, NULL, fmt, ...), which is exactly
// the call below.
typedef int (*rn_webos_pmlog_msgkv_fn)(void *context, int level, unsigned int flags,
                                       const char *msgid, size_t kvCount,
                                       const char *checkKeywords, const char *checkFormats,
                                       const char *fmt, ...);

enum { kRnWebOSPmLogError = 3 };

// The message, already formatted, into PmLog. Returns whether it got there.
//
// The handle is opened once and never closed. PmLogLib holds a connection to pmlogd, so
// dlclose'ing it straight after the write would unmap the thing that owes us the flush - to
// save one mapping, on a path that runs at most twice in the life of a process and usually
// never.
//
// Only PmLogPrint_ is resolved. PmLogGetContext is not needed and deliberately not called:
// the context this writes to is the default one, which is a constant rather than something
// to look up - see below.
static inline int rn_webos_report_pmlog(const char *msgid, const char *message) {
    static void *library = nullptr;
    static rn_webos_pmlog_msgkv_fn logMsg = nullptr;
    static bool resolved = false;

    if (!resolved) {
        resolved = true;
        library = dlopen("libPmLogLib.so.3", RTLD_LAZY | RTLD_LOCAL);
        if (library != nullptr) {
            logMsg = reinterpret_cast<rn_webos_pmlog_msgkv_fn>(dlsym(library, "_PmLogMsgKV"));
        }
    }
    if (logMsg == nullptr) {
        return 0;
    }

    // The DEFAULT context, which is NULL. pmlogd routes by context, and /etc/pmlog.d is on
    // the read-only rootfs - an ipk installs to /media/developer and cannot put a config
    // there - so an app cannot register a context of its own. default.conf on uh6100 sends
    // <default> to the stdlog output, which is /var/log/messages, and that is the only
    // route out of an app. The process name still identifies us in the line, and the
    // message carries its own [abi] / [log] tag.
    //
    // kPmLogDefaultContext is ((PmLogContext) NULL) - PmLogLib.h:234 - spelled out here
    // rather than fetched, which is also why PmLogGetContext is never resolved.
    void *const context = nullptr;
    // flags 0, no key-values, no keyword or format checking - the message is already one
    // formatted string. "%s" and not the caller's format: handing an arbitrary string to
    // something variadic as a format is the classic way to turn a diagnostic into a crash.
    logMsg(context, kRnWebOSPmLogError, 0, msgid, 0, nullptr, nullptr, "%s", message);
    return 1;
}

// The message, everywhere it can go. rn_webos_report also prints to stderr;
// rn_webos_report_quiet does not, for a caller that has already printed its own longer
// wording there and would otherwise say it twice.
static inline void rn_webos_report(const char *msgid, const char *fmt, ...)
        __attribute__((format(printf, 2, 3)));
static inline void rn_webos_report_quiet(const char *msgid, const char *fmt, ...)
        __attribute__((format(printf, 2, 3)));

static inline void rn_webos_report_impl(bool alsoStderr, const char *msgid,
                                       const char *fmt, va_list args) {
    // Fixed buffer, truncating. Both callers are startup failures - one of them is on its
    // way to exit() and the other has just discovered it cannot open a file - so a malloc
    // here would be a new way for the reporting of a failure to fail, and a few hundred
    // bytes is more than either message uses.
    char message[512];
    vsnprintf(message, sizeof(message), fmt, args);

    if (!rn_webos_report_pmlog(msgid, message)) {
        // Belt and braces rather than a live path: PmLogLib is on all 14 dumps, so this
        // fires only on something that is not a television - or on a set stranger than any
        // that has been looked at - and legacy-log is better than nowhere.
        syslog(LOG_ERR, "%s", message);
    }
    if (alsoStderr) {
        // Always, in addition, because the by-hand case is the one where a person is
        // watching: `jailer -t native_devmode -i <appid> -p <appdir> <appdir>/rn-app` has a
        // real stderr, and that is how one runs this to watch it start.
        fprintf(stderr, "%s\n", message);
    }
}

static inline void rn_webos_report(const char *msgid, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    rn_webos_report_impl(true, msgid, fmt, args);
    va_end(args);
}

static inline void rn_webos_report_quiet(const char *msgid, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    rn_webos_report_impl(false, msgid, fmt, args);
    va_end(args);
}
