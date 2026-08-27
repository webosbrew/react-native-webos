/*
 * A mounted <Image>.
 *
 * React Native's cross-platform ImageManager is inert - it hands back an empty request -
 * so nothing loads pixels unless the platform does. That is this file: the source arrives
 * as a URI in ImageProps, and Qt decodes it.
 *
 * Where a URI points depends on how the bundle was built. `require('./logo.png')` in a
 * bundle with no Metro server behind it resolves to a path relative to the bundle, which
 * is why relative URIs are resolved against the application directory - that is where the
 * ipk puts the `assets` tree that `react-native bundle --assets-dest` produced.
 */
#pragma once

#include "WebOSView.h"

#include <react/renderer/components/image/ImageProps.h>

#include <QtGui/QImage>
#include <QtQuick/QSGSimpleTextureNode>

namespace facebook::react::webos {

class WebOSImageView : public WebOSView {
public:
    explicit WebOSImageView(QQuickItem *parent = nullptr);

    void applyImageProps(const ImageProps &props);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    // Where the item's rect and the image's aspect ratio meet, per resizeMode. Returns the
    // rectangle to draw into and the part of the source to take.
    void computeGeometry(QRectF &target, QRectF &source) const;

    QImage image_;
    // See WebOSView::focusRing_ for why child nodes are held rather than looked up.
    QSGSimpleTextureNode *imageNode_{nullptr};
    std::string uri_;
    ImageResizeMode resizeMode_{ImageResizeMode::Stretch};

    // tintColor and blurRadius, applied to the decoded image rather than to the texture.
    // Both are cheap enough at a television's image sizes and neither needs a shader, which
    // matters here: Qt 5.12's scene graph has no post-processing pass a QQuickItem can join
    // without becoming a layer, and layers on this hardware are where the stencil-clip
    // crash lives.
    QImage effectsApplied(const QImage &source) const;

    QColor tintColor_;
    qreal blurRadius_{0};
    bool imageDirty_{true};
};

}  // namespace facebook::react::webos
