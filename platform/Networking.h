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
 *
 * BLOBS LIVE HERE TOO, and that is not filing convenience. A Blob on React Native is an
 * opaque handle to bytes the native side is holding; the only producer of those bytes in
 * this port is an HTTP response, and the only consumers are a request body and
 * FileReader. Putting the store beside the transport keeps the one owner of the bytes in
 * one file. See BlobStore below for why the port needs blobs at all - the short version
 * is that without them `fetch().json()` silently mangles every non-ASCII response, which
 * is issue #13.
 */
#pragma once

#include <FBReactNativeSpecJSI.h>

#include <QtCore/QByteArray>
#include <QtCore/QObject>

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class QNetworkAccessManager;
class QNetworkReply;

namespace facebook::react::webos {

// The bytes behind every Blob in the process, addressed by the opaque id JavaScript
// carries around in `blob.data.blobId`.
//
// WHY A PORT WITHOUT FILE UPLOADS STILL NEEDS THIS. whatwg-fetch - which IS React
// Native's fetch, `Libraries/Network/fetch.js` is three lines requiring it - feature-
// detects Blob by calling `new Blob()` and catching, and picks the response type from
// the answer. Without a BlobModule that constructor throws, the detection fails, and
// fetch falls back to `responseType = 'arraybuffer'`, whose text decoder is
//
//     for (var i = 0; i < view.length; i++) chars[i] = String.fromCharCode(view[i]);
//
// one byte to one code point, i.e. Latin-1. Every UTF-8 response then arrives as
// mojibake and `response.json()` parses the wrong string. The measured shape was 18
// characters where 12 were sent. So the way to make fetch decode UTF-8 is to give it
// the blob path it was written for, and that means holding bytes natively.
//
// Single-threaded on purpose: JavaScript runs on the Qt main thread in this port (see
// platform/QtEventLoop.h), so the network replies, the turbo module calls and the
// Hermes finalizer that releases a collected blob are all the same thread. If a JS
// thread is ever introduced this needs a lock, and QtEventLoop.h is the file that would
// change.
class BlobStore {
public:
    static BlobStore &instance();

    // Takes ownership of `data` under a freshly minted id, which it returns.
    std::string insert(QByteArray data);
    // The same, under an id JavaScript chose - which is how createFromParts works: the
    // JS side generates the uuid and tells native what to call the bytes.
    void insert(const std::string &blobId, QByteArray data);

    bool contains(const std::string &blobId) const;
    // Empty when the id is unknown; a caller that cares must ask contains() first,
    // because an empty blob is a legitimate answer.
    QByteArray slice(const std::string &blobId, int offset, int size) const;
    void release(const std::string &blobId);

    // For diagnostics only - see the leak note on BlobCollector in the .cpp.
    qint64 bytes() const { return bytes_; }
    size_t count() const { return blobs_.size(); }

private:
    BlobStore() = default;

    std::unordered_map<std::string, QByteArray> blobs_;
    qint64 bytes_{0};
};

// Reads a {blobId, offset, size} out of the object JavaScript passes as `blob.data`, and
// answers whether it named a blob this process is actually holding.
bool blobDataFrom(jsi::Runtime &runtime, const jsi::Object &data, std::string &blobId,
                  int &offset, int &size);

// The module React Native's Blob, File and URL.createObjectURL all sit on.
//
// It is deliberately not a websocket blob implementation: addWebSocketHandler and
// sendOverSocket are the binary-frame path, which platform/WebSocketModule.cpp does not
// route through blobs. Both THROW rather than no-op - registering this module must not
// turn the invariant an app used to get from `ws.binaryType = 'blob'` into a Blob wrapping
// a base64 string. See their definitions.
class BlobModule : public NativeBlobModuleCxxSpec<BlobModule> {
public:
    explicit BlobModule(std::shared_ptr<CallInvoker> jsInvoker);

    jsi::Object getConstants(jsi::Runtime &runtime);

    // Called by XMLHttpRequest.js at module load, before any request. This port needs no
    // handler installed - Networking below reads and writes the store directly - but it
    // is the earliest point at which a jsi::Runtime is in hand, which is where the blob
    // collector gets installed.
    void addNetworkingHandler(jsi::Runtime &runtime);

    void addWebSocketHandler(jsi::Runtime &runtime, double socketID);
    void removeWebSocketHandler(jsi::Runtime &runtime, double socketID);
    // BY VALUE, not by const reference. See the note on Appearance::setColorScheme in
    // platform/CoreModules.h: ReactCommon's bridging layer builds each argument inside
    // callFromJs and hands it over as `static_cast<ReturnT>(...)`, so a reference
    // parameter refers to a temporary that is already destroyed. It compiles, links and
    // segfaults on first use.
    void sendOverSocket(jsi::Runtime &runtime, jsi::Object blob, double socketID);
    void createFromParts(jsi::Runtime &runtime, jsi::Array parts, jsi::String withId);
    void release(jsi::Runtime &runtime, jsi::String blobId);
};

// FileReader's native half: turning blob bytes back into a string.
//
// This is the module that actually fixes the mojibake. `response.text()` on a Blob body
// goes through FileReader.readAsText, which lands here, and here the bytes are decoded
// as UTF-8 by something that knows they are bytes.
class FileReaderModule : public NativeFileReaderModuleCxxSpec<FileReaderModule> {
public:
    explicit FileReaderModule(std::shared_ptr<CallInvoker> jsInvoker);

    // Promises, not callbacks: the generated spec returns whatever the method returns as
    // the call's jsi::Value, and the JavaScript in Libraries/Blob/FileReader.js calls
    // .then on it. The answer is already in memory, so these are settled immediately.
    jsi::Value readAsDataURL(jsi::Runtime &runtime, jsi::Object data);
    jsi::Value readAsText(jsi::Runtime &runtime, jsi::Object data, jsi::String encoding);
};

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
    // `timedOut` is the port's own timer having fired, which is the ONE case where XHR's
    // timeOutError argument is the truthful answer - Qt 5.12 on the televisions has no
    // transfer timeout of its own, so sendRequest installs a SingleShot abort and this
    // flag is how finish() tells that abort apart from an app calling xhr.abort().
    void finish(int requestId, QNetworkReply *reply, bool incremental,
                const std::string &responseType, bool timedOut);

    std::unique_ptr<QNetworkAccessManager> manager_;
    std::unordered_map<int, QNetworkReply *> requests_;
    EventSender sendEvent_;
};

}  // namespace facebook::react::webos
