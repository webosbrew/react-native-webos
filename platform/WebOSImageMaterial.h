/*
 * An image, drawn by the scene graph, with tintColor applied.
 *
 * This was a pass over QImage scanlines on the CPU. On a television that is the wrong
 * place to spend: an armv7 core doing per-pixel work on a 1080p image while the GPU that
 * is about to draw it sits idle, and a result that does not compose with the rest of the
 * renderer, which is scene graph nodes.
 *
 * Qt's own effects are out of reach - qt_blurImage and QGraphicsBlurEffect are QtWidgets,
 * which no webOS television ships, and QtGraphicalEffects is a QML module this port has no
 * engine for - so the material is written here. It is also the machinery `filter`,
 * `mixBlendMode` and gradient backgrounds would each need, so it is worth having once.
 *
 * blurRadius is deliberately NOT here. A blur wide enough to matter is separable and needs
 * a render target between its two passes, which a material has no way to ask for; it is in
 * WebOSBlurPass, and arrives here as an ordinary texture.
 *
 * GLSL ES 1.00 and the Qt 5 QSGMaterialShader API, because the floor is Qt 5.12 on GLES 2.
 */
#pragma once

#include "WebOSColorFilter.h"
#include "WebOSRoundedRect.h"

#include <QtGui/QColor>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGMaterial>
#include <QtQuick/QSGMaterialShader>
#include <QtQuick/QSGTexture>

#include "WebOSBlendMode.h"

namespace facebook::react::webos {

// Position, texture coordinate, and the position within the item. Three attributes rather
// than the stock TexturedPoint2D pair, because the masks are measured in item coordinates
// and the batch renderer rewrites positions when it merges nodes into one draw call.
struct MaskedVertex {
    float x, y;
    float u, v;
    float lx, ly;

    void set(float px, float py, float tu, float tv) {
        x = px; y = py; u = tu; v = tv; lx = px; ly = py;
    }
};

const QSGGeometry::AttributeSet &maskedAttributes();

class WebOSImageMaterial : public QSGMaterial {
public:
    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader() const override;
    int compare(const QSGMaterial *other) const override;

    ~WebOSImageMaterial() override;

    // What gets drawn. Borrowed - the caller keeps ownership - because it may be a texture
    // some other pass owns and reuses, such as a blur result.
    void setTexture(QSGTexture *texture);
    QSGTexture *texture() const { return texture_; }

    // The decoded image, owned HERE and deliberately so.
    //
    // A QSGTexture referenced by a node must outlive that node, and a QQuickItem is not
    // the thing that decides when the node dies: the item is destroyed on the GUI thread,
    // while its node is handed to the scene graph and deleted later, on the render thread.
    // An item that owned the texture therefore freed it while a batch was still queued to
    // draw it, and the renderer called bind() on a dangling pointer - which is exactly the
    // fault this fixed, seen whenever a list of images was scrolled or unmounted.
    //
    // The material is owned by the node (QSGNode::OwnsMaterial), so anything the material
    // owns dies with the node, in the right order and on the right thread.
    void setOwnedTexture(QSGTexture *texture);
    QSGTexture *ownedTexture() const { return ownedTexture_; }

    void setTint(const QColor &tint);
    const QColor &tint() const { return tint_; }

    // Two masks, both optional and both in this item's coordinates: the image's own
    // rounded corners, and the nearest clipping ancestor's shape. They are separate
    // because the intersection of two rounded rectangles is not a rounded rectangle, so
    // the shader multiplies two coverages rather than trying to combine them first.
    // A CSS colour filter chain, composed into one matrix. Textures cannot be filtered
    // on the way in the way a solid colour can, so this one goes to the shader.
    void setColorFilter(const ColorFilter &filter);
    const ColorFilter &colorFilter() const { return filter_; }

    // mixBlendMode. On the material rather than passed per draw so that compare() keeps
    // two modes out of one batch - see WebOSBlendMode.h.
    void setBlendMode(BlendMode mode) { blend_ = mode; }
    BlendMode blendMode() const { return blend_; }

    void setSelfMask(bool active, const RoundedRect &shape);
    void setClip(bool active, const RoundedRect &shape);
    bool hasSelfMask() const { return selfMaskActive_; }
    const RoundedRect &selfMask() const { return selfMask_; }
    bool hasClip() const { return clipActive_; }
    const RoundedRect &clip() const { return clip_; }


private:
    QSGTexture *texture_{nullptr};
    QSGTexture *ownedTexture_{nullptr};
    QColor tint_;
    ColorFilter filter_{{}};
    bool selfMaskActive_{false};
    RoundedRect selfMask_;
    bool clipActive_{false};
    RoundedRect clip_;
    BlendMode blend_{BlendMode::Normal};
};

}  // namespace facebook::react::webos
