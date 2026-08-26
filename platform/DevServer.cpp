#include "DevServer.h"

#include <QtCore/QByteArray>
#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <folly/json.h>

#include <cstdio>
#include <cstdlib>

namespace facebook::react::webos {

namespace {

// Metro's query string. `dev` brings warnings and the developer menu, and `hot` is what
// makes Metro inject the HMR client into the bundle - without it the bundle loads and never
// updates, which looks like Fast Refresh being broken rather than absent.
//
// Deliberately no `inlineSourceMap`: it takes this bundle from 4 MB to 14 MB, and a
// television has a few hundred megabytes to work with. Metro still serves the map at
// /index.map for anything that wants to symbolicate.
constexpr const char *kBundleQuery = "?platform=webos&dev=true&hot=true&minify=false";

}  // namespace

std::string devServerBundleUrl(const folly::dynamic &launchParameters) {
    std::string host;

    if (launchParameters.isObject()) {
        if (const auto *value = launchParameters.get_ptr("devServer");
            value != nullptr && value->isString()) {
            host = value->getString();
        }
    }
    if (host.empty()) {
        if (const char *fromEnvironment = std::getenv("RN_WEBOS_DEV_SERVER");
            fromEnvironment != nullptr) {
            host = fromEnvironment;
        }
    }
    if (host.empty()) {
        return {};
    }

    if (host.rfind("http://", 0) != 0 && host.rfind("https://", 0) != 0) {
        host = "http://" + host;
    }
    if (host.find(':', host.find("//") + 2) == std::string::npos) {
        host += ":8081";
    }
    // Which entry Metro should build. The default matches React Native's convention - an
    // index.js beside package.json - and `bundleEntry` picks another, which is what a
    // repository with several apps in it needs.
    std::string entry = "index";
    if (launchParameters.isObject()) {
        if (const auto *value = launchParameters.get_ptr("bundleEntry");
            value != nullptr && value->isString()) {
            entry = value->getString();
        }
    }
    return host + "/" + entry + ".bundle" + kBundleQuery;
}

bool fastRefreshRequested(const folly::dynamic &launchParameters) {
    if (!launchParameters.isObject()) {
        return false;
    }
    const auto *value = launchParameters.get_ptr("fastRefresh");
    if (value == nullptr) {
        return false;
    }
    if (value->isBool()) {
        return value->getBool();
    }
    return value->isString() && value->getString() == "true";
}

void splitBundleUrl(const std::string &url, std::string &host, int &port) {
    const QUrl parsed(QString::fromStdString(url));
    host = parsed.host().toStdString();
    port = parsed.port(8081);
}

std::string fetchBundle(const std::string &url, std::string &error) {
    QNetworkAccessManager manager;
    QNetworkRequest request{QUrl(QString::fromStdString(url))};
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    QNetworkReply *reply = manager.get(request);

    // A local event loop, which is the ordinary Qt way to wait for one thing before the
    // application's own loop exists. Bounded, because a dev server that is not running
    // should fall back to the packaged bundle rather than leave a television on a black
    // screen: Metro takes a while to build, so the wait is generous.
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(30000);
    loop.exec();

    if (!reply->isFinished()) {
        reply->abort();
        error = "timed out";
        reply->deleteLater();
        return {};
    }
    if (reply->error() != QNetworkReply::NoError) {
        error = reply->errorString().toStdString();
        reply->deleteLater();
        return {};
    }

    const QByteArray body = reply->readAll();
    reply->deleteLater();

    // Metro answers a build failure with a JSON error document and status 500; taken as a
    // bundle it would fail somewhere inside Hermes with nothing to point at.
    if (body.startsWith("{\"type\":\"") || body.startsWith("{\n  \"type\"")) {
        error = "Metro returned an error: " + body.left(400).toStdString();
        return {};
    }
    return body.toStdString();
}

}  // namespace facebook::react::webos
