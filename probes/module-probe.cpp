/*
 * A native module built the way an app's would be, so that the loader is exercised by a
 * real .so rather than by reasoning about one.
 *
 * It is an INSTRUMENT, not a feature: it ships in no ipk and no runtime, and it exists so
 * that examples/conformance/modules can assert from JavaScript that a call reached code
 * inside a shared object this executable does not contain.
 *
 * WHAT IT RETURNS, AND WHY THAT IS PROOF. `whoAnswered()` answers with the PATH OF THE FILE
 * ITS OWN CODE IS IN, obtained by asking dladdr about the address of the very function
 * running - plus a counter kept in this object. A constant could have come from anywhere: a
 * stub compiled into rn-app, a JavaScript shim, the loader answering on the module's behalf.
 * A path that ends in `probe.so` can only have been produced by code the dynamic loader
 * mapped out of probe.so, because dladdr resolves an address against the loaded segments and
 * nothing else. The counter says the same thing about state: it lives in an object
 * constructed by the module, and it goes up per CALL rather than per lookup - which also
 * proves the runtime kept one instance rather than making a fresh one each time, the defect
 * c153bb3 was about.
 *
 * The same source builds all three instruments the suite needs - the one that loads, the one
 * whose sidecar is corrupted afterwards, and the one that tries to shadow NetInfo - because
 * what differs between them is a name and a sidecar, not any code. See probes/CMakeLists.txt.
 *
 * WHAT IT DELIBERATELY DOES NOT DO: it links no ReactCommon object library and includes no
 * Qt. It has React Native's headers and libjsi.so and nothing else, which is exactly what an
 * out-of-tree module author has - and it is what makes this a test of the EXPORT SURFACE as
 * much as of the loader. TurboModule's constructor is compiled into rn-app, not into any
 * shared library, so this file only links because the executable exports its dynamic
 * symbols; see cmake/NativeModule.cmake.
 */
#include <react-native-webos/ModuleAbi.h>

#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/TurboModule.h>

#include <dlfcn.h>

#include <cstdio>
#include <string>

// What TurboModuleRegistry.get() is called with. A macro because probes/CMakeLists.txt
// builds this file three times under three names, and the alternative - three near-identical
// sources - is three places for one edit to be forgotten.
#ifndef RN_PROBE_MODULE_NAME
#define RN_PROBE_MODULE_NAME "RNWebOSModuleProbe"
#endif

namespace jsi = facebook::jsi;
using facebook::react::CallInvoker;
using facebook::react::TurboModule;

namespace {

// The runtime's answer to "where are the app's files", kept from registration so the suite
// can see that RNRegistrar::appDir carried a string across the boundary.
std::string gAppDir;
// Whether onRuntimeTeardown accepted a callback. Reported rather than the callback HAVING
// run: teardown happens as the process goes away, which is after the last moment JavaScript
// could ask about it. What is checkable from a running app is that the function pointer was
// there and callable, and that is what this says.
bool gTeardownRegistered = false;

class ProbeModule : public TurboModule {
public:
    explicit ProbeModule(std::shared_ptr<CallInvoker> jsInvoker)
        : TurboModule(RN_PROBE_MODULE_NAME, std::move(jsInvoker)) {
        // Hand-written rather than generated. A real module would use codegen's
        // NativeFooCxxSpec - that being the point of the boundary carrying C++ types at
        // all - but codegen output is a build artefact of an app's own spec, and this
        // instrument must not need one to exist.
        methodMap_["whoAnswered"] = MethodMetadata{0, &ProbeModule::whoAnswered};
        methodMap_["appDir"] = MethodMetadata{0, &ProbeModule::appDir};
    }

private:
    static jsi::Value whoAnswered(jsi::Runtime &runtime, TurboModule &module,
                                  const jsi::Value * /*args*/, size_t /*count*/) {
        auto &self = static_cast<ProbeModule &>(module);
        self.calls_ += 1;

        // The address of this very function, resolved against what the loader has mapped.
        // Nothing about this can be produced from the other side of the boundary: were the
        // code running here inside rn-app, dli_fname would say rn-app.
        Dl_info where{};
        const char *file = "?";
        if (dladdr(reinterpret_cast<const void *>(&ProbeModule::whoAnswered), &where) != 0 &&
            where.dli_fname != nullptr) {
            file = where.dli_fname;
        }
        char answer[512];
        snprintf(answer, sizeof(answer), "%s#%d%s", file, self.calls_,
                 gTeardownRegistered ? "+teardown" : "");
        return jsi::String::createFromUtf8(runtime, answer);
    }

    static jsi::Value appDir(jsi::Runtime &runtime, TurboModule & /*module*/,
                             const jsi::Value * /*args*/, size_t /*count*/) {
        return jsi::String::createFromUtf8(runtime, gAppDir);
    }

    int calls_ = 0;
};

}  // namespace

// The tag, filled in from the macros the compiler defines for THIS translation unit - which
// is the whole point: these are facts about how this file was built, and the runtime's copy
// of the same struct is facts about how it was built.
static const RNModuleAbi kAbi = RN_MODULE_ABI_INIT;

extern "C" const RNModuleAbi *rn_module_abi(void) {
    return &kAbi;
}

extern "C" void rn_module_register(RNRegistrar *reg) {
    const char *dir = reg->appDir(reg->context);
    gAppDir = dir != nullptr ? dir : "";
    reg->onRuntimeTeardown(
            reg->context, [](void * /*user*/) { /* nothing to stop; see the header */ },
            nullptr);
    gTeardownRegistered = true;
    // The return value matters and is deliberately looked at: a refused name comes back
    // false, and a real module would abandon whatever it was setting up rather than carry
    // on serving something nothing can reach. Printed rather than ignored so that the
    // shadow instrument's refusal is visible from the module's side too.
    if (!reg->addModule(reg->context, RN_PROBE_MODULE_NAME,
                        std::make_shared<ProbeModule>(reg->callInvoker(reg->context)))) {
        fprintf(stderr, "[module-probe] the runtime refused the name %s\n",
                RN_PROBE_MODULE_NAME);
    }
}
