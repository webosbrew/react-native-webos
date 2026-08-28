/*
 * A view's background, border and corner radii, as a scene graph material.
 *
 * This replaced a QPainter pass into a QImage. The old one was correct - it is worth
 * reading `git show` on it for the border geometry, which was hard won - but it was a
 * texture per view, re-uploaded whenever a colour or a size changed, and on a television
 * that is an armv7 core rasterising 1080p paths while the GPU that is about to draw them
 * sits idle. A list of rounded cards re-uploaded a texture per card per scroll.
 *
 * Everything here is a signed distance field instead. The shape is evaluated per fragment
 * from a handful of uniforms, so a colour change costs a uniform, a resize costs nothing at
 * all, and the corners are antialiased by the distance rather than by rasterising a path.
 *
 * WHY AN SDF AND NOT A CLIP. The television has no stencil buffer - it says so at startup,
 * "QSGContext::initialize: stencil buffer support missing", and the same for depth - so the
 * shapes Qt can clip to are exactly none. A distance field needs neither, which is also why
 * this is the machinery rounded clipping, drop shadows and gradient backgrounds each want.
 *
 * GLSL ES 1.00 and the Qt 5 QSGMaterialShader API, because the floor is Qt 5.12 on GLES 2.
 * That floor is why the antialiasing width is a uniform rather than fwidth(): derivatives
 * are an extension on GLES 2 (GL_OES_standard_derivatives) and this port does not get to
 * assume it. The width is computed from the render state's own matrix instead, which is
 * exact rather than merely available.
 */
#pragma once

#include <QtGui/QColor>
#include <QtQuick/QSGMaterial>

#include "WebOSRoundedRect.h"

#include <react/renderer/components/view/primitives.h>

#include "WebOSBlendMode.h"

namespace facebook::react::webos {

// Everything the shader needs, in one comparable lump. Kept as a struct so that two views
// decorated identically compare equal and the renderer can batch them.
struct DecorationState {
    // Item size, in item coordinates.
    float width{0};
    float height{0};

    // Outer corner radii, elliptical - a horizontal and a vertical radius per corner, in
    // the order top-left, top-right, bottom-right, bottom-left.
    float radiiH[4]{};
    float radiiV[4]{};

    // The hole the border leaves, and its own radii.
    float innerX{0};
    float innerY{0};
    float innerWidth{0};
    float innerHeight{0};
    float innerRadiiH[4]{};
    float innerRadiiV[4]{};

    QColor background{Qt::transparent};

    // In the order top, right, bottom, left, to match the wedges below.
    QColor borderColors[4]{};
    bool uniformBorderColor{true};

    // Where two borders of different colours meet. A mitre runs from a corner of the box
    // through the matching corner of the hole; these are the points where the mitres of
    // adjacent sides cross, and they are what divides the ring into four wedges that tile
    // it exactly. Computed on the CPU because the arithmetic is per view, not per fragment.
    // Order: top, right, bottom, left.
    float apex[4][2]{};

    // The nearest clipping ancestor's shape, in this view's own coordinates. Views inside
    // a rounded, clipping ancestor are masked by it in the shader, because the television
    // has no stencil buffer and Qt can only clip to a rectangle.
    bool clipped{false};
    RoundedRect clip;

    // Dashed and dotted borders. The distance field knows how far a fragment is from the
    // edge and nothing about how far ALONG it, so the perimeter is measured on the CPU -
    // four straight runs and four elliptical corners - and the shader turns a position into
    // a distance around that perimeter. Lengths in the order the perimeter is walked:
    // top edge, top-right corner, right edge, bottom-right corner, bottom edge,
    // bottom-left corner, left edge, top-left corner.
    bool dashed{false};
    float segments[8]{};
    float perimeter{0};
    float dashLength{0};
    float gapLength{0};

    // mixBlendMode, inherited from the nearest ancestor that set one. Part of the state
    // rather than of the material so that compare() keeps two modes in separate batches:
    // the equation is set once per batch, and a merged one would blend both with whichever
    // mode happened to be asked for first.
    BlendMode blend{BlendMode::Normal};

    bool operator==(const DecorationState &other) const;
    bool operator!=(const DecorationState &other) const { return !(*this == other); }
};

class WebOSDecorationMaterial : public QSGMaterial {
public:
    QSGMaterialType *type() const override;
    QSGMaterialShader *createShader() const override;
    int compare(const QSGMaterial *other) const override;

    void setState(const DecorationState &state);
    const DecorationState &state() const { return state_; }

private:
    DecorationState state_;
};

}  // namespace facebook::react::webos
