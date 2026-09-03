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
    // Hermes' own default. 0.75 was measured on a desktop and shipped briefly; the device
    // runs that followed showed no difference at all between 0.25, 0.5 and 0.75 - heapSize
    // never left its first segment in any of them - so the sweep that chose it was measuring
    // a machine the port does not run on. RN_WEBOS_GC_OCCUPANCY still sets it for whoever
    // has a workload that can tell the difference. See #73.
    double occupancyTarget = 0.5;
    // ::hermes::vm::ReleaseUnused, as an int so this header does not drag Hermes in.
    int releaseUnused = 1;  // kReleaseUnusedOld, Hermes' own default.

    // The input, kept so the log line can show its working.
    long availableKb = -1;         // what the rule was derived from, or -1 when unreadable
    // "memorymanager", "MemAvailable", "MemFree", or "none" - see JSRuntimeFactory.cpp.
    std::string availableField;
    // threshold.low.enter, in kB, when a memory manager reported one; -1 otherwise. The
    // level at which the platform starts calling the machine short, so the ceiling is held
    // below it rather than guessed at.
    long lowThresholdKb = -1;
    // What /proc said, kept even when the platform's own accounting overrode it - the two
    // are known to disagree and the log is where that is visible. See JSRuntimeFactory.cpp.
    long meminfoKb = -1;
    std::string meminfoField;      // "MemAvailable", "MemFree", or "none"
    std::string meminfoPath;       // normally /proc/meminfo; see RN_WEBOS_GC_MEMINFO
    std::string overrides;         // which fields an env var or launch parameter forced
};

// What a memory manager on the bus said about this machine, in the MEGABYTES both webOS
// implementations report - see JSRuntimeFactory.cpp for what settles that unit.
//
// This struct is the whole of the coupling between the heap and the service bus, and it is
// one-directional on purpose: react_webos_platform, which is where the heap rule lives, is
// deliberately free of Qt and of luna (cmake/platform.cmake keeps it that way so the
// headless probes can link it), while LunaService is compiled twice and sealed in a compat
// build. So ReactHost does the asking and hands the answer over the wall.
struct PlatformMemory {
    long availableMb = -1;   // system.available, or -1 when nothing answered
    long totalMb = -1;       // system.total, for the sanity check on the unit
    long lowEnterMb = -1;    // threshold.low.enter, or -1 when the API reports no threshold
};

// Seeds the figures above, and MUST be called before anything asks for heapConfiguration() -
// which in practice means before makeJSRuntime(), its only caller. The configuration is
// computed once and cached, so a seed that arrives afterwards could only be silently
// ignored; it is refused with a line on stderr instead.
void seedPlatformMemory(const PlatformMemory &status);

// The configuration this process will use, computed once and cached. Reads /proc/meminfo
// and the RN_WEBOS_GC_* environment variables; see JSRuntimeFactory.cpp for the derivation
// and for what each knob is for.
const HeapConfiguration &heapConfiguration();

std::unique_ptr<JSRuntime> makeJSRuntime();

}  // namespace facebook::react::webos
