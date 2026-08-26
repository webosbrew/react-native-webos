#include "LunaService.h"

#include "QtEventLoop.h"

#include <QtCore/QCoreApplication>

#include <webos-helpers/libhelpers.h>

#include <cstdio>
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
bool onReply(LSHandle * /*handle*/, LSMessage *message, void *userdata) {
    auto *pending = static_cast<LunaService::PendingCall *>(userdata);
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

void LunaService::callWithoutRuntime(const std::string &uri, const std::string &payload) {
    // Leaked deliberately and once per call: libhelpers keeps the context until it answers,
    // and there is no reply handler here to free it afterwards. These are single calls made
    // by the platform itself, not something an app can drive in a loop.
    auto *context = new HContext();
    context->callback = nullptr;
    context->multiple = 0;
    context->pub = 1;
    if (HLunaServiceCall(uri.c_str(), payload.c_str(), context) < 0) {
        fprintf(stderr, "[luna] call failed: %s\n", uri.c_str());
        delete context;
    }
}

namespace {

// A standing subscription's state, kept alive for the life of the process along with the
// HContext libhelpers keeps a pointer to.
struct Subscription {
    HContext context{};
    QObject *owner{nullptr};
    std::function<void(const std::string &)> onMessage;
};

bool onSubscriptionMessage(LSHandle * /*handle*/, LSMessage *message, void *userdata) {
    auto *subscription = static_cast<Subscription *>(userdata);
    const char *payload = HLunaServiceMessage(message);
    std::string body = payload != nullptr ? payload : "{}";

    QCoreApplication::postEvent(
            subscription->owner,
            new RunnableEvent([subscription, body = std::move(body)]() {
                subscription->onMessage(body);
            }));
    return true;
}

}  // namespace

void LunaService::subscribe(const std::string &uri, const std::string &payload, QObject *owner,
                            std::function<void(const std::string &json)> onMessage) {
    auto *subscription = new Subscription();
    subscription->owner = owner;
    subscription->onMessage = std::move(onMessage);
    subscription->context.callback = &onSubscriptionMessage;
    subscription->context.userdata = subscription;
    // The difference between a call and a subscription is this one field.
    subscription->context.multiple = 1;
    subscription->context.pub = 1;

    if (HLunaServiceCall(uri.c_str(), payload.c_str(), &subscription->context) < 0) {
        fprintf(stderr, "[luna] subscribe failed: %s\n", uri.c_str());
        delete subscription;
    }
}

LunaService::LunaService(std::shared_ptr<CallInvoker> jsInvoker)
    : TurboModule(std::string(kModuleName), std::move(jsInvoker)) {}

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
    if (name.utf8(runtime) != "call") {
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
