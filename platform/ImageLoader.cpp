#include "ImageLoader.h"

#include "AsciiText.h"
#include "ImageStageCounters.h"

#include "QtEventLoop.h"

#include <QtCore/QBuffer>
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

// QRunnable's destructor, and with it QRunnable's vtable and typeinfo, used to be defined
// here. They are in platform/QtOldSymbols.cpp now, compiled once for the whole binary
// rather than once per ABI half - that file says why.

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
        // AFTER done_, not before: done_ is what posts the delivery event, so the task is
        // only finished once it has returned. imgEventPosted therefore leads imgDecodeDone
        // by at most one per task, which is noise against a deficit that is a finding.
        //
        // imgDecodeQueued minus this is DecodeTasks queued on or running in the pool, each
        // holding its whole compressed payload - a growing difference is decode backlog.
        countImageStage(imgDecodeDone);
    }

private:
    QString source_;
    QByteArray data_;
    std::function<void(QImage)> done_;
};

}  // namespace

QString ImageRequest::cacheKey() const {
    if (headers.empty() && method.isEmpty() && body.isEmpty()) {
        // The overwhelmingly common case, and deliberately identical to the uri: the cache
        // was keyed by uri before ImageRequest existed, Image.queryCache(uri) asks by uri,
        // and a key with decoration in it would answer "no" about images it holds.
        return uri;
    }
    QString key = uri;
    key += QLatin1Char('\n');
    key += method.isEmpty() ? QStringLiteral("GET") : method;
    for (const auto &header : headers) {
        key += QLatin1Char('\n');
        key += header.first;
        key += QLatin1Char(':');
        key += header.second;
    }
    if (!body.isEmpty()) {
        // The body itself rather than a hash: an image request with a body is rare enough
        // that the extra bytes are cheaper than a hash function nobody else needs.
        key += QLatin1Char('\n');
        key += QString::fromUtf8(body);
    }
    return key;
}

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

void ImageLoader::remember(const QString &key, const QImage &image) {
    if (image.isNull()) {
        return;
    }
    auto existing = cache_.find(key);
    if (existing != cache_.end()) {
        return;
    }

    cache_.emplace(key, image);
    order_.push_back(key);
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

    // After the eviction, so the pair published is what the cache holds now rather than
    // what it held for the instant it was over budget. This is the only place either
    // changes. A gauge and not a counter: imgCacheBytes should climb to the budget above
    // and then sit there, and it is the ONE number here that is expected to be large.
    setImageStage(imgCacheEntries, static_cast<long long>(cache_.size()));
    setImageStage(imgCacheBytes, cachedBytes_);
}

void ImageLoader::deliver(const QString &key, const QImage &image, const Recipient &recipient,
                          const Callback &callback) {
    // Before the guard, and deliberately: the pixels are worth keeping whether or not
    // anyone is still listening for them. It is what makes prefetch mean anything, and what
    // makes the second request for a row that scrolled back into view a function call.
    remember(key, image);
    if (!recipient.alive()) {
        // The view was unmounted while its artwork was being decoded, which on a TV
        // happens constantly: focus moves, a row scrolls away, the item is gone.
        //
        // Only a view. A request with no owner at all - a module answering a JS promise -
        // is always delivered; Recipient in the header says why a null QPointer alone
        // cannot tell the two apart.
        return;
    }
    callback(image);
}

void ImageLoader::decodeInBackground(const QString &key, const QString &uri, QByteArray data,
                                     Recipient recipient, Callback callback) {
    auto *task = new DecodeTask(
            data.isEmpty() ? localPathFor(uri) : QString(), std::move(data),
            [this, key, uri, recipient, callback](QImage image) {
                // Back to the main thread: everything below this point touches the item
                // tree, and the scene graph is not to be poked from a pool thread.
                //
                // Counted BEFORE the post, because the main thread may run the event before
                // postEvent returns and imgEventRun must never be able to overtake
                // imgEventPosted - a negative difference would read as a delivery running
                // twice. The difference is events queued and not yet run, and each one pins
                // a DECODED image: this is the pair that costs megabytes when it grows.
                countImageStage(imgEventPosted);
                QCoreApplication::postEvent(
                        this, new RunnableEvent([this, key, uri, image, recipient, callback]() {
                            if (image.isNull()) {
                                fprintf(stderr, "[image] could not decode %s\n",
                                        qPrintable(uri));
                            }
                            deliver(key, image, recipient, callback);
                        }));
            });
    // Before start(), for the reason the post above gives: a pool thread can finish the
    // task before start() returns, and imgDecodeDone must not be able to overtake it.
    countImageStage(imgDecodeQueued);
    QThreadPool::globalInstance()->start(task);
}

