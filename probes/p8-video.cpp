// P8: video on the hardware plane, without React Native in the way.
//
// The one thing about video on a television that cannot be reasoned out from headers is
// whether the picture actually appears, and where. Every other part of this port could be
// checked by reading React Native's source; this part is a compositor, a decoder and a
// plane the app never touches, and the only honest test is a set with something on it.
//
// So this proves the seam and nothing else:
//
//   1. wl_webos_foreign is on this television at all, through libwebos-platform-interface
//   2. an exported window can be created and gives back a window id
//   3. com.webos.media loads a URI into that window id and plays it
//   4. the picture lands where setExportedWindow was told to put it
//   5. whether a punch-through has to be *requested* for it to show through an opaque app
//
// Point five is the reason the window here is deliberately painted an obvious colour rather
// than left transparent. SDL's webOS driver clears its whole surface to RGBA(0,0,0,0), which
// it can afford because it owns the screen. A React Native app draws a UI and cannot, so if
// video needs a transparent window then it needs one, and it is better to find that out in
// forty lines than after a component is built on the assumption that it does not.
//
//   ares-do -d <tv> exec 'cd /media/developer/temp/p8 && ./p8 <uri>'
#include "webos_shell.h"
#include "webos_foreign.h"

#include <webos-helpers/libhelpers.h>

#include <QtGui/QRegion>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtQuick/QQuickWindow>

#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>

namespace {

// One luna call, answered before returning. platform/LunaService.cpp does this properly for
// the app; a probe keeps its own copy so that it links against libhelpers and Qt and
// nothing else - the point of a probe being that it fails for one reason at a time.
std::string lunaCall(const std::string &uri, const std::string &payload, int timeoutMs = 8000) {
    struct Call {
        HContext context{};
        std::mutex mutex;
        std::condition_variable ready;
        std::string reply;
        bool answered{false};
    };
    auto call = std::make_shared<Call>();

    call->context.multiple = false;
    call->context.pub = true;
    call->context.callback = [](LSHandle *, LSMessage *message, void *rawContext) -> bool {
        // libhelpers hands the HContext back, not the userdata - a distinction that costs
        // an afternoon when it is got wrong, because the wrong cast happens to work.
        auto *context = static_cast<HContext *>(rawContext);
        auto *shared = static_cast<std::shared_ptr<Call> *>(context->userdata);
        const char *body = HLunaServiceMessage(message);
        {
            std::lock_guard<std::mutex> lock((*shared)->mutex);
            (*shared)->reply = body != nullptr ? body : "";
            (*shared)->answered = true;
        }
        (*shared)->ready.notify_all();
        return true;
    };
    auto *holder = new std::shared_ptr<Call>(call);
    call->context.userdata = holder;

    const int started = HLunaServiceCall(uri.c_str(), payload.c_str(), &call->context);
    if (started != 0) {
        printf("P8: HLunaServiceCall(%s) refused with %d\n", uri.c_str(), started);
        delete holder;
        return {};
    }

    std::unique_lock<std::mutex> lock(call->mutex);
    const bool answered = call->ready.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                               [&call]() { return call->answered; });
    if (!answered) {
        printf("P8: %s did not answer within %d ms\n", uri.c_str(), timeoutMs);
    }
    return call->reply;
}

// Just enough JSON to read one string out of a reply. Pulling in folly for this would mean
// linking half of ReactCommon into a probe about a video plane.
std::string stringField(const std::string &json, const std::string &name) {
    const std::string key = "\"" + name + "\"";
    auto at = json.find(key);
    if (at == std::string::npos) {
        return {};
    }
    at = json.find(':', at + key.size());
    if (at == std::string::npos) {
        return {};
    }
    const auto open = json.find('"', at);
    if (open == std::string::npos) {
        return {};
    }
    const auto close = json.find('"', open + 1);
    if (close == std::string::npos) {
        return {};
    }
    return json.substr(open + 1, close - open - 1);
}

std::string jsonEscape(const std::string &text) {
    std::string out;
    for (char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out;
}

// Where the video goes: not fullscreen, deliberately. A picture that fills the screen looks
// the same whether the destination rectangle was honoured or ignored, and this is a test of
// whether it was honoured.
const QRect kVideoRect(240, 135, 1440, 810);

}  // namespace

