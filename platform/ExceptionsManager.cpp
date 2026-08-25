#include "ExceptionsManager.h"

#include <cstdio>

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
        fprintf(stderr, "    at %s (%s:%ld:%ld)\n", text("methodName").c_str(),
                text("file").c_str(), number("lineNumber"), number("column"));
    }
}

}  // namespace

ExceptionsManager::ExceptionsManager(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeExceptionsManagerCxxSpec<ExceptionsManager>(std::move(jsInvoker)) {}

void ExceptionsManager::reportFatalException(jsi::Runtime &runtime, const std::string &message,
                                             const jsi::Array &stack, double /*exceptionId*/) {
    fprintf(stderr, "[js] fatal: %s\n", message.c_str());
    printStack(runtime, stack);
}

void ExceptionsManager::reportSoftException(jsi::Runtime &runtime, const std::string &message,
                                            const jsi::Array &stack, double /*exceptionId*/) {
    fprintf(stderr, "[js] error: %s\n", message.c_str());
    printStack(runtime, stack);
}

void ExceptionsManager::reportException(jsi::Runtime &runtime, const jsi::Object &data) {
    auto messageValue = data.getProperty(runtime, "message");
    auto isFatal = data.getProperty(runtime, "isFatal");
    fprintf(stderr, "[js] %s: %s\n", isFatal.isBool() && isFatal.getBool() ? "fatal" : "error",
            messageValue.isString() ? messageValue.asString(runtime).utf8(runtime).c_str()
                                    : "(no message)");

    // React adds this for errors thrown during render, and it is the most useful line in
    // the whole report: which component was rendering when it broke.
    auto componentStack = data.getProperty(runtime, "componentStack");
    if (componentStack.isString()) {
        fprintf(stderr, "  component stack:%s\n",
                componentStack.asString(runtime).utf8(runtime).c_str());
    }

    auto stack = data.getProperty(runtime, "stack");
    if (stack.isObject() && stack.asObject(runtime).isArray(runtime)) {
        printStack(runtime, stack.asObject(runtime).asArray(runtime));
    }
}

void ExceptionsManager::dismissRedbox(jsi::Runtime & /*runtime*/) {}

}  // namespace facebook::react::webos
