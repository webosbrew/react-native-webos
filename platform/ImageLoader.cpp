#include "ImageLoader.h"

#include "QtEventLoop.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QRunnable>
#include <QtCore/QThreadPool>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <cstdio>

// QRunnable's destructor, and with it QRunnable's vtable and typeinfo, defined here on
// purpose.
//
// Before Qt 5.6 this destructor was inline in qrunnable.h, so every user of QRunnable
// emitted the vtable and typeinfo into its own object file and libQt5Core exported neither.
// 5.6 moved it out of line. This port compiles against 5.15 headers, so it IMPORTS two
// symbols - _ZN9QRunnableD2Ev and _ZTI9QRunnable - that no firmware before Qt 5.6 has,
// which is webOS 3.9.2 and below.
//
// Defining it puts them back in the binary, which is exactly what a build against those
// sets' own headers produced. Empty because Qt's is empty. The destructor is the key
// function, which is why defining this one thing is enough to emit the typeinfo too.
//
// Safe where the firmware does export them: an executable's own definition satisfies its
// own references, both are empty, QThreadPool still deletes an auto-delete runnable through
// the subclass vtable, and nothing dynamic_casts a QRunnable across a library boundary.
QRunnable::~QRunnable() = default;

namespace facebook::react::webos {

namespace {

// 48 MB of decoded pixels - a couple of dozen full-width posters. Past that the least
// recently asked for are dropped.
constexpr qint64 kCacheBudgetBytes = 48ll * 1024 * 1024;

// bytesPerLine * height rather than sizeInBytes(), which arrived in Qt 5.10 and is the
// last symbol that kept this port off webOS 5.3.1. The two are the same number: an image's
// storage is its stride times its height.
qint64 sizeOf(const QImage &image) {
    return static_cast<qint64>(image.bytesPerLine()) * image.height();
}

bool isRemote(const QString &uri) {
    return uri.startsWith(QLatin1String("http://")) || uri.startsWith(QLatin1String("https://"));
}

QString localPathFor(const QString &uri) {
    if (uri.startsWith(QLatin1String("file://"))) {
        return QUrl(uri).toLocalFile();
    }
    // Relative to the application directory, which is where an ipk puts the `assets` tree
    // that `react-native bundle --assets-dest` produced.
    return QFileInfo(uri).isRelative()
           ? QDir(QCoreApplication::applicationDirPath()).filePath(uri)
           : uri;
}

// Decoding happens here, on a pool thread. QImage is implicitly shared and its data is not
// tied to any thread, so handing the result back is just a copy of a refcount.
class DecodeTask : public QRunnable {
public:
    DecodeTask(QString source, QByteArray data, std::function<void(QImage)> done)
        : source_(std::move(source)), data_(std::move(data)), done_(std::move(done)) {
        setAutoDelete(true);
    }

    void run() override {
        QImage image;
        if (!data_.isEmpty()) {
            image.loadFromData(data_);
            if (image.isNull() && data_.size() >= 4) {
                // The first four bytes, because a Content-Type is not evidence: the URL
                // that prompted this line answered image/png with an ICO in the body, and
                // "could not decode" alone reads like a bug in the decoder.
                const uchar *head = reinterpret_cast<const uchar *>(data_.constData());
                fprintf(stderr, "[image] undecodable, %d bytes beginning %02x %02x %02x %02x\n",
                        int(data_.size()), head[0], head[1], head[2], head[3]);
            }
        } else {
            image.load(source_);
        }
        done_(image);
    }

private:
    QString source_;
    QByteArray data_;
    std::function<void(QImage)> done_;
};

}  // namespace


ImageLoader::ImageLoader() : network_(std::make_unique<QNetworkAccessManager>()) {}

ImageLoader::~ImageLoader() = default;

ImageLoader &ImageLoader::instance() {
    // Constructed on first use, which is on the main thread - the only thread that mounts.
    static ImageLoader loader;
    return loader;
}

bool ImageLoader::isCached(const QString &uri) const {
    return cache_.find(uri) != cache_.end();
}

void ImageLoader::remember(const QString &uri, const QImage &image) {
    if (image.isNull()) {
        return;
    }
    auto existing = cache_.find(uri);
    if (existing != cache_.end()) {
        return;
    }

    cache_.emplace(uri, image);
    order_.push_back(uri);
    cachedBytes_ += sizeOf(image);

    while (cachedBytes_ > kCacheBudgetBytes && !order_.empty()) {
        const QString oldest = order_.front();
        order_.pop_front();
        auto found = cache_.find(oldest);
        if (found != cache_.end()) {
            cachedBytes_ -= sizeOf(found->second);
            cache_.erase(found);
        }
    }
}

void ImageLoader::deliver(const QString &uri, const QImage &image, QPointer<QObject> owner,
                          const Callback &callback) {
    remember(uri, image);
    if (owner.isNull()) {
        // The view was unmounted while its artwork was being decoded, which on a TV
        // happens constantly: focus moves, a row scrolls away, the item is gone.
        return;
    }
    callback(image);
}

void ImageLoader::decodeInBackground(const QString &uri, QByteArray data, QPointer<QObject> owner,
                                     Callback callback) {
    auto *task = new DecodeTask(
            data.isEmpty() ? localPathFor(uri) : QString(), std::move(data),
            [this, uri, owner, callback](QImage image) {
                // Back to the main thread: everything below this point touches the item
                // tree, and the scene graph is not to be poked from a pool thread.
                QCoreApplication::postEvent(
                        this, new RunnableEvent([this, uri, image, owner, callback]() {
                            if (image.isNull()) {
                                fprintf(stderr, "[image] could not decode %s\n",
                                        qPrintable(uri));
                            }
                            deliver(uri, image, owner, callback);
                        }));
            });
    QThreadPool::globalInstance()->start(task);
}

void ImageLoader::load(const QString &uri, QObject *owner, Callback callback) {
    if (uri.isEmpty()) {
        callback(QImage());
        return;
    }

    auto cached = cache_.find(uri);
    if (cached != cache_.end()) {
        // Synchronous on a hit, deliberately: the pixels are already here, and going
        // through the event loop would make a cached image arrive a frame late.
        callback(cached->second);
        return;
    }

    QPointer<QObject> watched(owner);

    if (uri.startsWith(QLatin1String("data:"))) {
        const int comma = uri.indexOf(QLatin1Char(','));
        if (comma < 0) {
            callback(QImage());
            return;
        }
        decodeInBackground(uri, QByteArray::fromBase64(uri.mid(comma + 1).toLatin1()), watched,
                           std::move(callback));
        return;
    }

    if (!isRemote(uri)) {
        decodeInBackground(uri, {}, watched, std::move(callback));
        return;
    }

    QNetworkRequest request{QUrl(uri)};
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    QNetworkReply *reply = network_->get(request);
    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, uri, reply, watched, callback]() {
                         const QByteArray data = reply->readAll();
                         if (reply->error() != QNetworkReply::NoError) {
                             fprintf(stderr, "[image] %s: %s\n", qPrintable(uri),
                                     qPrintable(reply->errorString()));
                             deliver(uri, QImage(), watched, callback);
                         } else {
                             decodeInBackground(uri, data, watched, callback);
                         }
                         reply->deleteLater();
                     });
}

bool ImageLoader::event(QEvent *event) {
    if (event->type() == RunnableEvent::type()) {
        static_cast<RunnableEvent *>(event)->run();
        return true;
    }
    return QObject::event(event);
}

}  // namespace facebook::react::webos
