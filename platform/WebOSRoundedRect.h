/*
 * A rounded rectangle, shared between the materials that need one.
 *
 * There are three of them now - the view decoration draws one, the image masks itself with
 * one, and anything inside a clipping ancestor is cut by one - and they must agree to the
 * pixel or a border drawn by one material will not line up with content masked by another.
 * So the GLSL lives here once rather than being copied per material.
 *
 * The television has no stencil buffer - Qt prints "stencil buffer support missing" at
 * startup - so this is also the only shape-clipping mechanism available at all.
 * QQuickItem::setClip takes no shape, and a non-rectangular clip in Qt 5.12 is a stencil
 * clip, which on this hardware crashes inside QSGBatchRenderer::Renderer::updateStencilClip
 * whenever the clipped item is also rotated. So a clip here is a mask in the fragment
 * shader instead: a material multiplies its
 * PREMULTIPLIED result by this shape's coverage, which cuts colour and alpha together so a
 * masked edge fades out rather than darkening towards black. Qt's own clip is still used
 * where it is both correct and cheap - square corners and no rotation, where it is an
 * axis-aligned scissor rectangle and costs nothing.
 */
#pragma once

#include <QtCore/QRectF>

#include <react/renderer/components/view/primitives.h>

namespace facebook::react::webos {

// A rounded rectangle in some item's local coordinates, with elliptical corners in the
// order top-left, top-right, bottom-right, bottom-left - the order the GLSL below expects.
struct RoundedRect {
    float x{0};
    float y{0};
    float width{0};
    float height{0};
    float radiiH[4]{};
    float radiiV[4]{};

    bool isEmpty() const { return width <= 0 || height <= 0; }
    bool hasRadius() const {
        for (int i = 0; i < 4; ++i) {
            if (radiiH[i] > 0 || radiiV[i] > 0) {
                return true;
            }
        }
        return false;
    }
    bool operator==(const RoundedRect &o) const;
    bool operator!=(const RoundedRect &o) const { return !(*this == o); }
};

RoundedRect roundedRectFrom(const QRectF &rect, const BorderRadii &radii);

// The hole a border leaves: the rectangle inside it, with each corner's radius reduced by
// the border that runs along it. A corner whose radius is smaller than its border collapses
// to a right angle, which is what a browser draws too.
BorderRadii innerRadii(const BorderRadii &radii, const BorderWidths &widths);

// cornerRadius() and boxSDF(), for a fragment shader to #include by concatenation.
//
// The corners are elliptical because React Native allows a horizontal and a vertical radius
// per corner. There is no closed form for the distance to an ellipse worth having in a
// fragment shader, so the corner case takes the implicit function |q/r| - 1 and divides by
// the length of its gradient: the standard first-order approximation, exact on the axes and
// within a fraction of a pixel elsewhere, which is all an antialiased edge needs.
constexpr char kRoundedRectGLSL[] = R"(
highp vec2 rrCornerRadius(highp vec2 p, highp vec4 rh, highp vec4 rv) {
    if (p.x < 0.0) {
        if (p.y < 0.0) { return vec2(rh.x, rv.x); }
        return vec2(rh.w, rv.w);
    }
    if (p.y < 0.0) { return vec2(rh.y, rv.y); }
    return vec2(rh.z, rv.z);
}

highp float rrBoxSDF(highp vec2 p, highp vec2 halfSize, highp vec2 r) {
    highp vec2 ap = abs(p);
    highp vec2 q = ap - (halfSize - r);
    if (q.x <= 0.0 || q.y <= 0.0 || r.x <= 0.0 || r.y <= 0.0) {
        return max(ap.x - halfSize.x, ap.y - halfSize.y);
    }
    highp vec2 n = q / r;
    highp float k = length(n);
    highp vec2 g = vec2(q.x / (r.x * r.x), q.y / (r.y * r.y));
    highp float gl = length(g);
    if (gl <= 0.0) {
        return k - 1.0;
    }
    return (k - 1.0) * k / gl;
}

// Coverage of a rounded rectangle at a point, antialiased over `aa` local units. `rect` is
// x, y, width, height.
highp float rrCoverage(highp vec2 pos, highp vec4 rect, highp vec4 rh, highp vec4 rv,
                       highp float aa) {
    highp vec2 halfSize = rect.zw * 0.5;
    if (halfSize.x <= 0.0 || halfSize.y <= 0.0) {
        return 0.0;
    }
    highp vec2 p = pos - (rect.xy + halfSize);
    highp vec2 r = min(rrCornerRadius(p, rh, rv), halfSize);
    return clamp(0.5 - rrBoxSDF(p, halfSize, r) / max(aa, 0.0001), 0.0, 1.0);
}
)";

}  // namespace facebook::react::webos
