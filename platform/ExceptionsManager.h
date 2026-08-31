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
                              jsi::Array stack, double exceptionId);
    void reportSoftException(jsi::Runtime &runtime, const std::string &message,
                             jsi::Array stack, double exceptionId);

    // The current path: everything the JS side knows, in one object.
    // Every jsi:: argument by value, and it has to be: taking one by const reference is a
    // dangling reference on the first line of the method, not a style preference.
    //
    // ReactCommon's bridging layer converts each argument in the call expression itself -
    // react/bridging/Class.h:29 - through fromJs, whose jsi overload is
    //
    //     -> decltype(static_cast<ReturnT>(std::move(convert(rt, ...))))
    //
    // With ReturnT deduced as `const jsi::Object&`, convert() builds a Converter temporary,
    // the static_cast turns it into a jsi::Object temporary, and fromJs returns a reference
    // to that temporary - which dies at the end of fromJs's own return statement, before the
    // method it was converted for is entered. The object's handle is released with it, so
    // reading a property off it reaches a freed slot: SIGSEGV inside HermesRuntimeImpl::
    // getProperty, with `this` at null.
    //
    // Taking it by value makes fromJs return the object rather than a reference to it, and
    // there is nothing to dangle. Only reportException was reproduced - a render that throws
    // took the whole process down before it could print why - but the other two have the
    // same shape and the same conversion, so they are the same bug.
    void reportException(jsi::Runtime &runtime, jsi::Object data);

    // No redbox on a television.
    void dismissRedbox(jsi::Runtime &runtime);
};

}  // namespace facebook::react::webos
