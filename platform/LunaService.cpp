#include "LunaService.h"

#include "QtEventLoop.h"

#include <QtCore/QCoreApplication>

#include <webos-helpers/libhelpers.h>

#include <glog/logging.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <utility>

namespace facebook::react::webos {

// One call in flight. HContext is the shape libhelpers wants and must stay alive until the
// reply arrives, so the two are allocated together and freed together.
struct LunaService::PendingCall {
    HContext context{};
    LunaService *service{nullptr};
    jsi::Runtime *runtime{nullptr};
    std::shared_ptr<jsi::Function> resolve;
    std::shared_ptr<jsi::Function> reject;
};

namespace {

// Runs on whichever thread libhelpers carries replies on, so it may not touch the runtime;
// it copies the payload and hands the rest to the main thread.
// libhelpers passes the HContext, not the userdata, as the third argument - its own
// callbacks are declared (LSHandle*, LSMessage*, HContext*). Casting that pointer straight
// to the owning struct only works while HContext happens to be its first member, which is
// the sort of thing that works until someone reorders a field. Read `userdata` from the
// context, which is what it is for.
bool onReply(LSHandle * /*handle*/, LSMessage *message, void *rawContext) {
    auto *context = static_cast<HContext *>(rawContext);
    auto *pending = static_cast<LunaService::PendingCall *>(context->userdata);
    const char *payload = HLunaServiceMessage(message);
    std::string body = payload != nullptr ? payload : "{}";

    QCoreApplication::postEvent(
            pending->service, new RunnableEvent([pending, body = std::move(body)]() {
                auto &runtime = *pending->runtime;
                try {
                    // Parsed here rather than in JavaScript: an app asking a service a
                    // question wants the answer, not a string of it.
                    auto json = runtime.global().getPropertyAsObject(runtime, "JSON");
                    auto parse = json.getPropertyAsFunction(runtime, "parse");
                    auto value = parse.callWithThis(runtime, json,
                                                    jsi::String::createFromUtf8(runtime, body));
                    pending->resolve->call(runtime, value);
                } catch (const std::exception &failure) {
                    pending->reject->call(runtime,
                                          jsi::String::createFromUtf8(runtime, failure.what()));
                }
                delete pending;
            }));
    return true;
}

}  // namespace

namespace {

// A call whose reply nobody wants, alive from the call until the reply that says it may go.
//
// A QObject purely for deleteLater. libhelpers answers on its own thread, and freeing the
// context inside the callback it is still standing in is not the same as freeing it after
// that frame has unwound on the thread which made the call; LunaService::call already
// observes that distinction by posting its PendingCall's delete back to the main thread,
// and this is the same discipline for a call with no runtime to post to.
struct DetachedCall : public QObject {
    HContext context{};
};

bool onDetachedReply(LSHandle * /*handle*/, LSMessage * /*message*/, void *rawContext) {
    // The payload is not read - there is nobody to give it to. The reply's only job is to
    // say that libhelpers is finished with the context.
    auto *context = static_cast<HContext *>(rawContext);
    static_cast<DetachedCall *>(context->userdata)->deleteLater();
    return true;
}

}  // namespace

void LunaService::callWithoutRuntime(const std::string &uri, const std::string &payload) {
    // The reply is not wanted, but it is what says the context may be freed - libhelpers
    // holds the HContext until the service answers. This used to pass no callback at all
    // and leak one context per call, on the stated grounds that the platform makes these
    // calls itself and an app cannot drive them in a loop. That premise was wrong:
    // ReactHost::openUrl is one of these calls, and ReactHost::openUrl is Linking.openURL,
    // which an app may call from a list as fast as it likes. Tens of bytes each, so this
    // was slow rather than serious - but a leak whose bound is "how often does the app ask"
    // has no bound.
    //
    // A service that never answers still leaks one, exactly as before; there is no reply to
    // hang the free on and libhelpers offers no timeout. What is fixed is the ordinary
    // case, which is every call that works.
    auto *call = new DetachedCall();
    call->context.callback = &onDetachedReply;
    call->context.userdata = call;
    call->context.multiple = 0;
    call->context.pub = 1;
    if (HLunaServiceCall(uri.c_str(), payload.c_str(), &call->context) < 0) {
        LOG(ERROR) << "[luna] call failed: " << uri;
        delete call;
    }
}

// A standing subscription's state, kept alive along with the HContext libhelpers keeps a
// pointer to.
struct LunaService::Subscription {
    HContext context{};
    QObject *owner{nullptr};
    std::function<void(const std::string &)> onMessage;

