/*
 * What a crash prints on a television.
 *
 * A fault produces a system dialog and a gzipped core file nobody can read, so the process
 * reports itself: a backtrace, the faulting address, the link register - which names the
 * caller when the pc is garbage - and where each library was loaded.
 *
 * Shared with the host target because a crash on a desktop is no more legible by default,
 * and because the only way to know the unwinder works is to make something crash.
 */
#pragma once

namespace facebook::react::webos {

void installCrashHandler();

}  // namespace facebook::react::webos
