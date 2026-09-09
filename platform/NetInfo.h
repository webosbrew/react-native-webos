/*
 * Whether the television is on a network, and being told when that changes.
 *
 * The value of this module is the change notification, not the query: an app that shows a
 * "no network" screen has to leave it when the network comes back, and an app that retries
 * on reconnect needs something to retry on. So this is a SUBSCRIPTION to connectionmanager
 * rather than a poll, and everything else here follows from that.
 *
 * WHAT THIS MODULE IS AND IS NOT. It carries connectionmanager's own payload to JavaScript,
 * unaltered, and nothing else. The mapping onto @react-native-community/netinfo's state
 * object - which interface wins, what `isInternetReachable` means - is in
 * js/netinfo.webos.js, in JavaScript, because that mapping is the part most likely to need
 * adjusting for a firmware that answers differently, and a bundle can be changed where a
 * runtime binary cannot.
 *
 * THE PAYLOAD. luna://com.webos.service.connectionmanager/getStatus with {"subscribe":true}
 * answers, and then answers again on every change, with:
 *
 *     {"returnValue":true, "subscribed":true, "isInternetConnectionAvailable":true,
 *      "wired":{"state":"connected","interfaceName":"eth0","ipAddress":"…","netmask":"…",
 *               "gateway":"…","dns1":"…","method":"manual","onInternet":"yes"},
 *      "wifi":{"state":"disconnected"},
 *      "wifiDirect":{"state":"disconnected"}}
 *
 * That is LG's own example, from the webOS TV Connection Manager reference. `state` is
 * "connected" or "disconnected"; `onInternet` is the STRING "yes" or "no", not a boolean.
 *
 * WHY THIS URI AND NOT com.palm.connectionmanager, which the same page documents as the
 * service name: "In webOS TV 3.X, the subscription feature of getStatus() is not working
 * correctly. In this case, use the following service URI for subscription:
 * luna://com.webos.service.connectionmanager". A subscription is the whole point here, and
 * this port's floor is below webOS 3, so it takes the URI that subscribes everywhere rather
 * than the one that subscribes on new sets only.
 *
 * A platform module rather than a generated spec, for the same reason LunaService is one:
 * React Native has no NetInfo, so there is no spec to bridge against. See LunaService.h.
 *
 * WRITTEN ON THE SAME BASE CLASS AN APP'S MODULE WOULD USE, and deliberately: this is the
 * module anyone shipping their own will read first, so it had better be the thing they should
 * copy. It used to override TurboModule::get, which carries "DO NOT OVERRIDE - it will become
 * final in a future release" and which is where a property lookup is CACHED - so the old shape
 * built a fresh host function on every call from JavaScript and opted out of that caching
 * without saying so. include/react-native-webos/Module.h fills methodMap_ instead.
 */
#pragma once

#include "LunaService.h"

#include <react-native-webos/Module.h>

#include <QtCore/QObject>

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <string>

namespace facebook::react::webos {

class NetInfo : public QObject, public rnwebos::Module<NetInfo> {
public:
    static constexpr std::string_view kModuleName = "WebOSNetInfo";

    // The device event every status carries, including the first one. js/netinfo.webos.js
    // listens for it on RCTDeviceEventEmitter, which is the same channel Networking's
    // progress events and Appearance's theme changes travel on.
    static constexpr std::string_view kStatusEvent = "webosNetworkStatus";

    using EventSender = std::function<void(const std::string &name, folly::dynamic payload)>;

    NetInfo(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent);
    ~NetInfo() override;

protected:
    // The subscription's replies arrive as posted events, exactly as LunaService's do.
    bool event(QEvent *event) override;

private:
    // The two things JavaScript can reach, and they stay private: a member pointer's access
    // is checked where it is FORMED, which is the constructor, so method<>() and constant<>()
    // do not widen a class's interface the way a public trampoline would have to.
    //
    // getStatus() -> Promise<object|null>; `subscribed` is read as a value and not called,
    // because the JavaScript side tests it directly and a function would always be truthy.
    facebook::jsi::Value getStatus(facebook::jsi::Runtime &runtime);
    bool subscribed() const;

    void onStatus(const std::string &json);

    EventSender sendEvent_;

    // The handle the destructor cancels with. Null means the call never went out at all:
    // the host target, which has no bus, or a hub that would not take it. A set that takes
    // the call and then declines it is NOT this - an access-control group refuses by
    // answering {returnValue: false}, which arrives as an ordinary status and is read in
    // js/netinfo.webos.js.
    //
    // The JavaScript side reads this through the `subscribed` property so that it can stop
    // waiting for a status that is never coming, rather than spending its timeout on every
    // fetch() where there was never anything to wait for.
    LunaService::Subscription *subscription_{nullptr};

    // The last payload connectionmanager sent, and whether one has arrived at all. Empty is
    // not the same as disconnected and must not be reported as one: before the first reply
    // this module knows nothing, and getStatus() says so by resolving null.
    folly::dynamic latest_;
    bool haveStatus_{false};
};

}  // namespace facebook::react::webos
