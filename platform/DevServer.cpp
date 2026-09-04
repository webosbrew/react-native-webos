#include "DevServer.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <folly/json.h>
#include <glog/logging.h>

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

// Where an ipk installed through developer mode lands: ares-install writes to
// /media/developer/apps/usr/palm/applications/<appid>. Everything a viewer installs goes
// somewhere else entirely - /media/cryptofs/apps for the store, /usr/palm or /mnt/lg for
// what the firmware preloaded - so this prefix is the runtime evidence that the set this
// binary is running on has been put into developer mode by whoever owns it.
//
// The trailing slash is load-bearing: without it a directory named
// /media/developerfoo/... would pass, and the comparison below appends one to the
// candidate for the same reason.
constexpr const char *kDeveloperInstallRoot = "/media/developer/apps/";

}  // namespace

bool devServerParameterAllowed(const std::string &applicationDirPath) {
    // cleanPath() collapses "." and ".." and duplicate separators. It is not needed for
    // QCoreApplication::applicationDirPath() itself - Qt resolves /proc/self/exe on Linux,
    // so that one is already canonical - but this function takes whatever it is handed,
    // and a prefix test on an uncleaned path is a prefix test that can be walked out of.
    const QString dir =
            QDir::cleanPath(QString::fromStdString(applicationDirPath)) + QLatin1Char('/');
    return dir.startsWith(QLatin1String(kDeveloperInstallRoot));
}

std::string devServerBundleUrl(const folly::dynamic &launchParameters) {
    std::string host;

    if (launchParameters.isObject()) {
        if (const auto *value = launchParameters.get_ptr("devServer");
            value != nullptr && value->isString()) {
            // Only a developer-mode install may be pointed at a bundle server; see
            // devServerParameterAllowed() in DevServer.h for why this is a path check and
            // not a build flag. Asked before the value is even copied, so a refused
            // parameter cannot reach the fetch below by some later edit.
            //
            // applicationDirPath() answers an empty string when no QCoreApplication has
            // been constructed yet, and empty fails the prefix test - so the failure mode
            // of calling this too early is "ignored", not "allowed". app/main.cpp:280
            // calls it well after QGuiApplication is up.
            const QString installedIn = QCoreApplication::applicationDirPath();
            if (devServerParameterAllowed(installedIn.toStdString())) {
                host = value->getString();
            } else {
                // Loud, because the one person who legitimately hits this - a developer
                // whose app is installed somewhere other than /media/developer/apps -
                // would otherwise see the packaged bundle load and think Metro was
                // unreachable. Costs nothing on a retail set, where no launch ever
                // carries this parameter in the first place.
                LOG(WARNING) << "[dev] ignoring devServer=" << value->getString() << ": "
                             << (installedIn.isEmpty() ? "(unknown)"
                                                       : qPrintable(installedIn))
                             << " is not a developer-mode install ("
                             << kDeveloperInstallRoot
                             << "). Install with ares-install, or set "
                                "RN_WEBOS_DEV_SERVER.";
            }
        }
    }
    // No such gate on the environment: a process inherits its environment from whoever
    // started it, and a SAM launch payload - the attacker-reachable half - cannot put a
    // variable into it. On the host target (host/main.cpp) there is no SAM at all, and
    // this is a developer's own machine.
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
