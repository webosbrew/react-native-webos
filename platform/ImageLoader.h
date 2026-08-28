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

class QNetworkAccessManager;

namespace facebook::react::webos {

class ImageLoader : public QObject {
public:
    // A null image means the load failed; the reason has already been logged.
    using Callback = std::function<void(const QImage &image)>;

    static ImageLoader &instance();

    // `owner` is watched, not used: if it is gone by the time the pixels arrive, the
    // callback is dropped rather than run against a destroyed view.
    void load(const QString &uri, QObject *owner, Callback callback);

    // Whether the decoded pixels for this uri are in memory right now. Image.queryCache
    // asks this; it used to answer "nothing is cached" unconditionally, which was true of
    // what it knew rather than of what the cache held.
    bool isCached(const QString &uri) const;

protected:
    bool event(QEvent *event) override;

private:
    ImageLoader();
    ~ImageLoader() override;

    void deliver(const QString &uri, const QImage &image, QPointer<QObject> owner,
                 const Callback &callback);
    void decodeInBackground(const QString &uri, QByteArray data, QPointer<QObject> owner,
                            Callback callback);
    void remember(const QString &uri, const QImage &image);

    // Small and bounded: artwork on a television is large, and an unbounded cache on a
    // device with a few hundred megabytes free is a leak with a nicer name.
    std::unordered_map<QString, QImage> cache_;
    std::list<QString> order_;
    qint64 cachedBytes_{0};

    std::unique_ptr<QNetworkAccessManager> network_;
};

}  // namespace facebook::react::webos
