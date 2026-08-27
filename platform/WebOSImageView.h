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
#include <QtQuick/QSGGeometryNode>

#include <memory>

#include "WebOSBlurPass.h"
#include "WebOSImageMaterial.h"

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
    // A geometry node rather than QSGSimpleTextureNode, because the effects live in the
    // material and a simple texture node owns its own.
    QSGGeometryNode *imageNode_{nullptr};
    WebOSImageMaterial *material_{nullptr};
    std::unique_ptr<QSGTexture> texture_;
    // Holds the framebuffers the blur renders through, and the blurred texture itself.
    // Idle - no allocation at all - until something asks for a radius.
    WebOSBlurPass blur_;
    std::string uri_;
    ImageResizeMode resizeMode_{ImageResizeMode::Stretch};

    // tintColor is the material's and blurRadius is the blur pass's, not this view's.
    // Kept here only to hand over and to notice a change.
    QColor tintColor_;
    qreal blurRadius_{0};
    bool imageDirty_{true};
};

}  // namespace facebook::react::webos
