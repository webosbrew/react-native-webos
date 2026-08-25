/*
 * ExceptionsManager - where JavaScript errors go.
 *
 * React Native's JS error path ends at TurboModuleRegistry.getEnforcing('ExceptionsManager'),
 * and getEnforcing throws when the module is absent. That failure happens *while reporting
 * another error*, so the original one - the one that says what actually broke - is lost and
 * nothing is printed at all. A platform without this module debugs blind: React's render
 * throws, the report throws, and the screen simply stays empty.
 *
 * Android and Apple implement this natively (redbox, LogBox). webOS has neither, so this
 * writes to stderr, which is where /var/log/messages picks it up on a TV.
 */
#pragma once

#include <FBReactNativeSpecJSI.h>

#include <memory>
#include <string>

namespace facebook::react::webos {

class ExceptionsManager : public NativeExceptionsManagerCxxSpec<ExceptionsManager> {
public:
    explicit ExceptionsManager(std::shared_ptr<CallInvoker> jsInvoker);

    // Deprecated in the JS spec, but still what an unhandled error reaches first.
    void reportFatalException(jsi::Runtime &runtime, const std::string &message,
                              const jsi::Array &stack, double exceptionId);
    void reportSoftException(jsi::Runtime &runtime, const std::string &message,
                             const jsi::Array &stack, double exceptionId);

    // The current path: everything the JS side knows, in one object.
    void reportException(jsi::Runtime &runtime, const jsi::Object &data);

    // No redbox on a television.
    void dismissRedbox(jsi::Runtime &runtime);
};

}  // namespace facebook::react::webos
