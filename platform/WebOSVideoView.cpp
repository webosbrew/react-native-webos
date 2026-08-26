#include "WebOSVideoView.h"

#include "LunaService.h"
#include "webos_shell.h"
#include "webos_foreign.h"

#include <QtGui/QRegion>
#include <QtQuick/QQuickWindow>

#include <folly/json.h>

#include <cstdio>

namespace facebook::react::webos {

namespace {

// Whether one message from the pipeline is the one we are looking for. com.webos.media
// reports state changes as an object with a single key naming the change, rather than a
// "type" field, so this reads the shape rather than a discriminator.
bool has(const folly::dynamic &message, const char *name) {
    return message.isObject() && message.get_ptr(name) != nullptr;
}

}  // namespace

WebOSVideoView::WebOSVideoView(QQuickItem *parent) : WebOSView(parent) {}

WebOSVideoView::~WebOSVideoView() {
    unload();
    if (imported_ != nullptr && ::webos::imported_destroy != nullptr) {
        ::webos::imported_destroy(imported_);
    }
    if (exported_ != nullptr && ::webos::exported_destroy != nullptr) {
        ::webos::exported_destroy(exported_);
    }
}

bool WebOSVideoView::ensurePlane() {
    if (exported_ != nullptr) {
        return !windowId_.isEmpty();
    }
    if (!::webos::foreignSupported()) {
        fprintf(stderr, "[video] this television has no wl_webos_foreign - webOS 4 or older\n");
        return false;
    }
    if (window() == nullptr) {
        // Not parented into a window yet, which is the normal case on the first prop update:
        // a mounting transaction creates a view, gives it props, and only then inserts it.
        // itemChange picks this up again when the window arrives.
        return false;
    }

    void *platform = ::webos::platform_instance();
    void *foreign = platform != nullptr ? ::webos::platform_foreign(platform) : nullptr;
    if (foreign == nullptr) {
        fprintf(stderr, "[video] WebOSPlatform::webOSForeign() returned nothing\n");
        return false;
    }

    exported_ = ::webos::foreign_export_element(foreign, window(), ::webos::ExportedVideoObject);
    if (exported_ == nullptr) {
        fprintf(stderr, "[video] export_element returned nothing\n");
        return false;
    }

    // The compositor assigns the id, so it is not there the instant the element is. It
    // arrives within a round trip; the alternative is connecting to windowIdAssigned, which
    // needs the moc-generated metaobject of a class with no public definition.
    for (int attempt = 0; attempt < 100 && windowId_.isEmpty(); ++attempt) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        windowId_ = ::webos::exported_get_window_id(exported_);
    }
    if (windowId_.isEmpty()) {
        fprintf(stderr, "[video] no window id was assigned\n");
        return false;
    }
    fprintf(stderr, "[video] exported window %s\n", qPrintable(windowId_));

    // The hole, so the plane shows through a surface the app has painted. Importing our own
    // exported window is what the protocol asks for: export declares the region, import and
    // punch-through make the compositor cut through to it.
    if (::webos::foreign_import_element != nullptr &&
        ::webos::imported_request_punch_through != nullptr) {
        imported_ = ::webos::foreign_import_element(foreign, windowId_, ::webos::ExportedVideoObject);
        if (imported_ != nullptr) {
            ::webos::imported_request_punch_through(imported_, QString());
        }
        fprintf(stderr, "[video] punch-through: imported=%p\n", imported_);
    } else {
        fprintf(stderr, "[video] no punch-through API on this television\n");
    }
    return true;
}

