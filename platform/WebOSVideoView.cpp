#include "WebOSVideoView.h"

#include <QtMultimedia/QMediaPlayer>
#include <QtCore/QTimer>
#include <QtMultimedia/QMediaMetaData>
#include <QtMultimedia/QMediaService>
#include <QtMultimedia/QVideoWindowControl>
#include <QtQuick/QQuickWindow>

#include <glog/logging.h>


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
}

bool WebOSVideoView::ensurePlayer() {
    if (player_ != nullptr) {
        // The PLAYER, not the plane. Everything except the picture works without a window
        // control - see below - and tying readiness to the control meant a desktop got no
        // player at all.
        return true;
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
    // documented route, and on a television it doubles as the test for whether this set has
    // the webOS backend at all.
    //
    // The HOST BUILD DOES NOT ASK, and that is the whole of this block. Qt's own gstreamer
    // mediaservice implements QVideoWindowControl as well - QGstreamerVideoWindow - and the
    // interface is the only thing the two have in common. On webOS the control drives a
    // hardware plane: a layer of its own, which setDisplayRect positions and which the
    // compositor shows through the app's surface. On a desktop setWinId hands the sink THIS
    // APP'S TOP-LEVEL WINDOW and the picture is painted into it, over everything the scene
    // graph drew; setDisplayRect is then advisory, reaching the sink as
    // GstVideoOverlay::set_render_rectangle, which xvimagesink implements and ximagesink
    // does not - and ximagesink is the fallback on any X server with no Xv port, which is
    // every Xwayland, WSLg included ("No Xv Port available" from
    // `gst-launch-1.0 videotestsrc ! xvimagesink`). Measured here: applyPlaneGeometry asked
    // for 82,126 1116x626, the control accepted it and read the same rectangle back, and the
    // picture still covered all 1920x1080 of the window. That is the "video is running in
    // fullscreen" report, and it dates from installing qt5multimedia5-plugins rather than
    // from any change in this file - before that there was no backend to offer the control.
    //
    // So the desktop keeps the contract this target was given: every event and every
    // command, and no picture. Positioning it is the one thing that cannot be had here, so
    // the choice is between no picture and one over the whole UI - and a video covering the
    // app with nothing to say why is the worse of the two. RN_WEBOS_HOST_VIDEO_WINDOW=1 asks
    // for it anyway, fullscreen and all, for someone who would rather see frames than layout.
    bool takeWindowControl = true;
#if RN_WEBOS_HOST_BUILD
    takeWindowControl = qEnvironmentVariableIsSet("RN_WEBOS_HOST_VIDEO_WINDOW");
#endif
    if (takeWindowControl) {
        if (QMediaService *service = player_->service()) {
            windowControl_ = qobject_cast<QVideoWindowControl *>(
                    service->requestControl(QVideoWindowControl_iid));
        }
    }
    // No control is not fatal, and treating it as fatal cost this port the ability to work
    // on <Video> anywhere but a television.
    //
    // The plane is how a picture reaches the screen, and only that. Duration, position,
    // buffering, end-of-media, errors and seeking are all QMediaPlayer's, and QMediaPlayer
    // works against any backend Qt has - so a desktop gets every event and every command,
    // and no picture. That is exactly the half an app's own logic is written against, and it
    // is testable off-set.
    if (windowControl_ == nullptr) {
#if RN_WEBOS_HOST_BUILD
        LOG(WARNING) << "[video] host build: playback, events and commands work, the "
                        "picture does not.\n"
                        "        Qt's gstreamer backend does offer a QVideoWindowControl "
                        "here, but it paints into\n"
                        "        this app's own window and cannot position the picture "
                        "without an Xv port, so\n"
                        "        taking it covers the whole UI. "
                        "RN_WEBOS_HOST_VIDEO_WINDOW=1 takes it anyway.";
#else
        // On a TELEVISION this means something is genuinely wrong: the webOS backend is the
        // only thing that provides this interface, and without it there is no picture on the
        // one device that has to show one.
        LOG(ERROR) << "[video] no QVideoWindowControl: playback and events will work, "
                      "the picture will not.\n"
                      "        On a television it means the umedia mediaservice plugin is "
                      "missing.";
#endif
    } else {
        // Which window the plane belongs to. The backend exports an element *from* a
        // QWindow - its log says "Window is not created yet!" when it cannot find one - and
        // this is how it is told which. Without it the plane is created against nothing and
        // the picture never appears, while playback runs and reports position quite happily.
        windowControl_->setWinId(window()->winId());
    }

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
                    // Which of these a backend emits is its own business: Qt's
                    // gstreamer service goes LoadingMedia -> BufferedMedia and never passes
                    // through LoadedMedia, so an onLoad hung on that alone never fired at
                    // all. Either one means the media is known; reportLoad decides whether
                    // it is known WELL ENOUGH yet.
                    case QMediaPlayer::BufferedMedia:
                        events->onBuffer(false);
                        reportLoad(false);
                        break;
                    case QMediaPlayer::LoadedMedia:
                        reportLoad(false);
                        break;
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

    // The size arriving LATE is the whole of the naturalSize bug on webOS 3.4.0: the plane
    // has no size at the moment the media reports itself loaded, and reading it then gives
    // -1 x -1. This is the plane saying it now knows - which is both when onLoad can carry a
    // real number and when the geometry has to be applied again, since applyPlaneGeometry
    // consumes the same size.
    if (windowControl_ != nullptr) {
        QObject::connect(windowControl_, &QVideoWindowControl::nativeSizeChanged, this,
                         [this]() {
                             applyPlaneGeometry();
                             reportLoad(false);
                         });
    }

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
                LOG(ERROR) << "[video] " << qPrintable(player_->errorString());
                if (const auto *events = emitter()) {
                    events->onError(player_->errorString().toStdString());
                }
            });

    return true;
}

