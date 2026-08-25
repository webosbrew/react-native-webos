// P3: the JSI seam - the primitive RN's whole native module system rides on.
#include <hermes/hermes.h>
#include <jsi/jsi.h>

#include <cstdio>
#include <memory>
#include <string>

using namespace facebook;

// A HostObject is how RN exposes native state to JS as if it were a JS object:
// property access lands in C++.
class TvInfo : public jsi::HostObject {
public:
    jsi::Value get(jsi::Runtime &runtime, const jsi::PropNameID &name) override {
        const std::string property = name.utf8(runtime);
        if (property == "model") {
            return jsi::String::createFromAscii(runtime, "65UP7560");
        }
        if (property == "webos") {
            return jsi::Value(6.5);
        }
        return jsi::Value::undefined();
    }
};

int main() {
    auto runtime = facebook::hermes::makeHermesRuntime();
    printf("[C++] runtime created: %s\n", runtime->description().c_str());

    // 1. JS -> C++: a host function on the global object
    auto nativeLog = jsi::Function::createFromHostFunction(
            *runtime, jsi::PropNameID::forAscii(*runtime, "nativeLog"), 1,
            [](jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args,
               size_t count) -> jsi::Value {
                printf("[C++] called from JS: %s\n",
                       count > 0 ? args[0].toString(rt).utf8(rt).c_str() : "(nothing)");
                return jsi::Value(42);
            });
    runtime->global().setProperty(*runtime, "nativeLog", nativeLog);

    // 2. C++ -> JS: define a function in JS, then call it from C++
    runtime->global().setProperty(*runtime, "tv",
                                  jsi::Object::createFromHostObject(
                                          *runtime, std::make_shared<TvInfo>()));

    runtime->evaluateJavaScript(
            std::make_unique<jsi::StringBuffer>(
                    "var answer = nativeLog('hello from JS');"
                    "globalThis.describe = function (prefix) {"
                    "  return prefix + ' ' + tv.model + ' running webOS ' + tv.webos"
                    "       + ' (host function returned ' + answer + ')';"
                    "};"),
            "p3.js");

    auto describe = runtime->global().getPropertyAsFunction(*runtime, "describe");
    const jsi::Value result =
            describe.call(*runtime, jsi::String::createFromAscii(*runtime, "this is a"));
    printf("[C++] JS returned: %s\n", result.toString(*runtime).utf8(*runtime).c_str());

    printf("P3 OK\n");
    return 0;
}
