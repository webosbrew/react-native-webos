#include "Networking.h"

#include <QtCore/QBuffer>

#include <QtCore/QByteArray>
#include <QtCore/QtGlobal>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include "QtEventLoop.h"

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

// Per-request tracing, off unless asked for - RN_WEBOS_NET=1, the same shape as
// RN_WEBOS_PROPS and RN_WEBOS_FOCUS.
//
// It used to be unconditional, and there was a lot of it: twelve lines a request, including
// one per header and three saying which event had just been sent. On a desktop that is
// noise; on a television it is a leak. app/main.cpp sends stdout and stderr to
// /tmp/<exe>.log, /tmp is tmpfs, and 258 bytes a request is ~22 MB of RAM a day for an app
// polling once a second - none of it reclaimable while the app runs. What survives here is
// one line in and one line out, and only when someone asked to see them; a request that
// FAILED still says so unconditionally, because that is a diagnostic rather than a trace.
//
// Read once: this is on the path of every request, and getenv is not free.
bool tracing() {
    static const bool on = qEnvironmentVariableIsSet("RN_WEBOS_NET");
    return on;
}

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
    if (tracing()) {
        fprintf(stderr, "[net] %d %s %s\n", id, method.c_str(), url.c_str());
    }

    const size_t headerCount = headers.size(runtime);

    QNetworkRequest request{QUrl(QString::fromStdString(url))};
    // Redirects are followed, which is what an app expects of fetch and what the JS side
    // has no way to do for itself.
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    // An array of [name, value] pairs. Anything that is not one is skipped rather than
    // trusted: this comes from JavaScript, and a header that is not a string pair is a bug
    // in an app, not a reason to take the app down.
    for (size_t index = 0; index < headerCount; ++index) {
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
    requests_.emplace(id, reply);

    if (timeout > 0) {
        // Qt grew its own transfer timeout in 5.15, and the TVs have 5.12.
        SingleShot::call(static_cast<int>(timeout), reply, [reply]() {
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
    requests_.erase(requestId);

    const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray payload = reply->readAll();
    const std::string error =
            reply->error() == QNetworkReply::NoError ? std::string() : reply->errorString().toStdString();

    // A failure says so whatever the tracing is set to: an app that gets no answer needs a
    // reason in the log, and there is one line of it per failed request rather than per
    // request. A successful transfer is traffic, not news.
    if (!error.empty()) {
        fprintf(stderr, "[net] %d %s failed: %s\n", requestId,
                qPrintable(reply->url().toString()), error.c_str());
    } else if (tracing()) {
        fprintf(stderr, "[net] %d <- %d, %d bytes\n", requestId, status, int(payload.size()));
    }

    // The order matters: JavaScript builds the response from the header event, then the
    // body, then completes. Sending them out of order loses the body.
    sendEvent_(kResponseEvent,
               folly::dynamic::array(requestId, status == 0 ? 200 : status, headersOf(reply),
                                     reply->url().toString().toStdString()));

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

    sendEvent_(kCompleteEvent,
               folly::dynamic::array(requestId, error, error.empty() ? false : true));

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
