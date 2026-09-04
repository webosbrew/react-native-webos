/*
 * Everything JavaScript said, in a file.
 *
 * The primary sink for a console message is and remains stderr: platform/ReactHost.cpp's
 * console binding prints every console call as it happens, and ExceptionsManager prints
 * every error and every unhandled rejection, which is where a warning wants to be caught -
 * in the output of the run that produced it, in front of whoever started it. This is the
 * second copy, for the one machine where that stream has no reader.
 *
 * That machine is the television. SAM sends a native app's stdout and stderr nowhere at
 * all, and on at least some firmware they do not reach /var/log/messages either, so an app
 * that fails at startup fails silently. The [js error] line explaining why an app went
 * black is written, correctly, into nothing. A file the app opens itself is the only sink
 * that survives that, and it is the reason this exists at all; on a desktop it is a
 * convenience, and rn-host leaves it off unless --log-file asks.
 *
 * It also owns the OTHER log - the one stdout and stderr are redirected into on a
 * television - because both are files this port opens on tmpfs and both need the same
 * ceiling, and one place that knows how to roll a log over is better than two that
 * disagree. See redirectStdioToFile below.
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

// The other log this port writes, and the one that actually got large: on a television
// app/main.cpp sends stdout and stderr - the app's own fprintfs, React Native's glog, every
// [js error] - to /tmp/<exe>.log, because SAM gives a native app no console at all. This
// opens that file and, unlike the plain freopen it replaces, holds it to a ceiling.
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
// timer. app/main.cpp does exactly that; the ceiling is therefore approximate to within one
// interval's worth of output, which is the trade for not intercepting every write.
void capRedirectedStdio();

}  // namespace facebook::react::webos