int main(int argc, char *argv[]) {
    const std::string uri =
            argc > 1 ? argv[1]
                     : "http://commondatastorage.googleapis.com/gtv-videos-bucket/sample/"
                       "BigBuckBunny.mp4";

    qputenv("QT_QPA_PLATFORM", "wayland");
    QGuiApplication app(argc, argv);

    QQuickWindow window;
    window.resize(1920, 1080);
    // Opaque, and a colour nothing else on the television uses. If the video shows through
    // this, the plane is genuinely behind the surface and no transparency was needed. If the
    // screen stays magenta, it was.
    window.setColor(QColor("#ff00ff"));
    window.create();

    const QByteArray appId = qgetenv("APPID");
    const QString appIdText = appId.isEmpty() ? QStringLiteral("org.webosbrew.rn.example")
                                              : QString::fromUtf8(appId);
    webos::setAppId(&window, appIdText);
    window.showFullScreen();

    if (!webos::foreignSupported()) {
        printf("P8: no wl_webos_foreign on this television - webOS 4 or earlier\n");
        return 1;
    }

    void *platform = webos::platform_instance();
    void *foreign = platform != nullptr ? webos::platform_foreign(platform) : nullptr;
    if (foreign == nullptr) {
        printf("P8: WebOSPlatform::webOSForeign() returned nothing\n");
        return 1;
    }

    void *exported = webos::foreign_export_element(foreign, &window,
                                                   webos::ExportedVideoObject);
    if (exported == nullptr) {
        printf("P8: export_element returned nothing\n");
        return 1;
    }

    // The id is assigned by the compositor, so it is not there the instant the element is.
    // A signal reports it; this waits for the round trip instead, because a probe with no
    // moc is simpler than a probe with one, and everything after this needs the id anyway.
    QString windowId;
    for (int attempt = 0; attempt < 200 && windowId.isEmpty(); ++attempt) {
        QCoreApplication::processEvents();
        windowId = webos::exported_get_window_id(exported);
        if (windowId.isEmpty()) {
            QThread::msleep(10);
        }
    }
    printf("P8: exported window id = '%s'\n", qPrintable(windowId));
    if (windowId.isEmpty()) {
        printf("P8: no window id, so nothing can be told where to draw\n");
        return 1;
    }

    // The id goes *inside* the load payload. setWindowId arrived in webOS 6.4 and this is
    // the route that works on 5 as well, which is the whole reason the element is created
    // before the pipeline rather than after it.
    // payload is a *string* containing JSON, not an object - the pipeline parses it itself.
    const std::string inner = "{\"option\":{\"appId\":\"" + appIdText.toStdString() +
                              "\",\"windowId\":\"" + windowId.toStdString() + "\"}}";
    const std::string request = "{\"uri\":\"" + jsonEscape(uri) +
                                "\",\"type\":\"media\",\"payload\":\"" +
                                jsonEscape(inner) + "\"}";

    const std::string reply = lunaCall("luna://com.webos.media/load", request);
    printf("P8: load -> %s\n", reply.c_str());

    const std::string mediaId = stringField(reply, "mediaId");
    if (mediaId.empty()) {
        printf("P8: no mediaId, so there is nothing to play\n");
        return 1;
    }

    // Source is the picture's own size and is not known until the decoder says so; 1920x1080
    // is a guess that is right often enough for a probe. The real component re-applies this
    // when videoInfo arrives, which is exactly why it has to be re-appliable.
    const QRegion source(0, 0, 1920, 1080);
    const QRegion destination(kVideoRect);
    webos::exported_set_window(exported, source, destination);
    printf("P8: destination %d,%d %dx%d\n", kVideoRect.x(), kVideoRect.y(),
           kVideoRect.width(), kVideoRect.height());

    // The hole. Importing our own exported window and asking for a punch-through is what
    // makes the compositor cut through this surface for that region - as opposed to the app
    // being transparent everywhere, which is what SDL does and what a UI cannot do.
    void *imported = webos::foreign_import_element != nullptr
                             ? webos::foreign_import_element(foreign, windowId,
                                                             webos::ExportedVideoObject)
                             : nullptr;
    if (imported != nullptr && webos::imported_request_punch_through != nullptr) {
        webos::imported_request_punch_through(imported, QString());
        printf("P8: punch-through requested\n");
    } else {
        printf("P8: no punch-through available; relying on the exported type alone\n");
    }

    const std::string playReply =
            lunaCall("luna://com.webos.media/play", R"({"mediaId":")" + mediaId + R"("})");
    printf("P8: play -> %s\n", playReply.c_str());

    // Long enough to screenshot, then leave the plane the way it was found.
    QTimer::singleShot(25000, &app, [&]() {
        lunaCall("luna://com.webos.media/unload", R"({"mediaId":")" + mediaId + R"("})");
        if (imported != nullptr && webos::imported_destroy != nullptr) {
            webos::imported_destroy(imported);
        }
        if (webos::exported_destroy != nullptr) {
            webos::exported_destroy(exported);
        }
        printf("P8 OK\n");
        std::fflush(nullptr);
        QCoreApplication::quit();
    });

    return app.exec();
}
