/*
 * A gradient background: `backgroundImage`, which React Native fills with CSS gradients.
 *
 * The colour ramp is a 256x1 texture rather than a set of uniforms, and that is a
 * deliberate exception to this port's rule about not building images on the CPU. The rule
 * is about rasterising *content* per pixel per frame; this is a lookup table of 256 entries
 * rebuilt only when the gradient itself changes. It buys three things that uniforms do not:
 * any number of colour stops rather than a fixed maximum, exact stop positions instead of a
 * shader unrolling a search, and interpolation in premultiplied space - which is what CSS
 * specifies for gradients with transparency, and what an ARGB32_Premultiplied image gives
 * for free.
 *
 * It also keeps the shader inside the uniform budget. GLES 2 guarantees sixteen vectors to
 * a fragment shader; the shape, the clip, the geometry and the parameters come to eight,
 * and per-stop uniforms would have taken the rest.
 */
#pragma once

#include "WebOSRoundedRect.h"

#include <QtGui/QVector4D>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGMaterial>
#include <QtQuick/QSGTexture>

#include "WebOSBlendMode.h"

namespace facebook::react::webos {

struct GradientState {
    enum class Kind { Linear, Radial };

    Kind kind{Kind::Linear};
    // Linear: the start of the gradient line, and a direction already divided by the line's
    // length, so that the shader's dot product lands in 0..1 with no further arithmetic.
    // Radial: the centre, and the two radii.
    QVector4D geometry;
    // The area the gradient fills - the padding box, so a border sits over it rather than
    // being painted on.
    RoundedRect shape;
    bool clipped{false};
    RoundedRect clip;

    // mixBlendMode, inherited from the nearest ancestor that set one. Part of the state so
    // that compare() keeps two modes in separate batches - see WebOSBlendMode.h.
    BlendMode blend{BlendMode::Normal};

    bool operator==(const GradientState &o) const;
    bool operator!=(const GradientState &o) const { return !(*this == o); }
};

class WebOSGradientMaterial : public QSGMaterial {
public:
    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader() const override;
    int compare(const QSGMaterial *other) const override;

    void setState(const GradientState &state);
    const GradientState &state() const { return state_; }

    ~WebOSGradientMaterial() override;

    // The ramp, owned HERE, for the same reason WebOSImageMaterial owns its decoded
    // texture and OwningTextureNode owns its own (WebOSImageMaterial.h:63,
    // WebOSTextInputView.h:28): a QSGTexture a node draws must outlive that node, and the
    // ITEM is not what decides when the node dies. The item is destroyed on the GUI thread
    // the moment Fabric sends a Delete; its node tree is handed to the scene graph and
    // destroyed later, on the render thread, with the GL context current.
    //
    // The ramp used to hang off the item as `std::vector<std::unique_ptr<QSGTexture>>
    // gradientRamps_`, so every unmounted <View> with a gradient destroyed a
    // QSGPlainTexture on the GUI thread. Qt 5's ~QSGPlainTexture only calls
    // glDeleteTextures when there is a CURRENT CONTEXT - and on the GUI thread there never
    // is - so the GL texture was silently abandoned in the driver, once per mount, for
    // ever. That is issue #45: measured at 45 MB/min for twelve gradient views remounted
    // every 150 ms, against 1 MB/min for the same churn with box shadows and no gradient.
    // Instrumented before the fix: 7,500 ramps built, 7,500 destroyed with
    // QOpenGLContext::currentContext() == nullptr, 0 with a context.
    //
    // The material is owned by its node (QSGNode::OwnsMaterial), so the ramp now dies with
    // the node - right thread, right order, and the leak goes with it.
    void setOwnedRamp(QSGTexture *ramp);
    QSGTexture *ramp() const { return ramp_; }

private:
    GradientState state_;
    QSGTexture *ramp_{nullptr};
};

}  // namespace facebook::react::webos
