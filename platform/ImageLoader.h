/*
 * Getting pixels, without stalling the frame.
 *
 * Decoding a JPEG is tens of milliseconds; a television draws a frame in sixteen. Doing it
 * on the thread that draws - which is what the first version of <Image> did, straight
 * inside applyProps - means a visible stall every time a row of artwork scrolls into view,
 * and that is the whole difference between a TV interface that feels native and one that
 * does not.
 *
 * So: decode on a worker, deliver on the main thread, and remember what has been decoded.
 * A grid of posters asks for the same artwork repeatedly as focus moves through it, and a
 * cache turns the second request into a function call.
 *
 * Remote images are fetched here too, rather than through the Networking module: that one
 * belongs to JavaScript's XMLHttpRequest and reports progress into the JS event system,
 * which an <Image> has no use for.
 */
#pragma once

#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtNetwork/QNetworkRequest>

#include <deque>
#include <functional>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

class QNetworkAccessManager;
class QNetworkReply;

namespace facebook::react::webos {

// Everything an <Image> source says about HOW to fetch, not just what.
//
// React Native's ImageSource has carried headers, method and body since Fabric landed
// (ReactCommon/react/renderer/imagemanager/primitives.h:26-34, parsed in
// components/image/conversions.h:77-91), and this loader used to take a bare QString - so
// an image behind an Authorization header could not be loaded at all, and nothing said so.
struct ImageRequest {
    QString uri;
    // Name/value pairs in the order JavaScript listed them, because a header may legally
    // repeat and a map would silently keep one.
    std::vector<std::pair<QString, QString>> headers;
    // Empty means GET. Sent through sendCustomRequest either way - see ImageLoader.cpp.
    QString method;
    QByteArray body;

    // What the decode cache is keyed by. The uri alone when there is nothing else to say,
    // so the common case keys exactly as it did before this struct existed and
    // Image.queryCache(uri) still finds what <Image source={{uri}}> put there. Two requests
    // for the same url with different credentials are different images, hence the rest.
    QString cacheKey() const;
};

class ImageLoader : public QObject {
public:
    // A null image means the load failed; the reason has already been logged.
    using Callback = std::function<void(const QImage &image)>;
    // Bytes so far and bytes expected, straight from QNetworkReply. `total` is -1 while the
    // server has not said, which is what onProgress reports as an unknown length.
    using ProgressCallback = std::function<void(qint64 loaded, qint64 total)>;

    static ImageLoader &instance();

    // What load() actually did, for a caller that needs to name its own request later -
    // only Image.prefetch does (see trackPrefetch/cancelPrefetch below); every other
    // caller (a mounted <Image>, Image.getSize) ignores this.
    struct LoadHandle {
        QString key;
        // 0 means the callback already ran synchronously - a cache hit - and there is no
        // waiter to identify because none was created. nextWaiterId_ is pre-incremented
        // before being assigned (see addWaiter), so a real waiter id is never 0.
        quint64 waiterId{0};
    };

    // `owner` is watched, not used: if it is gone by the time the pixels arrive, the
    // callback is dropped rather than run against a destroyed view. Pass nullptr when
    // there is no view behind the request - Image.getSize and Image.prefetch answer a JS
    // promise, which nothing can outlive - and the callback always runs. See Recipient.
    // The returned LoadHandle names the waiter that was created, if any - see
    // trackPrefetch below for the one caller that needs it.
    LoadHandle load(const QString &uri, QObject *owner, Callback callback);

    // The full form. `progress` is optional and only ever called for a remote fetch: a
    // local file or a data: uri has no transfer to report on.
    LoadHandle load(const ImageRequest &request, QObject *owner, Callback callback,
                    ProgressCallback progress = {});

    // Whether the decoded pixels for this uri are in memory right now. Image.queryCache
    // asks this; it used to answer "nothing is cached" unconditionally, which was true of
    // what it knew rather than of what the cache held.
    bool isCached(const QString &uri) const;