bool WebOSVideoView::handleCommand(const std::string &name, const folly::dynamic &args) {
    // ensurePlayer rather than a null check: a command can arrive before the first prop
    // update has built the player, and refusing it then would make seek() depend on how
    // quickly the app called it.
    if (name != "seek" && name != "pause" && name != "resume") {
        return WebOSView::handleCommand(name, args);
    }
    if (!ensurePlayer()) {
        // Not handled, so MountingManager says so on stderr. An app whose seek silently did
        // nothing because the view was not ready yet is a worse outcome than a line in the
        // log saying which command went nowhere.
        return false;
    }
    if (name == "pause") {
        player_->pause();
        return true;
    }
    if (name == "resume") {
        player_->play();
        return true;
    }
    // seek(seconds). isNumber, not isInt: these arrive as JavaScript numbers, which folly
    // holds as doubles - and a seek is fractional far more often than a tag ever is.
    if (args.isArray() && !args.empty() && args[0].isNumber()) {
        player_->setPosition(static_cast<qint64>(args[0].asDouble() * 1000.0));
    }
    return true;
}

QSize WebOSVideoView::decodedSize() const {
    // nativeSize() is the plane's own answer and the better one when it is there. It is not
    // always: on webOS 3.4.0 (Qt 5.4.1) it is -1 x -1 for a while after the media loads,
    // because that decoder has not published a size yet. There is no plane at all on a
    // desktop, so it is -1 x -1 there too.
    //
    // metaData(Resolution) is the player's answer, from the demuxer rather than the
    // renderer, so it is available earlier and without a plane. Measured on the host:
    // nativeSize -1 x -1 while metaData said 1920x1080 for the same stream at the same
    // moment.
    if (windowControl_ != nullptr) {
        const QSize fromPlane = windowControl_->nativeSize();
        if (fromPlane.isValid()) {
            return fromPlane;
        }
    }
    const QSize fromMetaData = player_->metaData(QMediaMetaData::Resolution).toSize();
    return fromMetaData.isValid() ? fromMetaData : QSize(-1, -1);
}

void WebOSVideoView::reportLoad(bool force) {
    if (loadReported_) {
        return;
    }
    const QSize size = decodedSize();
    if (!size.isValid() && !force) {
        // Nothing worth reporting yet. Wait for the size - nativeSizeChanged calls back here
        // - but not for ever: an app whose onLoad never arrives is worse off than one told
        // -1 x -1, because it cannot even decide to carry on without the number. One second
        // is far longer than any backend has taken to publish a size and short enough that
        // nobody is left waiting on a stream that will never have one.
        if (!loadDeadlineArmed_) {
            loadDeadlineArmed_ = true;
            // A QTimer object rather than QTimer::singleShot(int, QObject*, Functor). That
            // overload compiles to QTimer::singleShotImpl, which the televisions this
            // targets do not export - the cross build linked it lazily and
            // rn-example-verify refused it. Connecting a lambda to a timer's own signal
            // goes through QObject::connectImpl, which every webOS Qt has.
            auto *deadline = new QTimer(this);
            deadline->setSingleShot(true);
            // Deleted by the shot it exists for. Single-shot means it fires once and then
            // sits there, parented to this view, doing nothing until the view goes - one
            // dead QObject and its timer machinery per <Video>. deleteLater rather than
            // delete because this runs from inside the timer's own signal emission, and an
            // object that frees itself mid-emit takes QObject's sender bookkeeping with it.
            QObject::connect(deadline, &QTimer::timeout, this, [this, deadline]() {
                deadline->deleteLater();
                reportLoad(true);
            });
            deadline->start(1000);
        }
        return;
    }
    const auto *events = emitter();
    if (events == nullptr) {
        return;
    }
    loadReported_ = true;
    applyPlaneGeometry();
    events->onLoad(double(player_->duration()) / 1000.0, size.width(), size.height());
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
    // Not optional. The backend does not act on a new rectangle until it is asked to, so
    // without this the plane keeps whatever geometry it had - which at first is none, and
    // the picture never appears at all while playback runs and reports position quite
    // happily.
    windowControl_->repaint();
    // contain letterboxes, cover fills and crops - the same two words <Image> uses, and two
    // modes Qt already has names for.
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
            LOG(INFO) << "[video] playing " << qPrintable(source_);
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
        LOG(INFO) << "[video] playing " << qPrintable(source_);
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
