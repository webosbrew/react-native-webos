/*
 * Native modules an app ships as shared objects, and the checking that has to happen
 * before one of them is trusted.
 *
 * WHAT THIS BUYS. The prebuilt runtime is what lets an app `npm install` this platform and
 * never see a compiler; if a native module had to be compiled INTO the runtime, one native
 * module would cost an app that property entirely. So a module is a .so staged at
 * <appdir>/lib/modules/, dlopened before the bundle is evaluated, and its TurboModules
 * appended to the provider chain - lib/ being where the runtime already stages
 * libhermesvm.so, libjsi.so and libstdc++.so.6, so the loader path reaches it without an
 * LD_LIBRARY_PATH entry of its own.
 *
 * WHAT IT COSTS, and where the cost is written down: include/react-native-webos/ModuleAbi.h
 * is the contract, and its header comment is the long version. In one line - the boundary
 * carries std::shared_ptr<TurboModule>, so it is a C++ boundary, so it is a VERSION-LOCKED
 * SDK rather than a stable ABI, and this file is what refuses the mismatches instead of
 * crashing on them.
 *
 * THE ORDER OF THE CHECKS IS THE DESIGN, and it is the one thing here that is not
 * negotiable. dlopen runs a module's static constructors BEFORE it returns. By the time
 * rn_module_abi() can be called, incompatible code has already run - it may already have
 * built a std::unordered_map with the wrong hash or thrown through the wrong unwinder. So:
 *
 *   1. the SIDECAR .json beside the .so, read and compared FIRST. This is the check that
 *      can refuse cleanly, because nothing of the module's has executed yet.
 *   2. dlopen, then rn_module_abi(), compared against the same expectation AND against
 *      what the sidecar claimed. A second line of defence for the .json that lied - a
 *      module swapped after packaging, a sidecar copied from another build. It cannot
 *      prevent the damage; it turns a later crash into a line naming both sides.
 *
 * NOTHING IS EVER dlclose'd - not even a module rejected by check 2, and not when every
 * module it registered has been released. Unloading unmaps vtables, HostFunction bodies
 * and shared_ptr control blocks that JSI may still call during collection, and a
 * TurboModule's JavaScript wrapper is collected at a time nothing here chooses. Handles are
 * kept for the life of the process, which is what `never unloaded` in the contract means.
 *
 * A MODULE CANNOT SHADOW A CORE ONE. Two independent things see to it: the provider in
 * ReactHost consults plugins LAST, after every module the runtime serves itself, so a
 * plugin calling itself NetInfo would simply never be reached; and addModule below refuses
 * such a name outright and says so, so it is a diagnosed refusal rather than a module that
 * silently does nothing.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace facebook::react {
class CallInvoker;
class TurboModule;
}  // namespace facebook::react

// At global scope and spelled out rather than written `struct RNRegistrar` at the point of
// use below: an elaborated type specifier inside a namespace declares a NEW type in that
// namespace, so `std::unique_ptr<struct RNRegistrar>` down there would name a
// facebook::react::webos::RNRegistrar that nothing ever defines. The real one is in
// include/react-native-webos/ModuleAbi.h, in the global namespace, inside extern "C".
struct RNRegistrar;

namespace facebook::react::webos {

class ModuleLoader {
public:
    // `reserved` answers whether the runtime already serves a name, so that a plugin
    // claiming one is refused with an explanation rather than registered where nothing will
    // ever look for it. See ReactHost::servesModuleName.
    using Reserved = std::function<bool(const std::string &)>;

    // `qrealWidth` is sizeof(qreal) for the Qt this process is actually using - RN_QREAL_*.
    // Passed in rather than read here because this file is in the Qt-free half of the
    // platform layer (cmake/platform.cmake says why that half exists), and because in a
    // compat build the answer is only known once app/compat.cpp has picked a half.
    ModuleLoader(std::shared_ptr<CallInvoker> callInvoker, std::string appDir,
                 uint32_t qrealWidth, Reserved reserved);
    ~ModuleLoader();

    ModuleLoader(const ModuleLoader &) = delete;
    ModuleLoader &operator=(const ModuleLoader &) = delete;

    // Every .so in `directory`, in name order so that two runs of the same app load the
    // same modules in the same sequence. A directory that does not exist is not an error:
    // most apps ship no native modules at all.
    void loadFrom(const std::string &directory);

    // What TurboModuleRegistry.get(name) should get, or nullptr. Consulted by the provider
    // in ReactHost AFTER every core module, which is what makes shadowing impossible.
    std::shared_ptr<TurboModule> find(const std::string &name) const;

    // Every rn_module_register that ran, and every name it claimed - for the log line and
    // for the conformance suite, which has no other way to ask.
    const std::vector<std::string> &loadedModuleNames() const { return names_; }

    // Runs the onRuntimeTeardown callbacks, in reverse registration order, while the
    // runtime is still valid. Called from ~ReactHost before the modules are released;
    // calling it twice does nothing the second time.
    void runTeardown();

private:
    struct Teardown {
        void (*fn)(void *user);
        void *user;
    };

    std::shared_ptr<CallInvoker> callInvoker_;
    std::string appDir_;
    uint32_t qrealWidth_;
    Reserved reserved_;
    std::unordered_map<std::string, std::shared_ptr<TurboModule>> modules_;
    std::vector<std::string> names_;
    std::vector<Teardown> teardown_;
    bool tornDown_{false};

    // The C-struct view of this object that a module is handed. Held by value so its
    // address is stable for as long as the loader lives; a module is told not to keep it
    // past rn_module_register, but the address being valid costs nothing to guarantee.
    // Incomplete here on purpose - RNRegistrar is declared in the public header, and this
    // one is included by the Qt layer, which has no business seeing the C contract.
    std::unique_ptr<::RNRegistrar> registrar_;

    bool addModule(const std::string &name, std::shared_ptr<TurboModule> module);
    void addTeardown(void (*fn)(void *user), void *user);

    friend struct ModuleLoaderBridge;
};

}  // namespace facebook::react::webos
