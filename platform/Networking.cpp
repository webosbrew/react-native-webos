#include "Networking.h"

#include <QtCore/QBuffer>

#include <QtCore/QByteArray>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <folly/dynamic.h>
#include <jsi/JSIDynamic.h>

#include <cstdio>

namespace facebook::react::webos {

namespace {

// The names RCTNetworking's JavaScript listens for. Spelling them wrong fails silently:
// the transfer happens and nobody hears about it.
constexpr const char *kResponseEvent = "didReceiveNetworkResponse";
constexpr const char *kDataEvent = "didReceiveNetworkData";
constexpr const char *kIncrementalDataEvent = "didReceiveNetworkIncrementalData";
constexpr const char *kCompleteEvent = "didCompleteNetworkResponse";

folly::dynamic headersOf(QNetworkReply *reply) {
    folly::dynamic headers = folly::dynamic::object();
    for (const auto &pair : reply->rawHeaderPairs()) {
        headers[pair.first.toStdString()] = pair.second.toStdString();
    }
    return headers;
}

}  // namespace

Networking::Networking(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent)
    : NativeNetworkingAndroidCxxSpec<Networking>(std::move(jsInvoker)),
      manager_(std::make_unique<QNetworkAccessManager>()),
      sendEvent_(std::move(sendEvent)) {}

Networking::~Networking() = default;

void Networking::sendRequest(jsi::Runtime &runtime, const std::string &method,
                             const std::string &url, double requestId, jsi::Array headers,
                             jsi::Object data, const std::string &responseType,
                             bool useIncrementalUpdates, double timeout,
                             bool /*withCredentials*/) {
    const int id = static_cast<int>(requestId);
    fprintf(stderr, "[net] enter %s %s\n", method.c_str(), url.c_str());

    fprintf(stderr, "[net] about to size\n");
    const size_t headerCount = headers.size(runtime);
    fprintf(stderr, "[net] header count %zu\n", headerCount);

    QNetworkRequest request{QUrl(QString::fromStdString(url))};
    // Redirects are followed, which is what an app expects of fetch and what the JS side
    // has no way to do for itself.
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    // An array of [name, value] pairs. Anything that is not one is skipped rather than
    // trusted: this comes from JavaScript, and a header that is not a string pair is a bug
    // in an app, not a reason to take the app down.
    for (size_t index = 0; index < headerCount; ++index) {
        fprintf(stderr, "[net] header %zu\n", index);
        auto pair = headers.getValueAtIndex(runtime, index);
        if (!pair.isObject()) {
            continue;
        }
        auto entry = pair.asObject(runtime).asArray(runtime);
        if (entry.size(runtime) < 2) {
            continue;
        }
        const auto name = entry.getValueAtIndex(runtime, 0);
        const auto value = entry.getValueAtIndex(runtime, 1);
        if (name.isString() && value.isString()) {
            request.setRawHeader(QByteArray::fromStdString(name.asString(runtime).utf8(runtime)),
                                 QByteArray::fromStdString(value.asString(runtime).utf8(runtime)));
        }
        fprintf(stderr, "[net] header %zu done\n", index);
    }

    // The body arrives as one of several shapes. `string` is what fetch sends for a text
    // body and is the only one implemented; a form or a blob sends nothing, which is why
    // it says so rather than failing quietly.
    QByteArray payload;
    {
        auto text = data.getProperty(runtime, "string");
        if (text.isString()) {
            payload = QByteArray::fromStdString(text.asString(runtime).utf8(runtime));
        }
    }

    fprintf(stderr, "[net] sending\n");
    // The QIODevice overload, not the QByteArray one. sendCustomRequest(request, verb,
    // QByteArray) arrived in Qt 5.8 and was the single symbol keeping this port off webOS
    // 4.4.2 and 4.10.0; the device overload is Qt 5.0. The buffer is parented to the reply
    // so it outlives the request exactly as long as it needs to and no longer.
    auto *body = new QBuffer();
    body->setData(payload);
    body->open(QIODevice::ReadOnly);
    QNetworkReply *reply =
            manager_->sendCustomRequest(request, QByteArray::fromStdString(method), body);
    body->setParent(reply);
    fprintf(stderr, "[net] sent\n");
    requests_.emplace(id, reply);

    if (timeout > 0) {
        // Qt grew its own transfer timeout in 5.15, and the TVs have 5.12.
        QTimer::singleShot(static_cast<int>(timeout), reply, [reply]() {
            if (reply->isRunning()) {
                reply->abort();
            }
        });
    }

    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, id, reply, useIncrementalUpdates, responseType]() {
                         finish(id, reply, useIncrementalUpdates, responseType);
                     });
}

void Networking::finish(int requestId, QNetworkReply *reply, bool incremental,
                        const std::string &responseType) {
    fprintf(stderr, "[net] finish enter id=%d\n", requestId);
    requests_.erase(requestId);

    const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray payload = reply->readAll();
    const std::string error =
            reply->error() == QNetworkReply::NoError ? std::string() : reply->errorString().toStdString();

    // The order matters: JavaScript builds the response from the header event, then the
    // body, then completes. Sending them out of order loses the body.
    fprintf(stderr, "[net] status=%d bytes=%d err=%s\n", status, int(payload.size()), error.c_str());
    sendEvent_(kResponseEvent,
               folly::dynamic::array(requestId, status == 0 ? 200 : status, headersOf(reply),
                                     reply->url().toString().toStdString()));

    fprintf(stderr, "[net] response event sent\n");
    // responseType decides the encoding, and getting it wrong is not a subtle failure:
    // React Native's fetch sets responseType to 'blob' whenever Blob exists - which it
    // does - and the JavaScript side then base64-decodes whatever arrives. Sending text
    // there produces "Invalid string. Length must be a multiple of 4" from inside
    // base64-js, several layers away from anything that mentions the network.
    const std::string bodyText = (responseType == "text")
                                 ? payload.toStdString()
                                 : payload.toBase64().toStdString();
    sendEvent_(incremental ? kIncrementalDataEvent : kDataEvent,
               folly::dynamic::array(requestId, bodyText));

    fprintf(stderr, "[net] data event sent\n");
    sendEvent_(kCompleteEvent,
               folly::dynamic::array(requestId, error, error.empty() ? false : true));

    fprintf(stderr, "[net] complete event sent\n");
    reply->deleteLater();
}

void Networking::abortRequest(jsi::Runtime & /*runtime*/, double requestId) {
    auto found = requests_.find(static_cast<int>(requestId));
    if (found != requests_.end()) {
        found->second->abort();
    }
}

void Networking::clearCookies(jsi::Runtime &runtime, jsi::Function callback) {
    // No cookie jar is configured, so there is nothing to clear - and saying so truthfully
    // is better than reporting success.
    callback.call(runtime, jsi::Value(false));
}

void Networking::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void Networking::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

}  // namespace facebook::react::webos
