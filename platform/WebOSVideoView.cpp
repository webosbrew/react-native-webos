#include "WebOSVideoView.h"

#include <QtMultimedia/QMediaPlayer>
#include <QtMultimedia/QMediaService>
#include <QtMultimedia/QVideoWindowControl>
#include <QtQuick/QQuickWindow>

#include "webos_shell.h"
#include "webos_foreign.h"
#include <QtGui/QRegion>

#include <QtCore/QtGlobal>
#include <cstdio>

namespace facebook::react::webos {

WebOSVideoView::WebOSVideoView(QQuickItem *parent) : WebOSView(parent) {}

WebOSVideoView::~WebOSVideoView() {
    // Stopped rather than left to the destructor: a pipeline holds a hardware decoder, and
    // one left running is one the next app cannot have.
    if (player_ != nullptr) {
        player_->stop();
    }
    if (imported_ != nullptr && ::webos::imported_destroy != nullptr) {
        ::webos::imported_destroy(imported_);
    }
    if (exported_ != nullptr && ::webos::exported_destroy != nullptr) {
        ::webos::exported_destroy(exported_);
    }
}

bool WebOSVideoView::ensurePlayer() {
    if (player_ != nullptr) {
        return windowControl_ != nullptr;
    }
    if (window() == nullptr) {
        // Not parented into a window yet, which is the normal case on the first prop update:
        // a mounting transaction creates a view, gives it props, and only then inserts it.
        // itemChange picks this up again when the window arrives.
        return false;
    }

    player_ = new QMediaPlayer(this, QMediaPlayer::VideoSurface);

    // The window control is how a plane-based backend is driven: it takes a rectangle rather
    // than a surface to paint into. Asking the service for it by interface id is the
    // documented route, and it doubles as the test for whether this television has the webOS
    // backend at all.
    if (QMediaService *service = player_->service()) {
        windowControl_ = qobject_cast<QVideoWindowControl *>(
                service->requestControl(QVideoWindowControl_iid));
    }
    if (windowControl_ == nullptr) {
        fprintf(stderr,
                "[video] no QVideoWindowControl - is the umedia mediaservice plugin there?\n");
        return false;
    }

    ensurePunchThrough();

    // Which window the plane belongs to. The backend exports an element *from* a QWindow -
    // its log says "Window is not created yet!" when it cannot find one - and this is how it
    // is told which. Without it the plane is created against nothing and the picture never
    // appears, while playback runs and reports position quite happily.
    windowControl_->setWinId(window()->winId());

    // QMediaPlayer's signals are React Native's events, almost one for one. This is the part
    // a hand-written pipeline has to build out of a luna subscription, and the part that was
    // still missing when it was.
    QObject::connect(
            player_, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                const auto *events = emitter();
                if (events == nullptr) {
                    return;
                }
                switch (status) {
                    case QMediaPlayer::BufferingMedia:
                    case QMediaPlayer::StalledMedia:
                        events->onBuffer(true);
                        break;
                    case QMediaPlayer::BufferedMedia:
                        events->onBuffer(false);
                        break;
                    case QMediaPlayer::LoadedMedia: {
                        // nativeSize is what the decoder found, and it is not known before
                        // this - which is why the plane is positioned again here rather than
                        // only at layout.
                        const QSize size = windowControl_->nativeSize();
                        applyPlaneGeometry();
                        events->onLoad(double(player_->duration()) / 1000.0, size.width(),
                                       size.height());
                        break;
                    }
                    case QMediaPlayer::EndOfMedia:
                        if (repeat_) {
                            player_->setPosition(0);
                            player_->play();
                        } else {
                            events->onEnd();
                        }
                        break;
                    default:
                        break;
                }
            });

    QObject::connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 position) {
        if (const auto *events = emitter()) {
            events->onProgress(double(position) / 1000.0, double(player_->duration()) / 1000.0);
        }
    });

    // Disambiguated by hand: QMediaPlayer has both an `error` signal and an `error()`
    // getter, and the address of the name alone does not say which is meant.
    QObject::connect(
            player_,
            static_cast<void (QMediaPlayer::*)(QMediaPlayer::Error)>(&QMediaPlayer::error),
            this, [this](QMediaPlayer::Error) {
                fprintf(stderr, "[video] %s\n", qPrintable(player_->errorString()));
                if (const auto *events = emitter()) {
                    events->onError(player_->errorString().toStdString());
                }
            });

    return true;
}

