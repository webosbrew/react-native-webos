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
 */
#pragma once

#include "LunaService.h"

#include <ReactCommon/TurboModule.h>

#include <QtCore/QObject>

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <string>

namespace facebook::react::webos {

class NetInfo : public QObject, public TurboModule {
public:
    static constexpr std::string_view kModuleName = "WebOSNetInfo";

    // The device event every status carries, including the first one. js/netinfo.webos.js
    // listens for it on RCTDeviceEventEmitter, which is the same channel Networking's
    // progress events and Appearance's theme changes travel on.
    static constexpr std::string_view kStatusEvent = "webosNetworkStatus";

    using EventSender = std::function<void(const std::string &name, folly::dynamic payload)>;

    NetInfo(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent);
    ~NetInfo() override;

    facebook::jsi::Value get(facebook::jsi::Runtime &runtime,
                             const facebook::jsi::PropNameID &name) override;

protected:
    // The subscription's replies arrive as posted events, exactly as LunaService's do.
    bool event(QEvent *event) override;

private:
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
