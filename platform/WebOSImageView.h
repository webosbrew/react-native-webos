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

#include <react/renderer/components/image/ImageEventEmitter.h>
#include <react/renderer/components/image/ImageProps.h>

#include <QtCore/QVariantAnimation>
#include <QtGui/QImage>
#include <QtQuick/QSGGeometryNode>
#include <QtQuick/QSGOpacityNode>

#include <memory>

#include "WebOSBlurPass.h"
#include "WebOSImageMaterial.h"

namespace facebook::react::webos {

// The geometry node, with the blur pass hanging off it.
//
// Everything a node draws must outlive that node, which is the rule that moved the decoded
// texture into the material. The blur pass cannot go there: its result WRAPS a GL texture
// belonging to one of its own framebuffers, so a material owning the wrapper would still
// leave it pointing at an FBO the item deletes. Owning the whole pass here puts all of it
// on one clock - the scene graph deletes this node on the render thread with the context
// current, which is exactly what QOpenGLFramebufferObject and QOpenGLShaderProgram need to
// be destroyed against.
class WebOSImageNode : public QSGGeometryNode {
public:
    WebOSBlurPass blur;
};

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

    const ImageEventEmitter *imageEmitter() const;
    void beginLoad(const QString &uri, bool isDefault);

    QImage image_;
    // Whichever of image_ or placeholderImage_ is currently on screen.
    QImage shown_;
    // What to show while the real one is loading, or when it failed. React Native calls it
    // defaultSource; loadingIndicatorSource is the same idea with a different name, and
    // whichever is set wins.
    QImage placeholderImage_;
    std::string placeholderUri_;
    // fadeDuration, in milliseconds. The image fades in when it arrives rather than
    // appearing at once, which is what stops a list of posters flickering as it scrolls.
    int fadeDuration_{0};
    // True only while ImageLoader::load is on the stack, so the callback can tell a
    // synchronous cache hit from a delivery that had to wait. See WebOSImageView.cpp.
    bool deliveredFromCache_{false};
    qreal fadeOpacity_{1};
    QVariantAnimation fadeIn_;
    // See WebOSView::focusRing_ for why child nodes are held rather than looked up.
    // A geometry node rather than QSGSimpleTextureNode, because the effects live in the
    // material and a simple texture node owns its own.
    QSGOpacityNode *fadeNode_{nullptr};
    WebOSImageNode *imageNode_{nullptr};
    WebOSImageMaterial *material_{nullptr};
    // Holds the framebuffers the blur renders through, and the blurred texture itself.
    // Idle - no allocation at all - until something asks for a radius.
    std::string uri_;
    ImageResizeMode resizeMode_{ImageResizeMode::Stretch};

    // tintColor is the material's and blurRadius is the blur pass's, not this view's.
    // Kept here only to hand over and to notice a change.
    QColor tintColor_;
    qreal blurRadius_{0};
    bool imageDirty_{true};
};

}  // namespace facebook::react::webos
