/*
 * A mounted <Video>, and the hardware plane behind it.
 *
 * This item draws nothing, and that is the design rather than an omission. Video on a webOS
 * television is decoded straight into a plane the compositor composites *behind* the app's
 * surface - the pixels never pass through Qt's scene graph, which is what makes 4K playback
 * cost the app nothing. What the item contributes is a rectangle: where the plane goes, kept
 * in step with wherever React's layout puts this view.
 *
 * Behind it is QMediaPlayer, and the reason is worth stating. The television ships
 * /usr/lib/qt5/plugins/mediaservice/libqtmultimedia_umedia.so - LG's own QMediaPlayer
 * backend over com.webos.media, which drives the video plane through WebOSExported. Doing it
 * by hand instead means writing that plugin again: exporting a window, waiting for LSM to
 * assign an id, building a load payload the pipeline will accept, and satisfying an AV
 * connector that refuses an exported window id from a surface it has classified as
 * ordinary - which is exactly where the hand-written version stopped, one frame in.
 *
 * So the platform's job here is small: hand over a URL, hand over a rectangle, and turn
 * QMediaPlayer's signals into React Native's events. The television does the rest, with the
 * code LG wrote for it.
 *
 * Nothing is shipped for this. libQt5Multimedia is on every set from webOS 5 on; qt5/ links
 * against a stub generated from a firmware dump, the same as QtQuick.
 */
#pragma once

#include "VideoComponent.h"
#include "WebOSView.h"

#include <QtCore/QRect>
#include <QtCore/QString>

class QMediaPlayer;
class QVideoWindowControl;

namespace facebook::react::webos {

class WebOSVideoView : public WebOSView {
public:
    explicit WebOSVideoView(QQuickItem *parent = nullptr);
    ~WebOSVideoView() override;

    void applyVideoProps(const WebOSVideoProps &props);

protected:
    // No paint node: see above. The base class draws the background and borders, which an
    // app may well want around a video, and nothing else is added.
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    // Mounting creates a view and gives it props before parenting it, so the first time
    // props arrive there is no window for the plane to belong to. This is when there is one.
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    // Builds the player and finds the window control the webOS backend provides. Returns
    // false on a television without the plugin, where there is no video to be had.
    bool ensurePlayer();
    void applyPlaneGeometry();
    const WebOSVideoEventEmitter *emitter() const;

    // The hole. The video plane is behind the app's surface, so it is visible only where
    // the app has written no pixels - and a React Native app writes pixels everywhere.
    // Eos.Items' PunchThrough is what a QtQuick app on a television uses for this; see the
    // implementation for why it is borrowed rather than reimplemented.
    bool ensurePunchThrough();
    // `VideoOutput { source: mediaplayer }`, which is what actually attaches the picture.
    bool ensureVideoOutput();
    QQuickItem *punchThrough_{nullptr};
    QQuickItem *videoOutput_{nullptr};

    QMediaPlayer *player_{nullptr};
    // Owned by the player's service, not by this. Null when the plugin in use has no window
    // control - a desktop Qt, say - which is how "no video on this platform" arrives.
    QVideoWindowControl *windowControl_{nullptr};

    QString source_;
    bool paused_{false};
    bool repeat_{false};
    float volume_{1.0f};
    bool muted_{false};
    QString resizeMode_{QStringLiteral("contain")};
};

}  // namespace facebook::react::webos
