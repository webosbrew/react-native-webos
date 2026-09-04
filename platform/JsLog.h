/*
 * Everything JavaScript said, in a file.
 *
 * The primary sink for a console message is and remains stderr: platform/ReactHost.cpp's
 * console binding prints every console call as it happens, and ExceptionsManager prints
 * every error and every unhandled rejection, which is where a warning wants to be caught -
 * in the output of the run that produced it, in front of whoever started it. This is the
 * second copy, for the one machine where that stream has no reader.
 *
 * That machine is the television. SAM sends a native app's stdout and stderr nowhere at all
 * - stdout is whatever the launcher handed over, stderr is /dev/null - so an app that fails
 * at startup fails silently, and the [js error] line explaining why it went black is
 * written, correctly, into nothing.
 *
 * This file used to claim to be the only sink that survives that. It is not, and has not
 * been since compat/glog_init.cpp started forwarding glog into PmLog: PmLogLib is what
 * webOS itself logs through, it reaches /var/log/messages, and it is where a line goes now
 * when nobody has asked for a file. What is left here is the file, for the times somebody
 * wants one - rn-host's --log-file, and the RN_WEBOS_LOG=<path> redirect below, neither of
 * which happens unless it is asked for. Writing a log on tmpfs at every launch on the
 * chance that someone might read it was the previous default, and it was the wrong one.
 *
 * It also owns the OTHER log - the one stdout and stderr are redirected into when
 * RN_WEBOS_LOG names a path - because both are files this port opens, usually on tmpfs, and
 * both need the same ceiling; one place that knows how to roll a log over is better than
 * two that disagree. See redirectStdioToFile below.
 *
 * Its own translation unit, and deliberately Qt-free, because of who has to reach it:
 * ExceptionsManager lives in react_webos_platform, which cmake/platform.cmake keeps clear
 * of Qt so the headless probes can link it without a display, while the console binding
 * lives in the Qt layer - which a compat build compiles TWICE and seals, so a header-only
 * inline variable would give each sealed half its own file handle and only one of them the
 * open file. One definition, in the half both can see.
 */
#pragma once

#include <string>

namespace facebook::react::webos {

// Open (or reopen) the file every subsequent writeJsLog goes to. False if it cannot be
// opened, which rn-host treats as a reason not to start: a run asked to be recorded and
// silently was not is worse than a run that refused.
//
// Held to the same ceiling as the stdio log below, and for the same reason: this one
// APPENDS across runs, so a television that restarts an app in a loop would otherwise grow
// it for ever.
bool openJsLogFile(const std::string &path);

// One line: timestamp, level, message. A no-op when no file is open, which is the normal
// case, so callers need no flag of their own.
//
// Levels are the console polyfill's own names - trace, info, warn, error - plus fatal for
// an unhandled exception and stack for the frames beneath one, so that `grep ' error '`
// over the file finds the errors and nothing that merely belongs to one.
void writeJsLog(const char *level, const std::string &text);

// The other log this port writes, and the one that actually got large: everything the
// process prints - the app's own fprintfs, React Native's glog, every [js error] - into one
// file, by pointing stdout and stderr at it. This opens that file and, unlike the plain
// freopen it replaces, holds it to a ceiling.
//
// OPT-IN now, and only ever from RN_WEBOS_LOG=<path>. app/main.cpp did this on every
// television launch, to /tmp/<appid>.log, because SAM gives a native app no console at all;
// PmLog answers that instead, and this is what someone reaches for when they want the whole
// stream in one file they can pull off the set. app/main.cpp's block says the rest.
//
// The ceiling matters because /tmp on webOS is tmpfs, which is RAM. A log with no cap on a
// filesystem with no disk is an app slowly eating the memory it is meant to be rendering
// with, and the app that does it is the well-behaved one that logs.
//
// Returns false if the file cannot be opened, in which case stdout and stderr are left
// alone - a console is worth more than no output at all.
bool redirectStdioToFile(const std::string &path);

// Roll that file over if it has passed the ceiling. Nothing here sees the writes - they are
// ordinary fprintf calls straight down a descriptor - so the size has to be looked at
// rather than counted, which is one fstat and is why this is cheap enough to call on a
// timer. app/main.cpp does exactly that, and only when redirectStdioToFile actually opened
// something: no RN_WEBOS_LOG, no timer, no fstat every ten seconds for the rest of the run.
// A call with nothing redirected returns immediately in any case. The ceiling is therefore
// approximate to within one interval's worth of output, which is the trade for not
// intercepting every write.
void capRedirectedStdio();

}  // namespace facebook::react::webos
