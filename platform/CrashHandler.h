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

// Prints what the GPU actually is and what it can do, once, on the render thread.
//
// Every question about what this renderer may attempt - whether a blend mode can read the
// backdrop, whether a texture may be non-power-of-two, how many uniforms a shader may use -
// is answered by the driver and by nothing else. Guessing at it from the Qt version is how
// a port ends up with a shader that links on a desk and fails on a television.
//
// Off unless asked for: `-p glLog=1`, or RN_WEBOS_GL=1 anywhere.
void reportOpenGLCapabilities();

}  // namespace facebook::react::webos