void WebOSVideoView::applyPlaneGeometry() {
    if (exported_ == nullptr || ::webos::exported_set_window == nullptr || window() == nullptr) {
        return;
    }

    // Where this item is on the television, not where it is in its parent: the plane is
    // positioned in screen coordinates, and a video inside a scrolled list is somewhere
    // quite different from its own origin.
    const QPointF topLeft = mapToScene(QPointF(0, 0));
    const QRect destination(qRound(topLeft.x()), qRound(topLeft.y()), qRound(width()),
                            qRound(height()));
    if (destination.isEmpty()) {
        return;
    }

    // Until the decoder says otherwise, assume the picture matches the destination - which
    // is right often enough to avoid a visible jump, and is corrected on videoInfo.
    const QSize picture = naturalSize_.isEmpty() ? destination.size() : naturalSize_;
    const QRegion source(0, 0, picture.width(), picture.height());

    if (resizeMode_ == QLatin1String("cover") && !naturalSize_.isEmpty()) {
        // Fill the rectangle and lose the overflow. The crop is expressed on the source
        // side, so the compositor scales what is left rather than the app scaling anything.
        const double scale = std::max(double(destination.width()) / picture.width(),
                                      double(destination.height()) / picture.height());
        const int visibleWidth = qRound(destination.width() / scale);
        const int visibleHeight = qRound(destination.height() / scale);
        const QRegion cropped((picture.width() - visibleWidth) / 2,
                              (picture.height() - visibleHeight) / 2, visibleWidth,
                              visibleHeight);
        ::webos::exported_set_window(exported_, cropped, QRegion(destination));
        return;
    }

    if (!naturalSize_.isEmpty()) {
        // "contain": keep the aspect ratio and letterbox, by shrinking the destination
        // rather than by drawing bars - there is nothing to draw bars with, and the app's
        // own background shows through where the plane is not.
        const double scale = std::min(double(destination.width()) / picture.width(),
                                      double(destination.height()) / picture.height());
        const int fittedWidth = qRound(picture.width() * scale);
        const int fittedHeight = qRound(picture.height() * scale);
        const QRect fitted(destination.x() + (destination.width() - fittedWidth) / 2,
                           destination.y() + (destination.height() - fittedHeight) / 2,
                           fittedWidth, fittedHeight);
        ::webos::exported_set_window(exported_, source, QRegion(fitted));
        return;
    }

    ::webos::exported_set_window(exported_, source, QRegion(destination));
    fprintf(stderr, "[video] plane src %dx%d -> dst %d,%d %dx%d\n", picture.width(),
            picture.height(), destination.x(), destination.y(), destination.width(),
            destination.height());
}

void WebOSVideoView::applyVideoProps(const WebOSVideoProps &props) {
    applyProps(props);
    fprintf(stderr, "[video] props: source='%s' paused=%d mode=%s\n", props.source.c_str(),
            props.paused ? 1 : 0, props.resizeMode.c_str());

    paused_ = props.paused;
    repeat_ = props.repeat;
    muted_ = props.muted;
    volume_ = props.volume;

    const QString resizeMode = QString::fromStdString(props.resizeMode);
    if (resizeMode != resizeMode_) {
        resizeMode_ = resizeMode;
        applyPlaneGeometry();
    }

    const QString source = QString::fromStdString(props.source);
    if (source != source_) {
        source_ = source;
        unload();
        if (!source_.isEmpty()) {
            load(source_);
        }
    } else if (!mediaId_.empty()) {
        const std::string id = R"({"mediaId":")" + mediaId_ + R"("})";
        LunaService::callWithoutRuntime(
                paused_ ? "luna://com.webos.media/pause" : "luna://com.webos.media/play", id);
        // Volume is 0 to 100 on the bus and 0 to 1 in React Native, and muting is a volume
        // of zero rather than a separate state the pipeline keeps.
        const int level = muted_ ? 0 : qBound(0, qRound(volume_ * 100), 100);
        LunaService::callWithoutRuntime(
                "luna://com.webos.media/setVolume",
                R"({"mediaId":")" + mediaId_ + R"(","volume":)" + std::to_string(level) + "}");
    }
}