    // Held across the check and the post below, and taken again by cancel(). libhelpers
    // answers on its own thread; cancel() runs on the owner's. Without the lock a reply
    // that has already read `cancelled` as false can still call postEvent on a QObject the
    // other thread is in the middle of destroying, and that is the one window
    // HUnregisterServiceCallback does not close - it stops libhelpers making new calls, not
    // one already inside a callback frame.
    std::mutex delivery;
    bool cancelled{false};
};

namespace {

bool onSubscriptionMessage(LSHandle * /*handle*/, LSMessage *message, void *rawContext) {
    auto *context = static_cast<HContext *>(rawContext);
    auto *subscription = static_cast<LunaService::Subscription *>(context->userdata);
    const char *payload = HLunaServiceMessage(message);
    std::string body = payload != nullptr ? payload : "{}";

    std::lock_guard<std::mutex> lock(subscription->delivery);
    if (subscription->cancelled) {
        return true;
    }
    // Safe under the lock and only under it: cancel() has not returned, so the owner is
    // still alive. An event posted just before a cancel is dropped by Qt anyway -
    // ~QObject calls removePostedEvents - so the queued case needs nothing further.
    QCoreApplication::postEvent(
            subscription->owner,
            new RunnableEvent([subscription, body = std::move(body)]() {
                subscription->onMessage(body);
            }));
    return true;
}

}  // namespace

std::string LunaService::callSync(const std::string &uri, const std::string &payload,
                                 int timeoutMs, bool publicBus) {
    // libhelpers answers on its own thread, so this waits on a condition variable rather
    // than spinning the Qt event loop - which may not be running yet when this is called.
    struct SyncCall {
        HContext context{};
        std::mutex mutex;
        std::condition_variable ready;
        std::string reply;
        bool answered{false};
    };
    auto call = std::make_shared<SyncCall>();

    call->context.callback = [](LSHandle *, LSMessage *message, void *rawContext) -> bool {
        auto *context = static_cast<HContext *>(rawContext);
        auto *shared = static_cast<std::shared_ptr<SyncCall> *>(context->userdata);
        const char *payload = HLunaServiceMessage(message);
        {
            std::lock_guard<std::mutex> lock((*shared)->mutex);
            (*shared)->reply = payload != nullptr ? payload : "";
            (*shared)->answered = true;
        }
        (*shared)->ready.notify_all();
        return true;
    };
    // Held by the callback, released when this returns - the call is one-shot, so the
    // pointer cannot outlive the wait below.
    auto *holder = new std::shared_ptr<SyncCall>(call);
    call->context.userdata = holder;
    call->context.multiple = 0;
    call->context.pub = publicBus ? 1 : 0;

    if (HLunaServiceCall(uri.c_str(), payload.c_str(), &call->context) < 0) {
        delete holder;
        return {};
    }

    std::unique_lock<std::mutex> lock(call->mutex);
    call->ready.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                         [&call]() { return call->answered; });
    return call->reply;
}

LunaService::Subscription *LunaService::subscribe(const std::string &uri,
                                                  const std::string &payload, QObject *owner,
                                                  std::function<void(const std::string &json)> onMessage,
                                                  bool publicBus) {
    auto *subscription = new Subscription();
    subscription->owner = owner;
    subscription->onMessage = std::move(onMessage);
    subscription->context.callback = &onSubscriptionMessage;
    subscription->context.userdata = subscription;
    // The difference between a call and a subscription is this one field.
    subscription->context.multiple = 1;
    subscription->context.pub = publicBus ? 1 : 0;

    if (HLunaServiceCall(uri.c_str(), payload.c_str(), &subscription->context) < 0) {
        LOG(ERROR) << "[luna] subscribe failed on the " << (publicBus ? "public" : "private")
                   << " bus: " << uri;
        delete subscription;
        return nullptr;
    }
    return subscription;
}

