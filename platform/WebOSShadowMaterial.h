/*
 * A drop shadow: a rounded rectangle, offset, grown by a spread, and blurred.
 *
 * Not a blur pass. `WebOSBlurPass` exists and would work - render the shape to a texture,
 * blur it separably, draw the result - but a shadow's shape is known analytically, and a
 * Gaussian blur of a known shape does not need to be computed by sampling.
 *
 * The blurred coverage of a straight edge at signed distance d is the Gaussian CDF of
 * -d/sigma, and the logistic function approximates that CDF to better than half a percent.
 * So the whole shadow is one exp() per fragment, with no render target, no second pass, and
 * no texture. Corners are approximate - the true blur of a corner is not the blur of its
 * distance - but the error is well under a pixel at the radii and blurs interfaces use, and
 * it is the same approximation every real-time renderer makes.
 *
 * One node per shadow, because React Native takes a list of them and the alternative is a
 * set of uniforms per shadow in one shader. GLES 2 guarantees sixteen uniform vectors to a
 * fragment shader and the view decoration already uses thirteen.
 */
#pragma once

#include "WebOSRoundedRect.h"

#include <QtGui/QColor>
#include <QtQuick/QSGGeometry>
#include <QtQuick/QSGMaterial>

#include "WebOSBlendMode.h"

namespace facebook::react::webos {

// Position plus the position within the view. Two attributes rather than one, because the
// batch renderer rewrites positions when it merges nodes and the shape is measured in the
// view's own coordinates.
struct ShadowVertex {
    float x, y;
    float lx, ly;

    void set(float px, float py) { x = px; y = py; lx = px; ly = py; }
};

const QSGGeometry::AttributeSet &shadowAttributes();

struct ShadowState {
    // The shape to blur, in the view's coordinates: already offset and grown by the spread.
    RoundedRect shape;
    QColor color{Qt::transparent};
    // Standard deviation, in item units. CSS gives a blur radius, which is two of these.
    float sigma{0};
    // An inset shadow is the same shape inverted and confined to the view's own outline.
    bool inset{false};
    RoundedRect outline;
    // The nearest clipping ancestor, so a shadow inside a rounded container does not leak
    // out of it.
    bool clipped{false};
    RoundedRect clip;

    // mixBlendMode, inherited from the nearest ancestor that set one. Part of the state so
    // that compare() keeps two modes in separate batches - see WebOSBlendMode.h.
    BlendMode blend{BlendMode::Normal};

    bool operator==(const ShadowState &o) const;
    bool operator!=(const ShadowState &o) const { return !(*this == o); }
};

class WebOSShadowMaterial : public QSGMaterial {
public:
    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader() const override;
    int compare(const QSGMaterial *other) const override;

    void setState(const ShadowState &state);
    const ShadowState &state() const { return state_; }

private:
    ShadowState state_;
};

}  // namespace facebook::react::webos