void WebOSVideoView::load(const QString &uri) {
    if (!ensurePlane()) {
        return;
    }

    const QByteArray appIdEnv = qgetenv("APPID");
    const std::string appId =
            appIdEnv.isEmpty() ? "org.webosbrew.rn.example" : appIdEnv.toStdString();

    // Two routes into this pipeline, and they take the window differently.
    //
    // Feeding elementary streams through StarfishMediaAPIs - what webosbrew/samples'
    // media/smp does - puts appId and windowId inside the Load payload, wrapped in a
    // one-element "args" array, because that payload reaches starfish's own
    // parseLoadMessage untouched.
    //
    // Handing over a URI through com.webos.media does not. umediaserver builds its own load
    // message for the generic pipeline, and a payload written the other way is simply not
    // read: the pipeline loads, reaches the "play" state, and complains a long way from the
    // app that there is no appId and that windowId is empty - while decoding into no window
    // at all. What it wants instead is two more calls, which umediaserver exposes as
    // methods precisely for this route.
    // The region first, so LSM knows what this exported id refers to before anything asks
    // it for a video window.
    applyPlaneGeometry();

    // The shape here is the television's own, read off the Qt media backend LG ships in
    // /usr/lib/qt5/plugins/mediaservice/libqtmultimedia_umedia.so - which drives this exact
    // service, from Qt, through WebOSExported, and therefore had already answered every
    // question this raised. Its strings name the keys: option, appId, windowId,
    // videoDisplayMode, mediaTransportType. It even carries the message for the case
    // handled above - "Window ID from LSM is not received yet! Will load media once
    // available".
    //
    // `payload` is an object, not a string holding JSON, and that is the difference between
    // the two routes into this pipeline. Feeding elementary streams through
    // StarfishMediaAPIs - what webosbrew/samples' media/smp does - hands over a string that
    // starfish parses itself, wrapped in a one-element "args" array. com.webos.media parses
    // this instead and builds starfish's message from it. Send a string here and the load
    // succeeds, the pipeline reaches "play", and the picture is decoded into no window at
    // all, while starfish complains a long way from the app that there is no appId.
    // avSink names which of the television's planes this pipeline gets. Without it the
    // connector reports "sinkInfo is empty", never finishes tryConnect - "No render_status"
    // - and the plane shows the first decoded picture and then stops, which looks
    // convincingly like a video that will not play rather than one that was never wired to
    // an output. main_video and sub_video are the two the pipeline knows, and main_sound is
    // its audio counterpart; a television has one main plane, so an app gets that one.
    folly::dynamic option = folly::dynamic::object("appId", appId)(
            "windowId", windowId_.toStdString())("videoDisplayMode", "Default")(
            "mediaTransportType", "URI")(
            "avSink",
            folly::dynamic::object("videoSink",
                                   folly::dynamic::object("type", "main_video"))(
                    "audioSink", folly::dynamic::object("type", "main_sound")));
    const std::string request = folly::toJson(folly::dynamic::object(
            "uri", uri.toStdString())("type", "media")(
            "payload", folly::dynamic::object("option", option)));
    fprintf(stderr, "[video] load request: %s\n", request.c_str());

    const std::string reply = LunaService::callSync("luna://com.webos.media/load", request, 8000);
    try {
        const auto parsed = folly::parseJson(reply);
        if (const auto *id = parsed.get_ptr("mediaId"); id != nullptr && id->isString()) {
            mediaId_ = id->getString();
        }
    } catch (const std::exception &failure) {
        fprintf(stderr, "[video] load reply not understood: %s\n", failure.what());
    }

    if (mediaId_.empty()) {
        fprintf(stderr, "[video] load failed: %s\n", reply.c_str());
        if (const auto *events = emitter()) {
            events->onError(reply.empty() ? "the media service did not answer" : reply);
        }
        return;
    }
    fprintf(stderr, "[video] loaded %s as %s\n", qPrintable(uri), mediaId_.c_str());

    // Before play, and before anything asks the video sink to start: the sink is created
    // shortly after load, and one that was created without a window stays without one.
    LunaService::callWithoutRuntime(
            "luna://com.webos.media/setAppId",
            folly::toJson(folly::dynamic::object("mediaId", mediaId_)("appId", appId)));
    LunaService::callWithoutRuntime(
            "luna://com.webos.media/setWindowId",
            folly::toJson(folly::dynamic::object("mediaId", mediaId_)(
                    "windowId", windowId_.toStdString())));

    subscribeToPipeline();
    applyPlaneGeometry();
    if (!paused_) {
        LunaService::callWithoutRuntime("luna://com.webos.media/play",
                                        R"({"mediaId":")" + mediaId_ + R"("})");
    }
}