void LunaService::cancel(Subscription *subscription) {
    if (subscription == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(subscription->delivery);
        subscription->cancelled = true;
    }
    // The bus half. HUnregisterServiceCallback is in the NDK's libhelpers header and is
    // exported by libhelpers.so.2 on all fourteen firmware dumps this port checks against,
    // webOS 3.23 through 43.21 - so there is no version below which this silently does
    // nothing.
    if (HUnregisterServiceCallback(&subscription->context) < 0) {
        LOG(WARNING) << "[luna] unsubscribe was refused; the subscription may still be live";
    }
    // The struct is DELIBERATELY not freed. libhelpers hands its own thread a pointer into
    // it and offers no way to learn when that thread is finished with it, so freeing here
    // trades a subscription leak for a use-after-free - the worse of the two by a distance.
    // What actually has to go is the subscription: connman goes on pushing status at a
    // handle for as long as it is registered, and it is the registration, not this
    // allocation, that survives an app teardown. Tens of bytes, once per cancel, and a
    // cancel happens when a module is torn down rather than in any loop an app can drive.
}

LunaService::LunaService(std::shared_ptr<CallInvoker> jsInvoker, int interfaceVersion)
    : TurboModule(std::string(kModuleName), std::move(jsInvoker)),
      interfaceVersion_(interfaceVersion) {}

LunaService::~LunaService() = default;

void LunaService::call(jsi::Runtime &runtime, const std::string &uri, const std::string &payload,
                       jsi::Function resolve, jsi::Function reject) {
    auto *pending = new PendingCall();
    pending->service = this;
    pending->runtime = &runtime;
    pending->resolve = std::make_shared<jsi::Function>(std::move(resolve));
    pending->reject = std::make_shared<jsi::Function>(std::move(reject));

    pending->context.callback = &onReply;
    pending->context.userdata = pending;
    // One reply rather than a subscription: a subscription needs a lifetime and a cancel,
    // and can be added when something needs one.
    pending->context.multiple = 0;
    // The public bus. An unprivileged app is on it, and a service that refuses answers with
    // a normal error payload rather than failing the call.
    pending->context.pub = 1;

    if (HLunaServiceCall(uri.c_str(), payload.c_str(), &pending->context) < 0) {
        pending->reject->call(runtime,
                              jsi::String::createFromUtf8(runtime, "luna call failed: " + uri));
        delete pending;
    }
}

jsi::Value LunaService::get(jsi::Runtime &runtime, const jsi::PropNameID &name) {
    const std::string property = name.utf8(runtime);

    // Not a method: an app can ask which lifecycle interface it is running under, because
    // the two behave differently and an app may need to know. Under version 1 it is
    // restarted on every return; under version 2 it is paused and resumed.
    if (property == "nativeLifeCycleInterfaceVersion") {
        return jsi::Value(interfaceVersion_);
    }

    if (property != "call") {
        return jsi::Value::undefined();
    }

    // call(uri, payload) -> Promise. Written out rather than bridged, because this module
    // has no generated spec to bridge against.
    return jsi::Function::createFromHostFunction(
            runtime, name, 2,
            [this](jsi::Runtime &rt, const jsi::Value & /*thisValue*/, const jsi::Value *arguments,
                   size_t count) -> jsi::Value {
                if (count < 1 || !arguments[0].isString()) {
                    throw jsi::JSError(rt, "LunaService.call needs a uri");
                }
                const std::string uri = arguments[0].asString(rt).utf8(rt);

                std::string payload = "{}";
                if (count > 1 && arguments[1].isObject()) {
                    auto json = rt.global().getPropertyAsObject(rt, "JSON");
                    auto stringify = json.getPropertyAsFunction(rt, "stringify");
                    payload = stringify.callWithThis(rt, json, arguments[1]).asString(rt).utf8(rt);
                }

                auto promiseConstructor = rt.global().getPropertyAsFunction(rt, "Promise");
                auto executor = jsi::Function::createFromHostFunction(
                        rt, jsi::PropNameID::forAscii(rt, "executor"), 2,
                        [this, uri, payload](jsi::Runtime &promiseRuntime,
                                             const jsi::Value & /*thisValue*/,
                                             const jsi::Value *executorArguments,
                                             size_t /*executorCount*/) -> jsi::Value {
                            call(promiseRuntime, uri, payload,
                                 executorArguments[0].asObject(promiseRuntime)
                                         .asFunction(promiseRuntime),
                                 executorArguments[1].asObject(promiseRuntime)
                                         .asFunction(promiseRuntime));
                            return jsi::Value::undefined();
                        });
                return promiseConstructor.callAsConstructor(rt, executor);
            });
}

bool LunaService::event(QEvent *event) {
    if (event->type() == RunnableEvent::type()) {
        static_cast<RunnableEvent *>(event)->run();
        return true;
    }
    return QObject::event(event);
}

}  // namespace facebook::react::webos
