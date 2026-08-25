#include "JSRuntimeFactory.h"

#include <hermes/hermes.h>

namespace facebook::react::webos {

namespace {

class HermesJSRuntime : public JSRuntime {
public:
    explicit HermesJSRuntime(std::unique_ptr<facebook::hermes::HermesRuntime> runtime)
        : runtime_(std::move(runtime)) {}

    jsi::Runtime &getRuntime() noexcept override { return *runtime_; }

private:
    std::unique_ptr<facebook::hermes::HermesRuntime> runtime_;
};

}  // namespace

std::unique_ptr<JSRuntime> makeJSRuntime() {
    auto gcConfig = ::hermes::vm::GCConfig::Builder()
                            .withMaxHeapSize(kMaxHeapSizeBytes)
                            .withName("webOS")
                            .build();
    auto runtimeConfig = ::hermes::vm::RuntimeConfig::Builder()
                                 .withGCConfig(gcConfig)
                                 // Bridgeless React Native requires the microtask queue,
                                 // and React 19 renders inside a microtask.
                                 .withMicrotaskQueue(true)
                                 .build();
    return std::make_unique<HermesJSRuntime>(
            facebook::hermes::makeHermesRuntime(runtimeConfig));
}

}  // namespace facebook::react::webos
