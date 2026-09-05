/*
 * Calling webOS services from JavaScript.
 *
 * Every TV API is a luna call - system settings, toasts, launching an app, what the device
 * is - so this is what makes the port a webOS platform rather than a renderer that happens
 * to run on a television. An app uses it like this:
 *
 *     import {NativeModules} from 'react-native';
 *     const info = await NativeModules.LunaService.call(
 *         'luna://com.webos.service.tv.systemproperty/getSystemInfo',
 *         {keys: ['modelName', 'firmwareVersion']});
 *
 * The bus is reached through **libhelpers**, which the NDK ships a header and a library
 * for - `webos-helpers/libhelpers.h`. That matters: the alternative is binding
 * libluna-service2 directly, which means hand-declaring `LSError`'s layout from memory,
 * registering a service handle, and running a GMainLoop to carry replies. libhelpers does
 * all of that behind three functions, and being in the NDK it needs no stub generation and
 * no guessing - a wrong guess about a struct layout is silent memory corruption, not a
 * link error.
 *
 * This is the platform's own module rather than one of React Native's, so it is a plain
 * TurboModule instead of a generated spec: there is no React Native spec for a bus that
 * only exists on televisions.
 */
#pragma once

#include <ReactCommon/TurboModule.h>

#include <QtCore/QObject>

#include <functional>
#include <memory>
#include <string>

namespace facebook::react::webos {

class LunaService : public QObject, public TurboModule {
public:
    static constexpr std::string_view kModuleName = "LunaService";

    // interfaceVersion is what the app declared in appinfo.json, read back from webOS
    // rather than assumed - an app that must run under version 1 can ask and adapt.
    LunaService(std::shared_ptr<CallInvoker> jsInvoker, int interfaceVersion);
    ~LunaService() override;

    facebook::jsi::Value get(facebook::jsi::Runtime &runtime,
                             const facebook::jsi::PropNameID &name) override;

    // A call whose reply nobody is waiting for, for the platform's own use - launching the
    // browser, say. No runtime is involved, so this is safe to call from anywhere the main
    // thread runs.
    static void callWithoutRuntime(const std::string &uri, const std::string &payload);

    // A blocking call, for the few questions that must be answered before anything else
    // can proceed - the app's own lifecycle interface version, above all. Returns the raw
    // JSON reply, or an empty string if the call failed or timed out.
    //
    // `publicBus` is the same choice subscribe() below documents at length, and it is false
    // for one caller: com.webos.memorymanager's getCurrentMemState, which webOS 3 registers
    // on the PRIVATE connection only. Asked on the public bus it answers
    // `Unknown method "getCurrentMemState" for category "/"`, which is the hub declining to
    // show a client a method outside the API groups it has - measured on a uh6100, where
    // `luna-send -P` gets that error and luna-send's default (private) gets the state.
    static std::string callSync(const std::string &uri, const std::string &payload,
                                int timeoutMs = 2000, bool publicBus = true);

    // A standing subscription, for the platform's own use. webOS reports app lifecycle this
    // way and there is no other way to hear it: pressing Home hands the surface to another
    // app without the compositor ever telling Qt the window stopped being active.
    //
    // `owner` is where replies are delivered - on its thread, through an event.
    //
    // Returns a handle, or nullptr if the call could not be made at all - which the host
    // target always answers, having no bus. A caller whose subscription lasts as long as
    // the process may ignore it, and the lifecycle and memory-pressure callers do; a caller
    // whose subscription belongs to something shorter-lived MUST cancel(), because the
    // callback holds `owner` and calls into whatever it captured. See NetInfo, which is
    // owned by a JavaScript runtime and so outlived by neither the process nor the bus.
    //
    // `publicBus` chooses which of luna-service2's two hubs the call goes out on, and it is
    // false for exactly one thing: the memory-pressure signal, which SAM publishes through
    // LSPalmServiceGetPrivateConnection. On webOS 3 the two are one unified ls-hubd and the
    // distinction is a compatibility group, so either value reaches it; on webOS 1 and 2
    // they are two separate daemons with separate signal maps, and a public-bus client
    // cannot see a private-bus signal at all. Everything else an app talks to is a service
    // on the public bus, which is why that is the default and why it stayed hard-coded for
    // as long as it did.
    struct Subscription;
    static Subscription *subscribe(const std::string &uri, const std::string &payload,
                                   QObject *owner,
                                   std::function<void(const std::string &json)> onMessage,
                                   bool publicBus = true);

    // Takes a subscription off the bus and stops delivering to its owner. Null is accepted,
    // so a caller that keeps whatever subscribe() returned can cancel unconditionally.
    //
    // MUST be called on the owner's thread, and before the owner is destroyed. That is what
    // makes it safe: libhelpers answers on a thread of its own, so the only way to be sure
    // no further reply is posted to a QObject that is going away is to hold a lock the
    // delivery side also takes, and to take it from the thread that is doing the
    // destroying.
    static void cancel(Subscription *subscription);

    // Public because the reply callback libhelpers invokes is a free function, and it is
    // the thing that owns one of these between the call and the answer.
    struct PendingCall;

protected:
    bool event(QEvent *event) override;

private:
    void call(jsi::Runtime &runtime, const std::string &uri, const std::string &payload,
              jsi::Function resolve, jsi::Function reject);

    int interfaceVersion_{1};
};

}  // namespace facebook::react::webos
