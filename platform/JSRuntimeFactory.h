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
 */
#pragma once

#include <react/runtime/JSRuntimeFactory.h>

#include <memory>

namespace facebook::react::webos {

// 256 MB, which is a quarter of what a 1.3 GB television has and far more than a UI needs.
inline constexpr uint32_t kMaxHeapSizeBytes = 256 << 20;

std::unique_ptr<JSRuntime> makeJSRuntime();

}  // namespace facebook::react::webos