    // Image.prefetch, effectively - registers `requestId` (JS's own counter) against the
    // waiter load() just created (see LoadHandle), so a later cancelPrefetch(requestId)
    // can find and remove exactly it. Call once, immediately after a load() whose
    // LoadHandle.waiterId is nonzero - nothing between the two calls may reach the event
    // loop, so the waiter this names is always still exactly where load() left it.
    void trackPrefetch(double requestId, const QString &key, quint64 waiterId);

    // Image.abortPrefetch / the ImageLoaderModule::abortRequest TurboModule method.
    // Removes the waiter registered under `requestId`, if one still is - via the same
    // path a dead view's owner would take (onWaiterDied): a reply already on the wire is
    // aborted, a fetch still waiting for a concurrency slot is pulled from the queue and
    // never sent, a decode already running is left alone. A requestId nobody registered,
    // or one whose prefetch has already delivered, is a silent no-op - Image.abortPrefetch
    // has never had a way to report "there was nothing to abort" and does not gain one
    // here.
    void cancelPrefetch(double requestId);

protected:
    bool event(QEvent *event) override;

private:
    ImageLoader();
    ~ImageLoader() override;

    // Who, if anyone, a delivery is for.
    //
    // A null QPointer says two entirely different things, and only one of them means the
    // callback should be dropped. "An owner was given and has since been destroyed" is a
    // view that unmounted mid-decode, and running its callback would touch a dead item.
    // "No owner was ever given" is a module call - getSize, getSizeWithHeaders, prefetch -
    // whose callback settles a JavaScript promise that has nothing to be tied to. The
    // QPointer is null in both cases and cannot tell them apart, so whether there was an
    // owner at all is recorded here, at the moment load() was called, rather than
    // re-derived later from a pointer that has already lost the distinction.
    //
    // Getting this wrong is not a crash but a hang: every module-originated request that
    // missed the cache had its callback dropped, and the promise behind it was never
    // resolved and never rejected. Measured at 7,225 calls and 7,225 still pending.
    class Recipient {
    public:
        explicit Recipient(QObject *owner) : watched_(owner), guarded_(owner != nullptr) {}

        // False only for an owner that was supplied and has since died.
        bool alive() const { return !guarded_ || !watched_.isNull(); }

    private:
        QPointer<QObject> watched_;
        bool guarded_;
    };

    // One request in flight (or one decode in flight after its fetch completed - see
    // Flight below) and everyone waiting on it. #46: eight <Image> tiles on one url used
    // to make eight fetches; now the second through eighth find this and join it.
    struct Waiter {
        quint64 id{0};
        // {nullptr} rather than left without an initializer: Recipient's only constructor
        // is the explicit single-argument one (by design - see Recipient above), so a
        // bare `Waiter waiter;` in addWaiter needs this to default-construct at all. It is
        // overwritten immediately after with the real owner, so the transient value here
        // is never observed.
        Recipient recipient{nullptr};
        Callback callback;
        ProgressCallback progress;
        // Fires when `recipient`'s owner is destroyed - QPointer alone is passive and
        // would not be re-checked until delivery, which is too late to abort a network
        // fetch nobody wants any more. Invalid (default-constructed) when there was no
        // owner to watch.
        QMetaObject::Connection diedConnection;
        // Set only for a waiter created by Image.prefetch - the id JS will later pass to
        // Image.abortPrefetch. Every other waiter (a mounted <Image>, Image.getSize) has
        // none; there is nothing for JS to cancel by id because there is no id to give it.
        std::optional<double> requestId;
    };

    // Everyone waiting on one key, plus the reply to abort if the last of them stops
    // waiting. `reply` is only ever non-null during the network phase; it is cleared once
    // the transfer finishes (successfully or not) so a waiter dying mid-decode does not
    // reach for a reply that has already called deleteLater().
    struct Flight {
        std::vector<Waiter> waiters;
        QNetworkReply *reply = nullptr;
        // True only while this key's network fetch is sitting in the pending queue,
        // waiting for a concurrency slot - never true for a local/data: decode (those
        // never touch the queue) and never true once the request is actually sent. A
        // Flight that is still queued when its last waiter dies is removed from the
        // queue and erased outright (see onWaiterDied) - nothing was ever sent, so there
        // is nothing to abort.
        bool queued = false;
    };