bool WebOSVideoView::ensurePunchThrough() {
    if (exported_ != nullptr) {
        return imported_ != nullptr;
    }
    if (!::webos::foreignSupported() || ::webos::foreign_import_element == nullptr ||
        ::webos::imported_request_punch_through == nullptr || window() == nullptr) {
        return false;
    }
    void *platform = ::webos::platform_instance();
    void *foreign = platform != nullptr ? ::webos::platform_foreign(platform) : nullptr;
    if (foreign == nullptr) {
        return false;
    }
    exported_ = ::webos::foreign_export_element(foreign, window(), ::webos::ExportedVideoObject);
    if (exported_ == nullptr) {
        return false;
    }
    QString windowId;
    for (int attempt = 0; attempt < 100 && windowId.isEmpty(); ++attempt) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        windowId = ::webos::exported_get_window_id(exported_);
    }
    if (windowId.isEmpty()) {
        return false;
    }
    imported_ = ::webos::foreign_import_element(foreign, windowId, ::webos::ExportedVideoObject);
    if (imported_ != nullptr) {
        ::webos::imported_request_punch_through(imported_, QString());
    }
    fprintf(stderr, "[video] punch-through %s via %s\n", imported_ != nullptr ? "on" : "off",
            qPrintable(windowId));
    return imported_ != nullptr;
}

void WebOSVideoView::applyPlaneGeometry() {
    if (windowControl_ == nullptr || window() == nullptr) {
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
    windowControl_->setDisplayRect(destination);
    // The hole follows the picture.
    if (exported_ != nullptr && ::webos::exported_set_window != nullptr) {
        ::webos::exported_set_window(exported_, QRegion(0, 0, destination.width(),
                                                        destination.height()),
                                     QRegion(destination));
    }
    const QRect readback = windowControl_->displayRect();
    const QSize native = windowControl_->nativeSize();
    fprintf(stderr,
            "[video] plane asked %d,%d %dx%d; control says %d,%d %dx%d; native %dx%d; "
            "fullScreen=%d\n",
            destination.x(), destination.y(), destination.width(), destination.height(),
            readback.x(), readback.y(), readback.width(), readback.height(), native.width(),
            native.height(), windowControl_->isFullScreen() ? 1 : 0);
    // contain letterboxes, cover fills and crops - the same two words <Image> uses, and two
    // modes Qt already has names for.
    if (qEnvironmentVariableIsSet("RN_WEBOS_VIDEO_FULLSCREEN")) {
        windowControl_->setFullScreen(true);
    }
    windowControl_->repaint();
    windowControl_->setAspectRatioMode(resizeMode_ == QLatin1String("cover")
                                               ? Qt::KeepAspectRatioByExpanding
                                               : Qt::KeepAspectRatio);
}

void WebOSVideoView::applyVideoProps(const WebOSVideoProps &props) {
    applyProps(props);

    repeat_ = props.repeat;
    paused_ = props.paused;

    const QString resizeMode = QString::fromStdString(props.resizeMode);
    if (resizeMode != resizeMode_) {
        resizeMode_ = resizeMode;
        applyPlaneGeometry();
    }

    const QString source = QString::fromStdString(props.source);
    const bool sourceChanged = source != source_;
    source_ = source;

    if (!ensurePlayer()) {
        return;
    }

    if (sourceChanged) {
        if (source_.isEmpty()) {
            player_->stop();
        } else {
            fprintf(stderr, "[video] playing %s\n", qPrintable(source_));
            player_->setMedia(QUrl(source_));
            applyPlaneGeometry();
        }
    }

    // Volume is 0 to 100 in Qt and 0 to 1 in React Native. Muting is its own flag rather
    // than a volume of zero, so unmuting restores what the app asked for.
    volume_ = props.volume;
    muted_ = props.muted;
    player_->setVolume(qBound(0, qRound(volume_ * 100), 100));
    player_->setMuted(muted_);

    if (!source_.isEmpty()) {
        if (paused_) {
            player_->pause();
        } else {
            player_->play();
        }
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
    // a video plane belongs to a window and there was none.
    if (player_ == nullptr && !source_.isEmpty() && ensurePlayer()) {
        fprintf(stderr, "[video] playing %s\n", qPrintable(source_));
        player_->setMedia(QUrl(source_));
        applyPlaneGeometry();
        if (!paused_) {
            player_->play();
        }
    } else {
        applyPlaneGeometry();
    }
}

const WebOSVideoEventEmitter *WebOSVideoView::emitter() const {
    return static_cast<const WebOSVideoEventEmitter *>(eventEmitter().get());
}

}  // namespace facebook::react::webos
