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

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtGui/QImage>

#include <functional>
#include <list>
#include <unordered_map>
#include <utility>
#include <vector>

class QNetworkAccessManager;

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

    // `owner` is watched, not used: if it is gone by the time the pixels arrive, the
    // callback is dropped rather than run against a destroyed view. Pass nullptr when
    // there is no view behind the request - Image.getSize and Image.prefetch answer a JS
    // promise, which nothing can outlive - and the callback always runs. See Recipient.
    void load(const QString &uri, QObject *owner, Callback callback);

    // The full form. `progress` is optional and only ever called for a remote fetch: a
    // local file or a data: uri has no transfer to report on.
    void load(const ImageRequest &request, QObject *owner, Callback callback,
              ProgressCallback progress = {});

    // Whether the decoded pixels for this uri are in memory right now. Image.queryCache
    // asks this; it used to answer "nothing is cached" unconditionally, which was true of
    // what it knew rather than of what the cache held.
    bool isCached(const QString &uri) const;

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

    // `key` is ImageRequest::cacheKey(); `source` is the uri, which is what a decode from
    // disk actually opens. They are the same string for every request that carries nothing
    // but a uri.
    void deliver(const QString &key, const QImage &image, const Recipient &recipient,
                 const Callback &callback);
    void decodeInBackground(const QString &key, const QString &uri, QByteArray data,
                            Recipient recipient, Callback callback);
    void remember(const QString &key, const QImage &image);

    // Small and bounded: artwork on a television is large, and an unbounded cache on a
    // device with a few hundred megabytes free is a leak with a nicer name.
    std::unordered_map<QString, QImage> cache_;
    std::list<QString> order_;
    qint64 cachedBytes_{0};

    std::unique_ptr<QNetworkAccessManager> network_;
};

}  // namespace facebook::react::webos
