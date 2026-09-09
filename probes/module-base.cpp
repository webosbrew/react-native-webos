/*
 * A native module written against include/react-native-webos/Module.h, so that the base class
 * is exercised by a real .so rather than by a compile test.
 *
 * It is an INSTRUMENT, like probes/module-probe.cpp beside it: no ipk packages it and
 * cmake/Runtime.cmake does not stage it. What it is for is that this file is also the SHAPE a
 * module author is being offered - one include, one CMake call, one class - so it is written
 * as an author would write it and not as a test would. Everything below the class is the
 * fifteen lines of contract from include/react-native-webos/ModuleAbi.h, unchanged.
 *
 * WHAT examples/conformance/modules ASSERTS THROUGH IT, and why each one is here:
 *
 *   repeat(text, times)  an argument and a return value, converted by react/bridging rather
 *                        than by hand. The raw methodMap_ form in module-probe.cpp takes
 *                        neither, and a base class that only carried nullary methods would
 *                        not have been tested for the thing it exists to do.
 *   base                 a value property, not a function. platform/NetInfo.cpp needs one and
 *                        is the reason Module has constant<>(); this is where the mechanism is
 *                        checked, since NetInfo's own is false on a desktop.
 *   answerLater(text)    a Promise resolved from a WORKER THREAD through the CallInvoker,
 *                        which is the shape every module that does real work has. It is also
 *                        the only end-to-end check of whether cmake/module-exports.map covers
 *                        AsyncPromise: it reaches LongLivedObjectCollection, which lives in
 *                        the executable, and a pattern missing there is a dlopen failure.
 *
 * Every answer carries the path of the file it was produced in, from dladdr, for the reason
 * module-probe.cpp explains at length: a constant proves nothing, and a path ending in
 * base.so can only have been produced by code the dynamic loader mapped out of base.so.
 */
#include <react-native-webos/Module.h>
#include <react-native-webos/ModuleAbi.h>

#include <dlfcn.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace {

// The file this translation unit was mapped from. A free function because dladdr takes an
// ordinary address, and a pointer to a member function is not one.
const char *nativeFile() {
    Dl_info where{};
    if (dladdr(reinterpret_cast<const void *>(&nativeFile), &where) != 0 &&
        where.dli_fname != nullptr) {
        return where.dli_fname;
    }
    return "?";
}

class BaseModule : public rnwebos::Module<BaseModule> {
public:
    explicit BaseModule(std::shared_ptr<CallInvoker> jsInvoker)
        : Module("RNWebOSModuleBase", std::move(jsInvoker)) {
        method<&BaseModule::repeat>("repeat");
        method<&BaseModule::answerLater>("answerLater");
        constant<&BaseModule::base>("base");
    }

    // Called from onRuntimeTeardown while the runtime is still valid, and again from the
    // destructor in case it never was. Joining twice is safe; not joining at all is a thread
    // holding a promise into a runtime that has gone.
    void stop() {
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    ~BaseModule() override { stop(); }

    // An argument and a return value, and neither is touched by this file: `times` arrives as
    // a double because that is what a JavaScript number is, and the std::string goes back as a
    // jsi::String without a line here saying so.
    //
    // std::optional is what says JavaScript may leave the argument out. It is worth having in
    // an instrument because it is the one place the base class deliberately differs from a
    // generated spec, which is always called through a JavaScript spec that fills every
    // parameter in and so throws on a short call.
    std::string repeat(std::string text, std::optional<double> times) {
        std::string answer;
        for (int remaining = static_cast<int>(times.value_or(1)); remaining > 0; --remaining) {
            answer += text;
        }
        return answer + "@" + nativeFile();
    }

    // Read rather than called, which is the whole difference from a method: JavaScript sees a
    // string on the module object.
    std::string base() { return nativeFile(); }

    // The runtime is taken because AsyncPromise needs it to reach the global Promise
    // constructor; everything after it is an ordinary argument. The promise is CONSTRUCTED
    // here, on the runtime's thread, and a copy - one shared state - is resolved from the
    // worker. Nothing on that thread touches jsi.
    Promise<std::string> answerLater(Runtime &runtime, std::string text) {
        Promise<std::string> promise(runtime, jsInvoker_);
        stop();  // The previous call's thread, which has finished.
        worker_ = std::thread([promise, text]() mutable {
            // Long enough that the answer cannot be being produced synchronously, short
            // enough not to matter to a suite with a fifteen-second budget.
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            promise.resolve(text + "@" + nativeFile());
        });
        return promise;
    }

private:
    std::thread worker_;
};

// Borrowed for the teardown callback, which is a C function pointer and cannot capture. Owned
// by the runtime; only touched between registration and teardown, both on the runtime's own
// thread.
BaseModule *gModule = nullptr;

}  // namespace

static const RNModuleAbi kAbi = RN_MODULE_ABI_INIT;

extern "C" const RNModuleAbi *rn_module_abi(void) {
    return &kAbi;
}

extern "C" void rn_module_register(RNRegistrar *reg) {
    auto module = std::make_shared<BaseModule>(reg->callInvoker(reg->context));
    if (!reg->addModule(reg->context, "RNWebOSModuleBase", module)) {
        return;
    }
    gModule = module.get();
    reg->onRuntimeTeardown(
            reg->context,
            [](void * /*user*/) {
                if (gModule != nullptr) {
                    gModule->stop();
                }
            },
            nullptr);
}
