/*
 * The JavaScript runtime this platform builds, and why it is not React Native's.
 *
 * React Native's own HermesInstance::createJSRuntime asks Hermes for a 3 GB max heap -
 * `withMaxHeapSize(3072 << 20)`, which overflows int on the way there. Harmless on 64-bit
 * Android; fatal on a television, where this is a 32-bit process with a few hundred
 * megabytes to work with, and the runtime dies before it finishes being built.
 *
 * JSRuntime is a two-method interface, so a platform can simply supply its own. Doing that
 * also decouples this port from HermesInstance entirely, which is worth having: that class
 * is where React Native pins Hermes behaviour it expects, and a platform that goes around
 * it can choose its own Hermes.
 *
 * What it configures, and why that is not one constant any more, is HeapConfiguration
 * below.
 */
#pragma once

#include <react/runtime/JSRuntimeFactory.h>

#include <cstdint>
#include <memory>
#include <string>

namespace facebook::react::webos {

// The ceiling this port shipped from its first commit until #73, and now the ceiling only
// for a machine that has memory to spare.
//
// The comment it used to carry said "a quarter of what a 1.3 GB television has". Both
// halves were wrong. A uh6100 reports `MemTotal: 1101696 kB` - 1.05 GB, not 1.3 - and TOTAL
// is not the quantity a heap ceiling has any business being derived from: the same set
// reports `MemFree: 120580 kB` with an app running, so this number permitted Hermes to grow
// to more than double what the television could actually give it. It is kept, as the
// UPPER BOUND of the adaptive rule below, for one reason: a desktop with gigabytes free
// then gets exactly the configuration it got before this change, so nothing that was ever
// measured on the host has to be re-measured, and only a device that cannot honour 256 MB
// is reined in.
inline constexpr uint32_t kMaxHeapSizeBytes = 256 << 20;

// What the GC was actually configured with, and where the figures came from. Assembled
// once at startup, logged unconditionally, and then handed to Hermes.
//
// It is a struct rather than four locals inside makeJSRuntime because the log line is the
// point: a heap sized by a rule nobody can see is worse than a heap sized by a constant.
// Whoever reads a memory trace six months from now needs to be able to tell, from the log
// beside it, which numbers that run was using and which input produced them.
struct HeapConfiguration {
    // Straight into hermes::vm::GCConfig::Builder.
    uint32_t maxHeapBytes = kMaxHeapSizeBytes;
    uint32_t initHeapBytes = 32u << 20;  // Hermes' own default.
    uint32_t minHeapBytes = 0;           // Hermes' own default; see JSRuntimeFactory.cpp.
    // NOT Hermes' 0.5. Provisional, pending the device sweep; see JSRuntimeFactory.cpp.
    double occupancyTarget = 0.75;
    // ::hermes::vm::ReleaseUnused, as an int so this header does not drag Hermes in.
    int releaseUnused = 1;  // kReleaseUnusedOld, Hermes' own default.

    // The input, kept so the log line can show its working.
    long availableKb = -1;         // what the rule was derived from, or -1 when unreadable
    std::string availableField;    // "MemAvailable", "MemFree", or "none" - see JSRuntimeFactory.cpp
    std::string meminfoPath;       // normally /proc/meminfo; see RN_WEBOS_GC_MEMINFO
    std::string overrides;         // which fields an env var or launch parameter forced
};

// The configuration this process will use, computed once and cached. Reads /proc/meminfo
// and the RN_WEBOS_GC_* environment variables; see JSRuntimeFactory.cpp for the derivation
// and for what each knob is for.
const HeapConfiguration &heapConfiguration();

std::unique_ptr<JSRuntime> makeJSRuntime();

}  // namespace facebook::react::webos