    // Everything startFetch needs to actually call sendCustomRequest, kept around for a
    // request that arrived while every concurrency slot was taken. `verb` and `body` are
    // QByteArray rather than reused from the original ImageRequest because the caller's
    // ImageRequest does not outlive load() - this has to be self-contained.
    struct PendingFetch {
        QString key;
        QString uri;
        QNetworkRequest networkRequest;
        QByteArray verb;
        QByteArray body;
    };

    // `key` is ImageRequest::cacheKey(); `source` is the uri, which is what a decode from
    // disk actually opens. They are the same string for every request that carries nothing
    // but a uri.
    void deliver(const QString &key, const QImage &image, const Recipient &recipient,
                 const Callback &callback);
    void finishFlight(const QString &key, const QImage &image);
    void decodeInBackground(const QString &key, const QString &uri, QByteArray data);
    void remember(const QString &key, const QImage &image);
    // Moves `key` to the back of order_ - the "most recently asked for" end - on a cache
    // HIT. remember() already puts a freshly decoded key there on insert; this is the
    // other half, without which a hit never ages and eviction is FIFO despite
    // kCacheBudgetBytes's comment (ImageLoader.cpp) promising "the least recently asked
    // for are dropped".
    void touchCacheEntry(const QString &key);

    // Adds one waiter to inFlight_[key], watching `owner` if there is one. Returns the
    // waiter's id (needed by callers that must distinguish "just created the Flight" from
    // "joined an existing one" only by having checked inFlight_.find() themselves first -
    // this call always inserts).
    quint64 addWaiter(const QString &key, QObject *owner, Callback callback,
                      ProgressCallback progress);

    // `owner` for the waiter identified by (key, waiterId) has been destroyed. Removes it;
    // if that was the last waiter on a request still on the network, aborts the reply -
    // nobody is left to receive it, so nothing is served that every view already unmounted
    // for. A waiter dying mid-decode cannot be recalled the same way (there is no handle
    // to a running QThreadPool task, and cancelling QRunnables mid-flight is not something
    // Qt offers), so the decode is left to finish; remember() still caches the result via
    // finishFlight's empty-waiters path, so the next request for the same key is a hit.
    void onWaiterDied(const QString &key, quint64 waiterId);

    // Actually sends the request and wires up its reply - the one thing load() and
    // dispatchNextQueuedFetch() both need to do, so it exists once. Assumes a slot is
    // available; callers are responsible for the concurrency check.
    void startFetch(const QString &key, const QString &uri,
                    const QNetworkRequest &networkRequest, const QByteArray &verb,
                    const QByteArray &body);

    // Called whenever activeFetches_ drops - a reply just finished, one way or another.
    // Starts as many queued fetches as there are free slots (ordinarily one, since one
    // slot just freed, but the loop is harmless if more than one ever has).
    void dispatchNextQueuedFetch();

    // Small and bounded: artwork on a television is large, and an unbounded cache on a
    // device with a few hundred megabytes free is a leak with a nicer name.
    std::unordered_map<QString, QImage> cache_;
    std::list<QString> order_;
    qint64 cachedBytes_{0};

    std::unordered_map<QString, Flight> inFlight_;
    quint64 nextWaiterId_{0};
    std::unordered_map<double, std::pair<QString, quint64>> prefetchRequests_;

    std::deque<PendingFetch> pendingFetches_;
    // Plain int, not atomic: touched only from load(), startFetch(), and the finished
    // lambda, all of which run on the main thread - same footing as cache_ and inFlight_.
    int activeFetches_{0};

    std::unique_ptr<QNetworkAccessManager> network_;
};

}  // namespace facebook::react::webos
