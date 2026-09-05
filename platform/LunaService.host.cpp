// LunaService on a desktop, where there is no service bus.
//
// The host target exists so the renderer can be worked on without a television in the
// loop - see host/main.cpp. Everything in platform/ is portable Qt except this one class,
// so this file is the whole of what a desktop has to answer for: ReactHost.cpp compiles
// unchanged against it.
//
// Every call is reported rather than silently dropped. A renderer bug and a missing luna
// reply look nothing alike in a log, and the point of this target is to make the first
// kind quick to find - so the second kind has to be obvious rather than invisible.
#include "LunaService.h"

#include <cstdio>

#include <glog/logging.h>

namespace facebook::react::webos {

namespace {

void report(const char *what, const std::string &uri, const std::string &payload) {
    LOG(INFO) << "[luna:host] " << what << " " << uri << " " << payload;
}

}  // namespace

LunaService::LunaService(std::shared_ptr<CallInvoker> jsInvoker, int interfaceVersion)
    : TurboModule(std::string(kModuleName), std::move(jsInvoker)),
      interfaceVersion_(interfaceVersion) {}

LunaService::~LunaService() = default;

// The module exists so an app that calls it gets a rejected promise rather than a crash
// on an undefined property. Nothing on a desktop can answer a luna URI honestly.
jsi::Value LunaService::get(jsi::Runtime &runtime, const jsi::PropNameID &name) {
    const std::string method = name.utf8(runtime);
    if (method != "call") {
        return jsi::Value::undefined();
    }
    return jsi::Function::createFromHostFunction(
            runtime, jsi::PropNameID::forAscii(runtime, "call"), 2,
            [](jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args,
               size_t count) -> jsi::Value {
                const std::string uri =
                        count > 0 && args[0].isString() ? args[0].asString(rt).utf8(rt) : "";
                report("call (no bus)", uri, "");
                return rt.global()
                        .getPropertyAsObject(rt, "Promise")
                        .getPropertyAsFunction(rt, "reject")
                        .call(rt, jsi::String::createFromUtf8(
                                          rt, "LunaService is not available on the host target"));
            });
}

void LunaService::callWithoutRuntime(const std::string &uri, const std::string &payload) {
    report("callWithoutRuntime", uri, payload);
}

// Empty rather than a fabricated reply. ReactHost reads getAppInfo through this and
// already treats an empty answer as "assume interface version 1", so the host takes the
// same path an app started outside SAM would.
std::string LunaService::callSync(const std::string &uri, const std::string &payload,
                                  int /*timeoutMs*/, bool /*publicBus*/) {
    report("callSync", uri, payload);
    return {};
}

// Subscriptions never fire. The events behind them - app lifecycle, foreground changes -
// are things a desktop window does not have, and inventing them would make the host
// disagree with the television about when an app is active.
//
// Null rather than a handle, and a caller is expected to read it: it is the same answer a
// television gives when the call cannot be put on the bus at all, so a module that degrades
// honestly on one degrades honestly on the other without a second code path. NetInfo is the
// one that does.
LunaService::Subscription *LunaService::subscribe(const std::string &uri,
                                                  const std::string &payload, QObject * /*owner*/,
                                                  std::function<void(const std::string &json)> /*onMessage*/,
                                                  bool /*publicBus*/) {
    report("subscribe", uri, payload);
    return nullptr;
}

// Nothing was ever registered, so there is nothing to take off the bus. Defined rather than
// left out so that a module's destructor is the same code on both targets.
void LunaService::cancel(Subscription * /*subscription*/) {}

bool LunaService::event(QEvent *event) {
    return QObject::event(event);
}

void LunaService::call(jsi::Runtime &runtime, const std::string &uri,
                       const std::string & /*payload*/, jsi::Function /*resolve*/,
                       jsi::Function reject) {
    report("call", uri, "");
    reject.call(runtime, jsi::String::createFromUtf8(
                                 runtime, "LunaService is not available on the host target"));
}

}  // namespace facebook::react::webos