void WebOSVideoView::unload() {
    if (mediaId_.empty()) {
        return;
    }
    LunaService::callWithoutRuntime("luna://com.webos.media/unload",
                                    R"({"mediaId":")" + mediaId_ + R"("})");
    mediaId_.clear();
    naturalSize_ = QSize();
    duration_ = 0;
}

void WebOSVideoView::subscribeToPipeline() {
    LunaService::subscribe("luna://com.webos.media/subscribe",
                           R"({"mediaId":")" + mediaId_ + R"(","subscribe":true})", this,
                           [this](const std::string &json) { handlePipelineMessage(json); });
}

void WebOSVideoView::handlePipelineMessage(const std::string &json) {
    folly::dynamic message;
    try {
        message = folly::parseJson(json);
    } catch (const std::exception &) {
        return;
    }
    const auto *events = emitter();

    if (has(message, "videoInfo")) {
        const auto &info = message["videoInfo"];
        const auto *width = info.get_ptr("width");
        const auto *height = info.get_ptr("height");
        if (width != nullptr && height != nullptr) {
            naturalSize_ = QSize(int(width->asInt()), int(height->asInt()));
            // The first guess about the picture's size is always wrong, which is the whole
            // reason the plane geometry is re-appliable rather than set once at load.
            applyPlaneGeometry();
            if (events != nullptr) {
                events->onLoad(duration_, naturalSize_.width(), naturalSize_.height());
            }
        }
    }
    if (has(message, "sourceInfo")) {
        const auto &info = message["sourceInfo"];
        if (const auto *programs = info.get_ptr("programInfo");
            programs != nullptr && programs->isArray() && !programs->empty()) {
            if (const auto *duration = programs->at(0).get_ptr("duration")) {
                duration_ = double(duration->asInt()) / 1000.0;
            }
        }
    }
    if (has(message, "currentTime") && events != nullptr) {
        events->onProgress(double(message["currentTime"].asInt()) / 1000.0, duration_);
    }
    if (has(message, "endOfStream")) {
        if (repeat_ && !mediaId_.empty()) {
            LunaService::callWithoutRuntime(
                    "luna://com.webos.media/seek",
                    R"({"mediaId":")" + mediaId_ + R"(","position":0})");
            LunaService::callWithoutRuntime("luna://com.webos.media/play",
                                            R"({"mediaId":")" + mediaId_ + R"("})");
        } else if (events != nullptr) {
            events->onEnd();
        }
    }
    if (has(message, "bufferingStart") && events != nullptr) {
        events->onBuffer(true);
    }
    if (has(message, "bufferingEnd") && events != nullptr) {
        events->onBuffer(false);
    }
    if (has(message, "error") && events != nullptr) {
        events->onError(folly::toJson(message["error"]));
    }
}

void WebOSVideoView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) {
    WebOSView::geometryChanged(newGeometry, oldGeometry);
    applyPlaneGeometry();
}

void WebOSVideoView::itemChange(ItemChange change, const ItemChangeData &value) {
    WebOSView::itemChange(change, value);
    if (change != ItemSceneChange || value.window == nullptr) {
        return;
    }
    // A window at last. Anything the props asked for before this point was deferred, because
    // a plane is exported *from* a window and there was none.
    if (!source_.isEmpty() && mediaId_.empty()) {
        load(source_);
    } else {
        applyPlaneGeometry();
    }
}

const WebOSVideoEventEmitter *WebOSVideoView::emitter() const {
    return static_cast<const WebOSVideoEventEmitter *>(eventEmitter().get());
}

}  // namespace facebook::react::webos
