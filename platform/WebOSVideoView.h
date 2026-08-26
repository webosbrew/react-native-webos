/*
 * A mounted <Video>, and the hardware plane behind it.
 *
 * This item draws nothing, and that is the design rather than an omission. Video on a
 * webOS television is decoded straight into a plane the compositor composites *behind* the
 * app's surface - the pixels never pass through Qt's scene graph, which is what makes 4K
 * playback cost the app nothing. What the item contributes is two things:
 *
 *   where     an exported window, positioned to match this item's rectangle on screen, so
 *             the plane follows layout like any other view
 *   a hole    a punch-through requested for that region, so the plane can be seen through
 *             a surface the app has otherwise painted on
 *
 * The second is what lets a React Native app show video at all. SDL's webOS driver clears
 * its entire surface to transparent, which works when the app *is* the screen; a UI cannot
 * do that, and does not have to - the hole is per-region and asked for.
 *
 * Playback is com.webos.media, over the luna bus this platform already speaks. `type:
 * "media"` gets a full pipeline: demux, video decode, and audio, from a URI. There is no
 * elementary-stream work here and no GStreamer.
 */
#pragma once

#include "VideoComponent.h"
#include "WebOSView.h"

#include <QtCore/QRect>
#include <QtCore/QString>

namespace facebook::react::webos {

class WebOSVideoView : public WebOSView {
public:
    explicit WebOSVideoView(QQuickItem *parent = nullptr);
    ~WebOSVideoView() override;

    void applyVideoProps(const WebOSVideoProps &props);

protected:
    // No paint node: see the header comment. The base class draws the background and
    // borders, which an app may well want around a video, and nothing else is added.
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    // Mounting creates a view and gives it props before parenting it, so the first time
    // props arrive there is no window to export a plane from. This is when there is one.
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    // Asks the compositor for an exported window and remembers its id. Done once, before
    // anything is loaded, because the id has to travel inside the load payload.
    bool ensurePlane();
    void applyPlaneGeometry();
    void load(const QString &uri);
    void unload();
    void subscribeToPipeline();
    void handlePipelineMessage(const std::string &json);
    const WebOSVideoEventEmitter *emitter() const;

    void *exported_{nullptr};
    void *imported_{nullptr};
    QString windowId_;
    std::string mediaId_;

    QString source_;
    bool paused_{false};
    bool repeat_{false};
    float volume_{1.0f};
    bool muted_{false};
    QString resizeMode_{QStringLiteral("contain")};

    // The picture's own size, which is not known until the decoder reports it - and the
    // reason the plane geometry has to be re-applied rather than set once.
    QSize naturalSize_;
    double duration_{0};
};

}  // namespace facebook::react::webos
