#include "ExceptionsManager.h"

// An exception is one of the two places JavaScript reports trouble - the console binding
// in platform/ReactHost.cpp is the other - and both have to reach --log-file, or the file
// meant to explain a run is missing the thing that ended it.
#include "JsLog.h"

#include <cstdio>
#include <string>

namespace facebook::react::webos {

namespace {

// The JS side sends stack frames as objects: methodName, file, lineNumber, column. Metro
// bundles have no symbols beyond that, so this is the whole of what can be printed.
void printStack(jsi::Runtime &runtime, const jsi::Array &stack) {
    const size_t count = stack.size(runtime);
    for (size_t i = 0; i < count; ++i) {
        auto frame = stack.getValueAtIndex(runtime, i);
        if (!frame.isObject()) {
            continue;
        }
        auto object = frame.asObject(runtime);
        auto text = [&](const char *name) -> std::string {
            auto value = object.getProperty(runtime, name);
            return value.isString() ? value.asString(runtime).utf8(runtime) : std::string{};
        };
        auto number = [&](const char *name) -> long {
            auto value = object.getProperty(runtime, name);
            return value.isNumber() ? static_cast<long>(value.asNumber()) : -1;
        };
        char frameLine[1024];
        snprintf(frameLine, sizeof(frameLine), "    at %s (%s:%ld:%ld)",
                 text("methodName").c_str(), text("file").c_str(), number("lineNumber"),
                 number("column"));
        fprintf(stderr, "%s\n", frameLine);
        // Same level as the line the frames belong to would be a lie - a frame is not an
        // error - so they are filed under "stack", which also makes the message lines
        // greppable on their own.
        writeJsLog("stack", frameLine);
    }
}

}  // namespace

ExceptionsManager::ExceptionsManager(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeExceptionsManagerCxxSpec<ExceptionsManager>(std::move(jsInvoker)) {}

void ExceptionsManager::reportFatalException(jsi::Runtime &runtime, const std::string &message,
                                             jsi::Array stack, double /*exceptionId*/) {
    fprintf(stderr, "[js] fatal: %s\n", message.c_str());
    writeJsLog("fatal", message);
    printStack(runtime, stack);
}

void ExceptionsManager::reportSoftException(jsi::Runtime &runtime, const std::string &message,
                                            jsi::Array stack, double /*exceptionId*/) {
    fprintf(stderr, "[js] error: %s\n", message.c_str());
    writeJsLog("error", message);
    printStack(runtime, stack);
}

void ExceptionsManager::reportException(jsi::Runtime &runtime, jsi::Object data) {
    auto messageValue = data.getProperty(runtime, "message");
    auto isFatal = data.getProperty(runtime, "isFatal");
    const char *const level = isFatal.isBool() && isFatal.getBool() ? "fatal" : "error";
    const std::string message = messageValue.isString()
                                        ? messageValue.asString(runtime).utf8(runtime)
                                        : std::string("(no message)");
    fprintf(stderr, "[js] %s: %s\n", level, message.c_str());
    writeJsLog(level, message);

    // React adds this for errors thrown during render, and it is the most useful line in
    // the whole report: which component was rendering when it broke.
    auto componentStack = data.getProperty(runtime, "componentStack");
    if (componentStack.isString()) {
        const std::string frames = componentStack.asString(runtime).utf8(runtime);
        fprintf(stderr, "  component stack:%s\n", frames.c_str());
        writeJsLog("stack", "component stack:" + frames);
    }

    auto stack = data.getProperty(runtime, "stack");
    if (stack.isObject() && stack.asObject(runtime).isArray(runtime)) {
        printStack(runtime, stack.asObject(runtime).asArray(runtime));
    }
}

void ExceptionsManager::dismissRedbox(jsi::Runtime & /*runtime*/) {}

}  // namespace facebook::react::webos
