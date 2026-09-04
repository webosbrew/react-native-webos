/*
 * The way out of the jail: PmLog.
 *
 * SAM gives a native app no console. stdout is whatever the launcher handed over and
 * stderr is /dev/null, so on a television every fprintf this port makes goes nowhere
 * unless something catches it. For a while what caught it was a redirect of stdout and
 * stderr into /tmp/<appid>.log that app/main.cpp installed at startup. That worked, and it
 * was still the wrong default: /tmp on webOS is tmpfs, so the log was RAM the app was
 * meant to be rendering with; the file was inside one app's jail and invisible to anything
 * that did not know to go and look; and it was a second, parallel log beside the one every
 * other component on the set already writes to. The redirect is opt-in now
 * (RN_WEBOS_LOG=<path>, see app/main.cpp) and PmLog is the facility of record.
 *
 * PmLogLib is where webOS itself logs, it is what reaches /var/log/messages, and PmLogCtl
 * can filter it. Two things use this header:
 *
 *   compat/glog_init.cpp installs a google::LogSink that forwards every glog line into
 *   here. That is the bulk of it - ReactCommon logs through glog, so does this port, and
 *   one sink catches both.
 *
 *   app/abiguard.cpp calls rn_webos_report_quiet directly, because it runs before glog is
 *   initialised and its whole job is to speak when nothing else can.
 *
 * WHY NOT syslog(3). syslog does get out of the jail - /dev/log is bound into it - but it
 * lands in /var/log/legacy-log. Measured on uh6100 (webOS 3.4.0): a SAM-launched app's
 * syslog line is in legacy-log and is NOT in /var/log/messages, which is the file everyone
 * actually greps and the first place anyone looks. A diagnostic nobody finds is not much
 * better than one that was never written. syslog survives below only as the fallback for a
 * machine that has no PmLogLib at all, which means the desktop host.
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
 * the file this whole exercise exists to get out of. Measured on uh6100, the ABI refusal
 * sent through PmLogPrint_ came out as:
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
 * WHY dlopen RATHER THAN A LINK. app/abiguard.cpp runs before Qt exists and has to stay
 * free of heavy headers for the reason its own comment gives; app/compat.cpp beside it and
 * platform/WebOSGL.cpp both already reach system libraries this way and include nothing
 * but <dlfcn.h>. A DT_NEEDED would additionally need the .so in the SDK sysroot and a stub
 * in the qt5-tv style to link against, and would turn a missing library into a process that
 * does not start - for a diagnostic. dlopen needs neither and degrades to syslog, which is
 * also what makes this header safe to compile into the desktop host and the headless
 * probes: they have no libPmLogLib and never will, and `readelf -d` on the television
 * binary still lists none either.
 *
 * WHY HEADER-ONLY, static inline, and why it is in platform/ rather than app/. Two
 * constraints, both of them about who has to reach it.
 *
 *   platform/JsLog.h explains the first: react_webos_platform is deliberately kept clear of
 *   Qt so the headless probes can link it without a display. This header is dlfcn and libc
 *   and nothing else, so anything in the tree can include it.
 *
 *   The second is the sealing. In a compat build app/main.cpp and the whole Qt layer are
 *   compiled TWICE, once against each Qt ABI, and each copy is sealed so that everything it
 *   defines is local to it and invisible to the other (cmake/seal.cmake, wired up in
 *   app/CMakeLists.txt under `if (RN_WEBOS_COMPAT)`). A shared .cpp exporting one
 *   rn_webos_report that both halves called is precisely the shape the sealing exists to
 *   prevent. static inline gives every translation unit its own copy of the code and its
 *   own statics, so there is nothing to collide and nothing for objcopy to have an opinion
 *   about.
 *
 * It lived in app/ while abiguard was its only caller. The glog sink is in compat/ and the
 * tagged call sites are in platform/, so it moved to the one directory both of those
 * already have on their include path.
 */
