/*
 * The Networking module: fetch, XMLHttpRequest and everything built on them.
 *
 * React Native's JavaScript implements XMLHttpRequest itself and calls a native module to
 * do the actual transfer, reporting progress back as device events. That module is this
 * one, and without it `fetch` is not merely missing - it exists, and every call rejects
 * somewhere an app is unlikely to be watching.
 *
 * The transport is Qt's, because every TV already has libQt5Network and it is reached
 * through the same firmware-symbol stubs as the rest of Qt: TLS, redirects, proxies and
 * the system's certificate store come with it, and none of it is shipped.
 */
#pragma once

#include <FBReactNativeSpecJSI.h>

#include <QtCore/QObject>

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class QNetworkAccessManager;
class QNetworkReply;

namespace facebook::react::webos {

class Networking : public QObject, public NativeNetworkingAndroidCxxSpec<Networking> {
public:
    // Events go back to JavaScript the way React Native expects them: as device events,
    // named exactly as RCTNetworking listens for them.
    using EventSender = std::function<void(const std::string &name, folly::dynamic payload)>;

    Networking(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent);
    ~Networking() override;

    // The jsi types are what the generated spec passes; they are converted to
    // folly::dynamic on the way in, because dynamic can be inspected without a runtime in
    // hand and a malformed header array should be skipped rather than crash an app.
    void sendRequest(jsi::Runtime &runtime, const std::string &method, const std::string &url,
                     double requestId, jsi::Array headers, jsi::Object data,
                     const std::string &responseType, bool useIncrementalUpdates, double timeout,
                     bool withCredentials);
    void abortRequest(jsi::Runtime &runtime, double requestId);
    void clearCookies(jsi::Runtime &runtime, jsi::Function callback);

    // RCTEventEmitter's half of the contract. Nothing to do: the events are pushed.
    void addListener(jsi::Runtime &runtime, const std::string &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

private:
    void finish(int requestId, QNetworkReply *reply, bool incremental,
                const std::string &responseType);

    std::unique_ptr<QNetworkAccessManager> manager_;
    std::unordered_map<int, QNetworkReply *> requests_;
    EventSender sendEvent_;
};

}  // namespace facebook::react::webos
