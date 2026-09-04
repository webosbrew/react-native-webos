#include "ImageLoader.h"

#include "AsciiText.h"
#include "ImageStageCounters.h"

#include "QtEventLoop.h"

#include <glog/logging.h>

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

#include <algorithm>
#include <cstdio>

// QRunnable's destructor, and with it QRunnable's vtable and typeinfo, used to be defined
// here. They are in platform/QtOldSymbols.cpp now, compiled once for the whole binary
// rather than once per ABI half - that file says why.

namespace facebook::react::webos {

namespace {

// 48 MB of decoded pixels - a couple of dozen full-width posters. Past that the least
// recently asked for are dropped.
constexpr qint64 kCacheBudgetBytes = 48ll * 1024 * 1024;

// React Native's iOS image loader caps concurrent network tasks at 4
// (RCTImageLoader.mm, _maxConcurrentLoadingTasks ?: 4) - a single global limit, not
// per-host. Matched here for the same reason it exists there: a poster wall with dozens
// of distinct visible urls would otherwise open dozens of sockets and buffered response
// bodies at once, which is exactly the per-reply memory #74 measured, just spread across
// many keys instead of piled on one. #46's de-dup already collapsed the SAME key; this
// bounds how many DIFFERENT keys can be in flight together.
constexpr int kMaxConcurrentFetches = 4;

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
                // Formatted first, because the four bytes are wanted in hex and two
                // digits wide - which a stream would need four manipulators to say.
                char bytes[16];
                std::snprintf(bytes, sizeof(bytes), "%02x %02x %02x %02x", head[0], head[1],
                              head[2], head[3]);
                LOG(WARNING) << "[image] undecodable, " << int(data_.size())
                             << " bytes beginning " << bytes;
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

void ImageLoader::touchCacheEntry(const QString &key) {
    // A linear scan, not an index kept alongside order_: the budget above is "a couple of
    // dozen full-width posters", not a web cache with thousands of keys, so a scan over
    // it costs less than the QImage copy load()'s hit path already made handing the
    // pixels back. find() then splice() rather than erase+push_back, so a key already at
    // the back - the common case, a poster asked for twice in a row - costs one pointer
    // comparison and nothing else.
    auto it = std::find(order_.begin(), order_.end(), key);
    if (it != order_.end()) {
        order_.splice(order_.end(), order_, it);
    }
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

void ImageLoader::finishFlight(const QString &key, const QImage &image) {
    auto it = inFlight_.find(key);
    std::vector<Waiter> waiters;
    if (it != inFlight_.end()) {
        waiters = std::move(it->second.waiters);
        inFlight_.erase(it);
    }
    if (waiters.empty()) {
        // Every waiter died before this arrived, or (should not happen) there was never
        // an entry. Either way, remember() still runs, so the next request for this key
        // is a cache hit instead of a repeat of the work just done.
        remember(key, image);
        return;
    }
    for (auto &waiter : waiters) {
        QObject::disconnect(waiter.diedConnection);
        if (waiter.requestId.has_value()) {
            // Delivered normally - by far the common case for a prefetch. Nothing left to
            // cancel, so nothing left to name.
            prefetchRequests_.erase(*waiter.requestId);
        }
        deliver(key, image, waiter.recipient, waiter.callback);
    }
}

quint64 ImageLoader::addWaiter(const QString &key, QObject *owner, Callback callback,
                               ProgressCallback progress) {
    Waiter waiter;
    waiter.id = ++nextWaiterId_;
    waiter.recipient = Recipient(owner);
    waiter.callback = std::move(callback);
    waiter.progress = std::move(progress);
    const quint64 id = waiter.id;
    if (owner != nullptr) {
        waiter.diedConnection = QObject::connect(owner, &QObject::destroyed, this,
                                                  [this, key, id]() { onWaiterDied(key, id); });
    }
    inFlight_[key].waiters.push_back(std::move(waiter));
    return id;
}

void ImageLoader::onWaiterDied(const QString &key, quint64 waiterId) {
    auto it = inFlight_.find(key);
    if (it == inFlight_.end()) {
        return;  // already finished and erased; this is a stale echo of that.
    }
    auto &waiters = it->second.waiters;
    auto found = std::find_if(waiters.begin(), waiters.end(),
                              [waiterId](const Waiter &w) { return w.id == waiterId; });
    if (found == waiters.end()) {
        return;  // a newer Flight reused this key's map entry; not this one.
    }
    waiters.erase(found);
    if (!waiters.empty()) {
        return;
    }
    if (it->second.reply != nullptr) {
        // A reply is actually open on the wire - abort it. finished() still fires (Qt
        // completes an aborted reply's lifecycle the same way as any other), and that is
        // what actually erases this entry; this just stops the transfer continuing for
        // nobody.
        countImageStage(imgReqAborted);
        it->second.reply->abort();
        return;
    }
    if (it->second.queued) {
        // Never even sent - remove it from the queue so dispatchNextQueuedFetch() never
        // reaches it, and erase the Flight now rather than waiting for a dispatch that
        // will never come. The best possible cancellation: zero bytes ever moved.
        auto queuedIt = std::find_if(pendingFetches_.begin(), pendingFetches_.end(),
                                     [&key](const PendingFetch &p) { return p.key == key; });
        if (queuedIt != pendingFetches_.end()) {
            pendingFetches_.erase(queuedIt);
            setImageStage(imgReqQueued, static_cast<long long>(pendingFetches_.size()));
        }
        countImageStage(imgReqCancelledQueued);
        inFlight_.erase(it);
        return;
    }
    // Neither - a decode is running (or this was never a network request at all) with
    // nobody left waiting on it. No handle to cancel a running QThreadPool task; left to
    // finish, and finishFlight's empty-waiters path still caches the result.
}

void ImageLoader::trackPrefetch(double requestId, const QString &key, quint64 waiterId) {
    prefetchRequests_[requestId] = {key, waiterId};
    auto it = inFlight_.find(key);
    if (it == inFlight_.end()) {
        // Cannot happen given load() and this call are back-to-back on the main thread
        // with nothing between them that reaches the event loop - the waiter load() just
        // created is always still exactly here. Defensive no-op rather than an assert,
        // since the cost of being wrong about "cannot happen" is a stale map entry, not a
        // crash.
        return;
    }
    auto found = std::find_if(it->second.waiters.begin(), it->second.waiters.end(),
                              [waiterId](const Waiter &w) { return w.id == waiterId; });
    if (found != it->second.waiters.end()) {
        found->requestId = requestId;
    }
}

void ImageLoader::cancelPrefetch(double requestId) {
    auto found = prefetchRequests_.find(requestId);
    if (found == prefetchRequests_.end()) {
        return;
    }
    const QString key = found->second.first;
    const quint64 waiterId = found->second.second;
    prefetchRequests_.erase(found);
    onWaiterDied(key, waiterId);  // same removal path a dead view's owner would take
}

void ImageLoader::decodeInBackground(const QString &key, const QString &uri, QByteArray data) {
    auto *task = new DecodeTask(
            data.isEmpty() ? localPathFor(uri) : QString(), std::move(data),
            [this, key, uri](QImage image) {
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
                        this, new RunnableEvent([this, key, uri, image]() {
                            if (image.isNull()) {
                                LOG(WARNING) << "[image] could not decode "
                                             << qPrintable(uri);
                            }
                            finishFlight(key, image);
                        }));
            });
    // Before start(), for the reason the post above gives: a pool thread can finish the
    // task before start() returns, and imgDecodeDone must not be able to overtake it.
    countImageStage(imgDecodeQueued);
    QThreadPool::globalInstance()->start(task);
}

ImageLoader::LoadHandle ImageLoader::load(const QString &uri, QObject *owner, Callback callback) {
    ImageRequest request;
    request.uri = uri;
    return load(request, owner, std::move(callback));
}

ImageLoader::LoadHandle ImageLoader::load(const ImageRequest &request, QObject *owner,
                                          Callback callback, ProgressCallback progress) {
    const QString &uri = request.uri;
    if (uri.isEmpty()) {
        callback(QImage());
        return LoadHandle{};
    }

    const QString key = request.cacheKey();
    auto cached = cache_.find(key);
    if (cached != cache_.end()) {
        // Synchronous on a hit, deliberately: the pixels are already here, and going
        // through the event loop would make a cached image arrive a frame late.
        callback(cached->second);
        // #46: order_ used to move only on insert, so a logo asked for on every screen
        // was evicted on schedule while a one-off that happened to be newer survived -
        // the opposite of the "least recently asked for are dropped" the budget promises.
        touchCacheEntry(key);
        return LoadHandle{key, 0};
    }

    // #46: a second call for a key already being fetched joins the first instead of
    // starting a fetch of its own - eight <Image> tiles on one url used to make eight
    // requests; now they make one.
    const bool joining = inFlight_.find(key) != inFlight_.end();
    if (joining) {
        countImageStage(imgReqDeduped);
    }
    const quint64 waiterId = addWaiter(key, owner, std::move(callback), std::move(progress));
    if (joining) {
        return LoadHandle{key, waiterId};
    }

    if (uri.startsWith(QLatin1String("data:"))) {
        const int comma = uri.indexOf(QLatin1Char(','));
        if (comma < 0) {
            finishFlight(key, QImage());
            return LoadHandle{key, waiterId};
        }
        decodeInBackground(key, uri, QByteArray::fromBase64(uri.mid(comma + 1).toLatin1()));
        return LoadHandle{key, waiterId};
    }

    if (!isRemote(uri)) {
        decodeInBackground(key, uri, {});
        return LoadHandle{key, waiterId};
    }

    QNetworkRequest networkRequest{QUrl(uri)};
    networkRequest.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    // source.headers. Set as raw headers rather than through the typed setters, because
    // what arrives is whatever JavaScript wrote - Authorization, Cookie, a bearer token,
    // anything - and Qt only knows the handful it has enums for.
    for (const auto &header : request.headers) {
        networkRequest.setRawHeader(header.first.toUtf8(), header.second.toUtf8());
    }
    const QByteArray verb =
            request.method.isEmpty() ? QByteArray("GET") : asciiUpper(request.method.toUtf8());

    if (activeFetches_ < kMaxConcurrentFetches) {
        startFetch(key, uri, networkRequest, verb, request.body);
        return LoadHandle{key, waiterId};
    }

    // Every slot is taken. Queued, not dropped - dispatchNextQueuedFetch() sends this the
    // moment one frees, and onWaiterDied removes it here (and erases the Flight outright)
    // if every waiter is gone before that happens, so a tile that scrolls away while
    // queued never costs a request at all.
    inFlight_[key].queued = true;
    pendingFetches_.push_back({key, uri, networkRequest, verb, request.body});
    setImageStage(imgReqQueued, static_cast<long long>(pendingFetches_.size()));
    return LoadHandle{key, waiterId};
}

void ImageLoader::startFetch(const QString &key, const QString &uri,
                             const QNetworkRequest &networkRequest, const QByteArray &verb,
                             const QByteArray &body) {
    // The QIODevice overload of sendCustomRequest, for every verb including GET: the
    // QByteArray one arrived in Qt 5.8 and is the symbol that kept this port off webOS
    // 4.4.2, and platform/Networking.cpp already carries that scar. The buffer is parented
    // to the reply so it lives exactly as long as the request does.
    auto *bodyBuffer = new QBuffer();
    bodyBuffer->setData(body);
    bodyBuffer->open(QIODevice::ReadOnly);
    QNetworkReply *reply = network_->sendCustomRequest(networkRequest, verb, bodyBuffer);
    bodyBuffer->setParent(reply);
    inFlight_[key].reply = reply;
    inFlight_[key].queued = false;
    ++activeFetches_;
    // One reply in flight from here until its finished lambda below. #46's dedup means
    // this is issued once per KEY rather than once per mount; imgReqDeduped is the mounts
    // that did NOT add to this. imgReqAborted (via onWaiterDied) is cancellation of a
    // reply already sent; imgReqCancelledQueued (also onWaiterDied) is the version that
    // never sent anything at all because it was still waiting for a slot.
    countImageStage(imgReqStarted);

    // Fans out to every current waiter, not just the one that started the fetch - a tile
    // that joined mid-transfer still wants to know how far it has got.
    QObject::connect(reply, &QNetworkReply::downloadProgress, this,
                     [this, key](qint64 loaded, qint64 total) {
                         auto it = inFlight_.find(key);
                         if (it == inFlight_.end()) {
                             return;
                         }
                         for (auto &waiter : it->second.waiters) {
                             if (waiter.recipient.alive() && waiter.progress) {
                                 waiter.progress(loaded, total);
                             }
                         }
                     });

    QObject::connect(reply, &QNetworkReply::finished, this, [this, uri, key, reply]() {
        // The far end of imgReqStarted, on every path out of the reply - error as well as
        // success - because the reply is done with either way and a pair that counted only
        // successes would report an unrecoverable backlog every time a server refused.
        countImageStage(imgReqFinished);
        const QByteArray data = reply->readAll();
        const bool ok = reply->error() == QNetworkReply::NoError;
        if (!ok) {
            LOG(WARNING) << "[image] " << qPrintable(uri) << ": "
                         << qPrintable(reply->errorString());
        }
        reply->deleteLater();

        // The network phase is over either way; clear the reply so a waiter that dies
        // during the decode that follows does not reach for something already gone.
        auto it = inFlight_.find(key);
        if (it != inFlight_.end()) {
            it->second.reply = nullptr;
        }
        --activeFetches_;
        dispatchNextQueuedFetch();

        if (ok) {
            decodeInBackground(key, uri, data);
        } else {
            finishFlight(key, QImage());
        }
    });
}

void ImageLoader::dispatchNextQueuedFetch() {
    while (activeFetches_ < kMaxConcurrentFetches && !pendingFetches_.empty()) {
        PendingFetch next = std::move(pendingFetches_.front());
        pendingFetches_.pop_front();
        setImageStage(imgReqQueued, static_cast<long long>(pendingFetches_.size()));
        // The Flight can only be missing here if onWaiterDied already erased it - which
        // it does whenever it removes a queued Flight's last waiter, always alongside
        // removing this same entry from pendingFetches_. So this should never actually
        // find a missing Flight; the check exists because "should never happen" is not
        // "cannot happen" once two independent bits of state (the deque and the map) both
        // have to agree, and the alternative is a QNetworkRequest sent for a key with
        // nothing waiting on it.
        if (inFlight_.find(next.key) == inFlight_.end()) {
            continue;
        }
        startFetch(next.key, next.uri, next.networkRequest, next.verb, next.body);
    }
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