#pragma once

#include <dlfcn.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <syslog.h>

// Declared here rather than by including <PmLogLib.h>, which is the same rule as the rest
// of this file: no header of anybody else's. PmLogContext is a typedef for a pointer to an
// opaque struct, so void * is the same thing by another name, and PmLogErr is an enum -
// int under the C ABI these were compiled with.
// _PmLogMsgKV, spelled out from PmLogLib.h:1073. The zero-key-value wrapper in PmLogMsg.h
// expands to _PmLogMsgKV(ctx, level, 0, msgid, 0, NULL, NULL, fmt, ...), which is exactly
// the call below.
typedef int (*rn_webos_pmlog_msgkv_fn)(void *context, int level, unsigned int flags,
                                       const char *msgid, size_t kvCount,
                                       const char *checkKeywords, const char *checkFormats,
                                       const char *fmt, ...);

// PmLog's levels, which are syslog's numbers, which are what pmlogd writes into the
// priority field of the line in /var/log/messages - so an Error here is `user.err` there
// and greppable as such. Spelled out rather than included for the reason above;
// kPmLogLevel_Critical is 2 and they run to kPmLogLevel_Debug at 7.
//
// Four of the eight are used. compat/glog_init.cpp maps glog's four severities onto them -
// INFO to Info, WARNING to Warning, ERROR to Error, FATAL to Critical - and app/abiguard
// uses Error. Notice, Alert and Emergency have no caller: nothing in a television app is
// an emergency.
enum {
    kRnWebOSPmLogCritical = 2,
    kRnWebOSPmLogError = 3,
    kRnWebOSPmLogWarning = 4,
    kRnWebOSPmLogInfo = 6,
    kRnWebOSPmLogDebug = 7,
};

// The message, already formatted, into PmLog. Returns whether it got there.
//
// The handle is opened once and never closed. PmLogLib holds a connection to pmlogd, so
// dlclose'ing it straight after a write would unmap the thing that owes us the flush.
//
// Only _PmLogMsgKV is resolved. PmLogGetContext is not needed and deliberately not called:
// the context this writes to is the default one, which is a constant rather than something
// to look up - see below.
static inline int rn_webos_pmlog(int level, const char *msgid, const char *message) {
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
    // route out of an app. The process name still identifies us in the line, and the msgid
    // says which part of the code the message came from.
    //
    // kPmLogDefaultContext is ((PmLogContext) NULL) - PmLogLib.h:234 - spelled out here
    // rather than fetched, which is also why PmLogGetContext is never resolved.
    void *const context = nullptr;
    // flags 0, no key-values, no keyword or format checking - the message is already one
    // formatted string. "%s" and not the caller's format: handing an arbitrary string to
    // something variadic as a format is the classic way to turn a diagnostic into a crash.
    logMsg(context, level, 0, msgid, 0, nullptr, nullptr, "%s", message);
    return 1;
}

// The two startup diagnostics that cannot go through glog.
//
// app/abiguard.cpp's refusal happens before Qt, before QGuiApplication and before
// compat/glog_init.cpp has installed anything, and app/main.cpp's RNLOGOPENFAIL is reported
// from the same stretch of startup. Both are one-off failures with a msgid of their own -
// RNABIMISMATCH, RNLOGOPENFAIL - that somebody greps for by name, rather than a subsystem's
// running commentary; the sink would give them the msgid of the file they were written in
// and put them behind an initialisation that has not happened yet.
//
// rn_webos_report prints to stderr as well; rn_webos_report_quiet does not, for a caller
// that has already printed its own longer wording there and would otherwise say it twice.
// Both are Error, because both are.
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

    if (!rn_webos_pmlog(kRnWebOSPmLogError, msgid, message)) {
        // Belt and braces rather than a live path: PmLogLib is on all 14 dumps, so this
        // fires only on something that is not a television - and legacy-log is better than
        // nowhere on anything that is.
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
