/*
 * Everything JavaScript said, in a file.
 *
 * The primary sink for a console message is and remains stderr: platform/ReactHost.cpp's
 * console binding prints every console call as it happens, and ExceptionsManager prints
 * every error and every unhandled rejection, which is where a warning wants to be caught -
 * in the output of the run that produced it, in front of whoever started it. This is the
 * second copy, for the one machine where that stream has no reader.
 *
 * That machine is the television. SAM gives a native app no console at all, and on at
 * least some firmware its stderr does not reach /var/log/messages either - see
 * docs/PORTING.md, "A native app has no console". The [js error] line explaining why an
 * app went black is written, correctly, into nothing. A file the app opens itself is the
 * only sink that survives that, and it is the reason this exists at all; on a desktop it
 * is a convenience, and rn-host leaves it off unless --log-file asks.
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
bool openJsLogFile(const std::string &path);

// One line: timestamp, level, message. A no-op when no file is open, which is the normal
// case, so callers need no flag of their own.
//
// Levels are the console polyfill's own names - trace, info, warn, error - plus fatal for
// an unhandled exception and stack for the frames beneath one, so that `grep ' error '`
// over the file finds the errors and nothing that merely belongs to one.
void writeJsLog(const char *level, const std::string &text);

}  // namespace facebook::react::webos
