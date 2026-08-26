#include "WebOSVideoView.h"

#include <QtMultimedia/QMediaPlayer>
#include <QtMultimedia/QMediaService>
#include <QtMultimedia/QVideoWindowControl>
#include <QtQuick/QQuickWindow>

#include <dlfcn.h>

#include <cstring>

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
    // punchThrough_ is a child item; Qt deletes it with this one.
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
    ensureVideoOutput();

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
    if (punchThrough_ != nullptr) {
        return true;
    }

    // LG's own item, borrowed rather than reimplemented.
    //
    // webosbrew/sample-media-qmlvideo says what a QtQuick app on a television actually has
    // to do, and it is one line of QML: a `PunchThrough` from Eos.Items, sitting behind the
    // video, "the key to display video". The class behind it is an ordinary QQuickItem with
    // an updatePaintNode - it writes a hole into the app's own surface, the way a SurfaceView
    // does on Android - so a renderer that already mounts QQuickItems can simply have one.
    //
    // dlopen rather than a link stub, because this is a QML plugin: it is not on any
    // library search path, an app is not meant to link it, and a television without it
    // should lose video rather than fail to start.
    static void *items = dlopen("/usr/lib/qt5/qml/Eos/Items/libItems.so", RTLD_LAZY);
    if (items == nullptr) {
        fprintf(stderr, "[video] no Eos.Items: %s\n", dlerror());
        return false;
    }
    using PunchThroughCtor = void (*)(void *, QQuickItem *);
    static auto construct = reinterpret_cast<PunchThroughCtor>(
            dlsym(items, "_ZN12PunchThroughC1EP10QQuickItem"));
    if (construct == nullptr) {
        fprintf(stderr, "[video] Eos.Items has no PunchThrough\n");
        return false;
    }

    // Over-allocated on purpose. The class has no public definition, so its size is not
    // knowable here; it is a QQuickItem with a handful of members, and a kilobyte is far
    // more than any of that. The object is never copied and never freed - it lives as long
    // as this view, which is what makes the trade safe rather than merely convenient.
    void *memory = ::operator new(1024);
    std::memset(memory, 0, 1024);
    construct(memory, this);
    punchThrough_ = static_cast<QQuickItem *>(memory);
    // Behind the app's own pixels, as the sample places it: z of -1, filling this view.
    punchThrough_->setZ(-1);
    fprintf(stderr, "[video] punch-through item created\n");
    return true;
}

bool WebOSVideoView::ensureVideoOutput() {
    if (videoOutput_ != nullptr) {
        return true;
    }
    // The other half of the sample: `VideoOutput { source: mediaplayer }`. It is
    // QDeclarativeVideoOutput, a QQuickItem like any other, and giving it the player is what
    // connects the picture - the window control reports a native size of -1x-1 without it,
    // which is a control holding geometry for a stream nobody attached.
    static void *quick = dlopen("libQt5MultimediaQuick.so.5", RTLD_LAZY);
    if (quick == nullptr) {
        fprintf(stderr, "[video] no QtMultimediaQuick: %s\n", dlerror());
        return false;
    }
    using OutputCtor = void (*)(void *, QQuickItem *);
    using SetSource = void (*)(void *, QObject *);
    auto construct = reinterpret_cast<OutputCtor>(
            dlsym(quick, "_ZN23QDeclarativeVideoOutputC1EP10QQuickItem"));
    auto setSource = reinterpret_cast<SetSource>(
            dlsym(quick, "_ZN23QDeclarativeVideoOutput9setSourceEP7QObject"));
    if (construct == nullptr || setSource == nullptr) {
        fprintf(stderr, "[video] QDeclarativeVideoOutput not where expected\n");
        return false;
    }

    // Over-allocated for the same reason as PunchThrough, and never copied.
    void *memory = ::operator new(2048);
    std::memset(memory, 0, 2048);
    construct(memory, this);
    videoOutput_ = static_cast<QQuickItem *>(memory);
    setSource(memory, player_);
    fprintf(stderr, "[video] video output attached\n");
    return true;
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
    // The hole follows the picture, in this item's own coordinates because it is a child.
    if (punchThrough_ != nullptr) {
        punchThrough_->setPosition(QPointF(0, 0));
        punchThrough_->setSize(QSizeF(width(), height()));
    }
    if (videoOutput_ != nullptr) {
        videoOutput_->setPosition(QPointF(0, 0));
        videoOutput_->setSize(QSizeF(width(), height()));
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
