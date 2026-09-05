#include "NetInfo.h"

#include "QtEventLoop.h"

#include <jsi/JSIDynamic.h>

#include <folly/json.h>
#include <glog/logging.h>

#include <utility>

namespace facebook::react::webos {

namespace {

// See NetInfo.h for why this service name and not com.palm.connectionmanager.
constexpr const char *kStatusUri = "luna://com.webos.service.connectionmanager/getStatus";

}  // namespace

NetInfo::NetInfo(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent)
    : TurboModule(std::string(kModuleName), std::move(jsInvoker)),
      sendEvent_(std::move(sendEvent)) {
    // Subscribed here rather than on the first call from JavaScript, so that the status is
    // usually already in hand by the time an app asks. An app's first NetInfo.fetch() tends
    // to happen in the effect of its first screen, which is several frames after the module
    // is constructed; connman answers a getStatus in one.
    //
    // The owner is this module, which is what makes the destructor's cancel necessary: a
    // subscription outliving the runtime it reports into would call onStatus on a freed
    // object at the next cable pull.
    subscription_ = LunaService::subscribe(
            kStatusUri, R"({"subscribe":true})", this,
            [this](const std::string &json) { onStatus(json); });
}

NetInfo::~NetInfo() {
    // Before ~QObject, and on the thread that owns this module, which is what
    // LunaService::cancel requires - see its comment. JavaScript runs on the Qt main thread
    // in this port (platform/QtEventLoop.h), so a module destroyed with its runtime is
    // destroyed there.
    LunaService::cancel(subscription_);
}

void NetInfo::onStatus(const std::string &json) {
    folly::dynamic status;
    try {
        status = folly::parseJson(json);
    } catch (const std::exception &failure) {
        // Not fatal and not fabricated over: an unparseable status leaves the last good one
        // standing, and if there was never a good one the module goes on reporting that it
        // knows nothing.
        LOG(WARNING) << "[netinfo] connectionmanager sent something unparseable: "
                     << failure.what();
        return;
    }

    latest_ = std::move(status);
    haveStatus_ = true;
    sendEvent_(std::string(kStatusEvent), latest_);
}

jsi::Value NetInfo::get(jsi::Runtime &runtime, const jsi::PropNameID &name) {
    const std::string property = name.utf8(runtime);

    // Not a method: whether the subscription call ever went out. False on the host target,
    // which has no bus, and it means no status is ever coming - so js/netinfo.webos.js can
    // answer immediately instead of waiting out a timeout with nothing to wait for. A
    // refusal from the service itself is a different thing and does not show here; it
    // arrives as a status with returnValue false.
    if (property == "subscribed") {
        return jsi::Value(subscription_ != nullptr);
    }

    if (property != "getStatus") {
        return jsi::Value::undefined();
    }

    // getStatus() -> Promise<object|null>, resolving with connectionmanager's own payload
    // as it arrived, or null if none has arrived yet. Always resolves and never rejects:
    // "I do not know" is a legitimate answer to this question and the JavaScript side has a
    // state for it, whereas a rejection would make every caller write a catch to reach the
    // same place.
    return jsi::Function::createFromHostFunction(
            runtime, name, 0,
            [this](jsi::Runtime &rt, const jsi::Value & /*thisValue*/,
                   const jsi::Value * /*arguments*/, size_t /*count*/) -> jsi::Value {
                auto promise = rt.global().getPropertyAsObject(rt, "Promise");
                auto resolve = promise.getPropertyAsFunction(rt, "resolve");
                if (!haveStatus_) {
                    return resolve.callWithThis(rt, promise, jsi::Value::null());
                }
                return resolve.callWithThis(rt, promise, jsi::valueFromDynamic(rt, latest_));
            });
}

bool NetInfo::event(QEvent *event) {
    if (event->type() == RunnableEvent::type()) {
        static_cast<RunnableEvent *>(event)->run();
        return true;
    }
    return QObject::event(event);
}

}  // namespace facebook::react::webos
