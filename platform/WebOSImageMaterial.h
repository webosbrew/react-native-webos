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

#include <QtGui/QColor>
#include <QtQuick/QSGMaterial>
#include <QtQuick/QSGMaterialShader>
#include <QtQuick/QSGTexture>

namespace facebook::react::webos {

class WebOSImageMaterial : public QSGMaterial {
public:
    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader() const override;
    int compare(const QSGMaterial *other) const override;

    void setTexture(QSGTexture *texture);
    QSGTexture *texture() const { return texture_; }

    void setTint(const QColor &tint);
    const QColor &tint() const { return tint_; }


private:
    QSGTexture *texture_{nullptr};
    QColor tint_;
};

}  // namespace facebook::react::webos
