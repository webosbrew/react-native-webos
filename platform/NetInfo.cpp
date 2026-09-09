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
    : Module(std::string(kModuleName), std::move(jsInvoker)),
      sendEvent_(std::move(sendEvent)) {
    method<&NetInfo::getStatus>("getStatus");
    constant<&NetInfo::subscribed>("subscribed");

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

// Not a method: whether the subscription call ever went out. False on the host target, which
// has no bus, and it means no status is ever coming - so js/netinfo.webos.js can answer
// immediately instead of waiting out a timeout with nothing to wait for. A refusal from the
// service itself is a different thing and does not show here; it arrives as a status with
// returnValue false.
//
// Read once and cached by TurboModule::get, which is correct for this and would not be for
// anything that changes: this is settled in the constructor above and only unset by the
// destructor, by which time there is no JavaScript left to read it.
bool NetInfo::subscribed() const {
    return subscription_ != nullptr;
}

// getStatus() -> Promise<object|null>, resolving with connectionmanager's own payload as it
// arrived, or null if none has arrived yet. Always resolves and never rejects: "I do not
// know" is a legitimate answer to this question and the JavaScript side has a state for it,
// whereas a rejection would make every caller write a catch to reach the same place.
//
// The global Promise rather than AsyncPromise, because there is nothing asynchronous here:
// the answer is already in hand and AsyncPromise's whole apparatus - a CallInvoker hop and a
// LongLivedObject to keep the promise alive across it - exists for a result that is not.
jsi::Value NetInfo::getStatus(jsi::Runtime &runtime) {
    auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
    auto resolve = promise.getPropertyAsFunction(runtime, "resolve");
    if (!haveStatus_) {
        return resolve.callWithThis(runtime, promise, jsi::Value::null());
    }
    return resolve.callWithThis(runtime, promise, jsi::valueFromDynamic(runtime, latest_));
}

bool NetInfo::event(QEvent *event) {
    if (event->type() == RunnableEvent::type()) {
        static_cast<RunnableEvent *>(event)->run();
        return true;
    }
    return QObject::event(event);
}

}  // namespace facebook::react::webos