void ImageLoader::load(const QString &uri, QObject *owner, Callback callback) {
    ImageRequest request;
    request.uri = uri;
    load(request, owner, std::move(callback));
}

void ImageLoader::load(const ImageRequest &request, QObject *owner, Callback callback,
                       ProgressCallback progress) {
    const QString &uri = request.uri;
    if (uri.isEmpty()) {
        callback(QImage());
        return;
    }

    const QString key = request.cacheKey();
    auto cached = cache_.find(key);
    if (cached != cache_.end()) {
        // Synchronous on a hit, deliberately: the pixels are already here, and going
        // through the event loop would make a cached image arrive a frame late.
        callback(cached->second);
        return;
    }

    // Built here, while `owner` still says whether one was passed. Everything downstream
    // sees only this, because by the time the pixels arrive a raw QPointer can no longer
    // answer the question that matters.
    const Recipient recipient(owner);

    if (uri.startsWith(QLatin1String("data:"))) {
        const int comma = uri.indexOf(QLatin1Char(','));
        if (comma < 0) {
            callback(QImage());
            return;
        }
        decodeInBackground(key, uri, QByteArray::fromBase64(uri.mid(comma + 1).toLatin1()),
                           recipient, std::move(callback));
        return;
    }

    if (!isRemote(uri)) {
        decodeInBackground(key, uri, {}, recipient, std::move(callback));
        return;
    }

    QNetworkRequest networkRequest{QUrl(uri)};
    networkRequest.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    // source.headers. Set as raw headers rather than through the typed setters, because
    // what arrives is whatever JavaScript wrote - Authorization, Cookie, a bearer token,
    // anything - and Qt only knows the handful it has enums for.
    for (const auto &header : request.headers) {
        networkRequest.setRawHeader(header.first.toUtf8(), header.second.toUtf8());
    }

    // The QIODevice overload of sendCustomRequest, for every verb including GET: the
    // QByteArray one arrived in Qt 5.8 and is the symbol that kept this port off webOS
    // 4.4.2, and platform/Networking.cpp already carries that scar. The buffer is parented
    // to the reply so it lives exactly as long as the request does.
    auto *body = new QBuffer();
    body->setData(request.body);
    body->open(QIODevice::ReadOnly);
    const QByteArray verb =
            request.method.isEmpty() ? QByteArray("GET") : asciiUpper(request.method.toUtf8());
    QNetworkReply *reply = network_->sendCustomRequest(networkRequest, verb, body);
    body->setParent(reply);
    // One reply in flight from here until its finished lambda below. Nothing de-duplicates
    // and nothing aborts on unmount, so this is issued at MOUNT rate while the far end
    // moves at the server's rate; the difference between the two counters is how many
    // replies (and their buffered bodies) that has left outstanding.
    countImageStage(imgReqStarted);

    if (progress) {
        // onProgress. Emitted from the reply's own thread, which is this one, so there is
        // nothing to hop - but the view may still be unmounted mid-transfer, hence the
        // same Recipient guard the delivery uses.
        QObject::connect(reply, &QNetworkReply::downloadProgress, this,
                         [recipient, progress](qint64 loaded, qint64 total) {
                             if (!recipient.alive()) {
                                 return;
                             }
                             progress(loaded, total);
                         });
    }

    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, uri, key, reply, recipient, callback]() {
                         // The far end of imgReqStarted, on every path out of the reply -
                         // error as well as success - because the reply is done with either
                         // way and a pair that counted only successes would report an
                         // unrecoverable backlog every time a server refused.
                         countImageStage(imgReqFinished);
                         const QByteArray data = reply->readAll();
                         if (reply->error() != QNetworkReply::NoError) {
                             fprintf(stderr, "[image] %s: %s\n", qPrintable(uri),
                                     qPrintable(reply->errorString()));
                             deliver(key, QImage(), recipient, callback);
                         } else {
                             decodeInBackground(key, uri, data, recipient, callback);
                         }
                         reply->deleteLater();
                     });
}

bool ImageLoader::event(QEvent *event) {
    if (event->type() == RunnableEvent::type()) {
        // The far end of imgEventPosted: this object is posted to from decodeInBackground
        // and from nowhere else, so the two count the same events.
        countImageStage(imgEventRun);
        static_cast<RunnableEvent *>(event)->run();
        return true;
    }
    return QObject::event(event);
}

}  // namespace facebook::react::webos
