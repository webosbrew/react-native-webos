#include "WebOSDecorationMaterial.h"

#include <QtGui/QVector2D>
#include <QtGui/QVector4D>

#include <cmath>
#include <cstring>
#include <string>

namespace facebook::react::webos {

namespace {

// One per variant: Qt caches a shader per type, so plain, clipped, dashed and both
// must be distinguishable.
QSGMaterialType g_types[8];

// The local position travels as a texture coordinate rather than being read back off
// aVertex, which would be the obvious thing and is a trap: when the batch renderer merges
// several nodes into one draw call it REWRITES their vertex positions into root
// coordinates, so aVertex.xy stops being item-local and the distance field is then
// evaluated somewhere else entirely - the shape vanishes for every merged node and
// survives only on whichever one happened to be batched alone. Texture coordinates are
// passed through untouched.
constexpr char kVertexShader[] = R"(
attribute highp vec4 aVertex;
attribute highp vec2 aLocal;
uniform highp mat4 qt_Matrix;
varying highp vec2 vPos;
void main() {
    vPos = aLocal;
    gl_Position = qt_Matrix * aVertex;
}
)";

// Thirteen uniform vectors plus qt_Opacity. GLES 2 guarantees only sixteen to a fragment
// shader, so the scalars are packed rather than given slots of their own - uParams carries
// the size, the antialiasing width and the uniform-colour flag together.
constexpr char kFragmentPrologue[] = R"(
uniform highp vec4 uParams;        // size.x, size.y, aa, uniformBorderColor
uniform highp vec4 uRadiiH;        // tl, tr, br, bl
uniform highp vec4 uRadiiV;
uniform highp vec4 uInnerRect;     // x, y, w, h
uniform highp vec4 uInnerRadiiH;
uniform highp vec4 uInnerRadiiV;
uniform lowp vec4 uBackground;
uniform lowp vec4 uBorderTop;
uniform lowp vec4 uBorderRight;
uniform lowp vec4 uBorderBottom;
uniform lowp vec4 uBorderLeft;
uniform highp vec4 uApexA;         // top.xy, right.xy
uniform highp vec4 uApexB;         // bottom.xy, left.xy
uniform lowp float qt_Opacity;
varying highp vec2 vPos;
)";

// Only present in the clipping variant. Three more uniform vectors takes the total to
// sixteen, which is all GLES 2 guarantees a fragment shader - so a view with no clipping
// ancestor gets a shader without them rather than everything paying for the rare case.
// Only present in the dashed variant. Three more vectors, which is why this is a variant
// rather than a flag - see kClipUniforms for the same reasoning.
constexpr char kDashUniforms[] = R"(
uniform highp vec4 uSegA;    // top edge, top-right corner, right edge, bottom-right corner
uniform highp vec4 uSegB;    // bottom edge, bottom-left corner, left edge, top-left corner
uniform highp vec4 uDash;    // dash, gap, perimeter, unused
)";

constexpr char kDashHelpers[] = R"(
// How far around the outline a point lies, in the same units as the segment lengths.
//
// Eight segments walked clockwise from where the top-left corner meets the top edge. A
// fragment in a corner box is placed by its angle within that corner's ellipse, scaled by
// the corner's arc length; everything else belongs to whichever edge it is nearest, which
// for a fragment inside the border ring is the edge it is part of.
//
// The angle is a fraction of a quarter turn rather than a true arc-length parameter. On a
// circular corner the two agree exactly; on a very eccentric elliptical one the dashes
// bunch slightly. Computing real elliptical arc length per fragment needs an integral, and
// the error here is well under a dash.
highp float rrPerimeter(highp vec2 pos, highp vec2 size, highp vec4 rh, highp vec4 rv) {
    highp float s1 = uSegA.x;
    highp float s2 = s1 + uSegA.y;
    highp float s3 = s2 + uSegA.z;
    highp float s4 = s3 + uSegA.w;
    highp float s5 = s4 + uSegB.x;
    highp float s6 = s5 + uSegB.y;
    highp float s7 = s6 + uSegB.z;
    highp float quarter = 1.5707963;

    // Corner boxes first: a fragment in one belongs to the arc, not to either edge.
    if (pos.x < rh.x && pos.y < rv.x && rh.x > 0.0 && rv.x > 0.0) {
        highp float dx = (rh.x - pos.x) / rh.x;
        highp float dy = (rv.x - pos.y) / rv.x;
        return s7 + (atan(dy, dx) / quarter) * uSegB.w;
    }
    if (pos.x > size.x - rh.y && pos.y < rv.y && rh.y > 0.0 && rv.y > 0.0) {
        highp float dx = (pos.x - (size.x - rh.y)) / rh.y;
        highp float dy = (rv.y - pos.y) / rv.y;
        return s1 + (atan(dx, dy) / quarter) * uSegA.y;
    }
    if (pos.x > size.x - rh.z && pos.y > size.y - rv.z && rh.z > 0.0 && rv.z > 0.0) {
        highp float dx = (pos.x - (size.x - rh.z)) / rh.z;
        highp float dy = (pos.y - (size.y - rv.z)) / rv.z;
        return s3 + (atan(dy, dx) / quarter) * uSegA.w;
    }
    if (pos.x < rh.w && pos.y > size.y - rv.w && rh.w > 0.0 && rv.w > 0.0) {
        highp float dx = (rh.w - pos.x) / rh.w;
        highp float dy = (pos.y - (size.y - rv.w)) / rv.w;
        return s5 + (atan(dx, dy) / quarter) * uSegB.y;
    }

    // Otherwise the nearest edge, walked in the same clockwise direction.
    highp float dTop = pos.y;
    highp float dBottom = size.y - pos.y;
    highp float dLeft = pos.x;
    highp float dRight = size.x - pos.x;
    highp float nearest = min(min(dTop, dBottom), min(dLeft, dRight));
    if (nearest == dTop) {
        return pos.x - rh.x;
    }
    if (nearest == dRight) {
        return s2 + (pos.y - rv.y);
    }
    if (nearest == dBottom) {
        return s4 + ((size.x - rh.z) - pos.x);
    }
    return s6 + ((size.y - rv.w) - pos.y);
}
)";

constexpr char kClipUniforms[] = R"(
uniform highp vec4 uClipRect;
uniform highp vec4 uClipRadiiH;
uniform highp vec4 uClipRadiiV;
)";

constexpr char kFragmentBody[] = R"(
highp float cross2(highp vec2 a, highp vec2 b) {
    return a.x * b.y - a.y * b.x;
}

bool inTriangle(highp vec2 p, highp vec2 a, highp vec2 b, highp vec2 c) {
    highp float d1 = cross2(p - a, b - a);
    highp float d2 = cross2(p - b, c - b);
    highp float d3 = cross2(p - c, a - c);
    bool hasNeg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
    bool hasPos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
    return !(hasNeg && hasPos);
}

// The ring, cut into four wedges by the mitres. Each fragment belongs to exactly one, so
// unlike the painter version there are no seams to hide: it does not draw two antialiased
// fills that share an edge, it picks a colour.
lowp vec4 sideColour(highp vec2 q, highp vec2 size) {
    if (inTriangle(q, vec2(0.0, 0.0), vec2(size.x, 0.0), uApexA.xy)) {
        return uBorderTop;
    }
    if (inTriangle(q, vec2(size.x, 0.0), size, uApexA.zw)) {
        return uBorderRight;
    }
    if (inTriangle(q, size, vec2(0.0, size.y), uApexB.xy)) {
        return uBorderBottom;
    }
    return uBorderLeft;
}

void main() {
    highp vec2 size = uParams.xy;
    highp float aa = max(uParams.z, 0.0001);
    highp vec2 halfSize = size * 0.5;
    highp vec2 p = vPos - halfSize;

    highp vec2 rOuter = min(rrCornerRadius(p, uRadiiH, uRadiiV), halfSize);
    highp float dOuter = rrBoxSDF(p, halfSize, rOuter);

    highp vec2 innerHalf = uInnerRect.zw * 0.5;
    highp float dInner = 1.0e6;
    if (innerHalf.x > 0.0 && innerHalf.y > 0.0) {
        highp vec2 pi = vPos - (uInnerRect.xy + innerHalf);
        highp vec2 rInner = min(rrCornerRadius(pi, uInnerRadiiH, uInnerRadiiV), innerHalf);
        dInner = rrBoxSDF(pi, innerHalf, rInner);
    }

    // Coverage from the distance: half a pixel either side of the boundary.
    lowp float covOuter = clamp(0.5 - dOuter / aa, 0.0, 1.0);
    lowp float covInner = clamp(0.5 - dInner / aa, 0.0, 1.0);
    lowp float covRing = clamp(covOuter - covInner, 0.0, 1.0);

    // Premultiplied throughout, because that is what the scene graph expects to blend.
    lowp vec4 colour = vec4(uBackground.rgb * uBackground.a, uBackground.a) * covOuter;

    lowp vec4 border = uParams.w > 0.5 ? uBorderTop : sideColour(vPos, size);
    lowp float dashCoverage = 1.0;
DASH_HOOK
    lowp vec4 ring = vec4(border.rgb * border.a, border.a) * covRing * dashCoverage;

    // The border over the background, source-over. A side with no colour therefore lets the
    // background through rather than punching a hole in it, which is what makes
    // `borderTopColor: transparent` draw the spinner RNTester expects.
    colour = ring + colour * (1.0 - ring.a);

    gl_FragColor = colour * qt_Opacity;
CLIP_HOOK
}
)";

// Substituted into the body above. Multiplying the premultiplied result by coverage is a
// mask, and the right one: it cuts alpha and colour together, so a clipped edge fades out
// rather than darkening towards black.
// Substituted into the body. A square wave along the perimeter, antialiased over a pixel
// so the ends of a dash are as smooth as the edges of the border they are part of.
constexpr char kDashApply[] = R"(
    {
        highp float around = rrPerimeter(vPos, size, uRadiiH, uRadiiV);
        highp float pattern = uDash.x + uDash.y;
        if (pattern > 0.0) {
            highp float into = mod(around, pattern);
            dashCoverage = clamp((uDash.x - into) / aa + 0.5, 0.0, 1.0) *
                           clamp(into / aa + 0.5, 0.0, 1.0);
        }
    }
)";

constexpr char kClipApply[] = R"(
    gl_FragColor *= rrCoverage(vPos, uClipRect, uClipRadiiH, uClipRadiiV, aa);
)";

std::string buildFragment(bool clipped, bool dashed) {
    std::string source = kFragmentPrologue;
    if (clipped) {
        source += kClipUniforms;
    }
    if (dashed) {
        source += kDashUniforms;
    }
    source += kRoundedRectGLSL;
    if (dashed) {
        source += kDashHelpers;
    }
    source += kFragmentBody;
    auto substitute = [&source](const std::string &hook, const char *with) {
        const size_t at = source.find(hook);
        if (at != std::string::npos) {
            source.replace(at, hook.size(), with);
        }
    };
    substitute("CLIP_HOOK", clipped ? kClipApply : "");
    substitute("DASH_HOOK", dashed ? kDashApply : "");
    return source;
}

void setVec4Array(QOpenGLShaderProgram *program, int location, const float (&values)[4]) {
    program->setUniformValue(location, QVector4D(values[0], values[1], values[2], values[3]));
}

QVector4D premultiplyFree(const QColor &color) {
    return QVector4D(static_cast<float>(color.redF()), static_cast<float>(color.greenF()),
                     static_cast<float>(color.blueF()), static_cast<float>(color.alphaF()));
}

class Shader : public QSGMaterialShader {
public:
    Shader(bool clipped, bool dashed, bool blended)
        : clipped_(clipped), dashed_(dashed),
          vertex_(blended ? es310VertexShader(kVertexShader) : std::string(kVertexShader)),
          fragment_(blended ? es310FragmentShader(buildFragment(clipped, dashed))
                            : buildFragment(clipped, dashed)) {}

    // Where the blend equation goes back to source-over. See WebOSBlendMode.h: the batch
    // renderer calls this when it stops using this shader, which is the only hook that
    // brackets a material's draws from the outside.
    void deactivate() override {
        QSGMaterialShader::deactivate();
        resetBlendMode();
    }

    const char *vertexShader() const override { return vertex_.c_str(); }
    const char *fragmentShader() const override { return fragment_.c_str(); }

    char const *const *attributeNames() const override {
        static char const *const names[] = {"aVertex", "aLocal", nullptr};
        return names;
    }

    void initialize() override {
        QSGMaterialShader::initialize();
        matrix_ = program()->uniformLocation("qt_Matrix");
        opacity_ = program()->uniformLocation("qt_Opacity");
        params_ = program()->uniformLocation("uParams");
        radiiH_ = program()->uniformLocation("uRadiiH");
        radiiV_ = program()->uniformLocation("uRadiiV");
        innerRect_ = program()->uniformLocation("uInnerRect");
        innerRadiiH_ = program()->uniformLocation("uInnerRadiiH");
        innerRadiiV_ = program()->uniformLocation("uInnerRadiiV");
        background_ = program()->uniformLocation("uBackground");
        borderTop_ = program()->uniformLocation("uBorderTop");
        borderRight_ = program()->uniformLocation("uBorderRight");
        borderBottom_ = program()->uniformLocation("uBorderBottom");
        borderLeft_ = program()->uniformLocation("uBorderLeft");
        apexA_ = program()->uniformLocation("uApexA");
        apexB_ = program()->uniformLocation("uApexB");
        if (clipped_) {
            clipRect_ = program()->uniformLocation("uClipRect");
            clipRadiiH_ = program()->uniformLocation("uClipRadiiH");
            clipRadiiV_ = program()->uniformLocation("uClipRadiiV");
        }
        if (dashed_) {
            segA_ = program()->uniformLocation("uSegA");
            segB_ = program()->uniformLocation("uSegB");
            dash_ = program()->uniformLocation("uDash");
        }
    }

    void updateState(const RenderState &renderState, QSGMaterial *newMaterial,
                     QSGMaterial * /*oldMaterial*/) override {
        auto *material = static_cast<WebOSDecorationMaterial *>(newMaterial);
        const DecorationState &s = material->state();

        // Both unconditionally rather than behind isMatrixDirty()/isOpacityDirty(): those
        // flags are relative to the previous batch drawn with this same shader, and a
        // second batch reports opacity clean while carrying uniforms this program has
        // never been given. Setting two uniforms is cheaper than the bug.
        program()->setUniformValue(matrix_, renderState.combinedMatrix());
        program()->setUniformValue(opacity_, renderState.opacity());

        applyBlendMode(s.blend);

        const float aa = antialiasWidth(renderState);
        program()->setUniformValue(params_,
                                   QVector4D(s.width, s.height, aa,
                                             s.uniformBorderColor ? 1.0f : 0.0f));
        setVec4Array(program(), radiiH_, s.radiiH);
        setVec4Array(program(), radiiV_, s.radiiV);
        program()->setUniformValue(innerRect_, QVector4D(s.innerX, s.innerY, s.innerWidth,
                                                         s.innerHeight));
        setVec4Array(program(), innerRadiiH_, s.innerRadiiH);
        setVec4Array(program(), innerRadiiV_, s.innerRadiiV);
        program()->setUniformValue(background_, premultiplyFree(s.background));
        program()->setUniformValue(borderTop_, premultiplyFree(s.borderColors[0]));
        program()->setUniformValue(borderRight_, premultiplyFree(s.borderColors[1]));
        program()->setUniformValue(borderBottom_, premultiplyFree(s.borderColors[2]));
        program()->setUniformValue(borderLeft_, premultiplyFree(s.borderColors[3]));
        program()->setUniformValue(apexA_, QVector4D(s.apex[0][0], s.apex[0][1],
                                                     s.apex[1][0], s.apex[1][1]));
        program()->setUniformValue(apexB_, QVector4D(s.apex[2][0], s.apex[2][1],
                                                     s.apex[3][0], s.apex[3][1]));
        if (dashed_) {
            program()->setUniformValue(segA_, QVector4D(s.segments[0], s.segments[1],
                                                        s.segments[2], s.segments[3]));
            program()->setUniformValue(segB_, QVector4D(s.segments[4], s.segments[5],
                                                        s.segments[6], s.segments[7]));
            program()->setUniformValue(dash_, QVector4D(s.dashLength, s.gapLength,
                                                        s.perimeter, 0.0f));
        }
        if (clipped_) {
            const RoundedRect &c = s.clip;
            program()->setUniformValue(clipRect_, QVector4D(c.x, c.y, c.width, c.height));
            setVec4Array(program(), clipRadiiH_, c.radiiH);
            setVec4Array(program(), clipRadiiV_, c.radiiV);
        }
    }

private:
    const bool clipped_;
    const bool dashed_;
    const std::string vertex_;
    const std::string fragment_;

    // How wide one device pixel is, in the item coordinates the distance field is measured
    // in. Without this the corners would be antialiased by a fixed amount and a scaled view
    // would come out either aliased or blurred.
    //
    // The combined matrix maps item coordinates to clip space, and clip space spans the
    // viewport, so a column of the matrix scaled by half the viewport is the device-pixel
    // length of one item unit. Taking both columns and the larger of the two keeps a
    // non-uniform scale from over-sharpening one axis.
    static float antialiasWidth(const RenderState &renderState) {
        const QMatrix4x4 m = renderState.combinedMatrix();
        const QRectF viewport = renderState.viewportRect();
        const float halfW = static_cast<float>(viewport.width()) * 0.5f;
        const float halfH = static_cast<float>(viewport.height()) * 0.5f;
        const float sx = QVector2D(m(0, 0) * halfW, m(1, 0) * halfH).length();
        const float sy = QVector2D(m(0, 1) * halfW, m(1, 1) * halfH).length();
        const float scale = std::max(sx, sy);
        if (scale <= 0.0f || !std::isfinite(scale)) {
            return 1.0f;
        }
        return 1.0f / scale;
    }

    int matrix_{-1};
    int opacity_{-1};
    int params_{-1};
    int radiiH_{-1};
    int radiiV_{-1};
    int innerRect_{-1};
    int innerRadiiH_{-1};
    int innerRadiiV_{-1};
    int background_{-1};
    int borderTop_{-1};
    int borderRight_{-1};
    int borderBottom_{-1};
    int borderLeft_{-1};
    int apexA_{-1};
    int apexB_{-1};
    int clipRect_{-1};
    int clipRadiiH_{-1};
    int clipRadiiV_{-1};
    int segA_{-1};
    int segB_{-1};
    int dash_{-1};
};

}  // namespace

bool DecorationState::operator==(const DecorationState &other) const {
    return width == other.width && height == other.height &&
           std::memcmp(radiiH, other.radiiH, sizeof(radiiH)) == 0 &&
           std::memcmp(radiiV, other.radiiV, sizeof(radiiV)) == 0 &&
           innerX == other.innerX && innerY == other.innerY &&
           innerWidth == other.innerWidth && innerHeight == other.innerHeight &&
           std::memcmp(innerRadiiH, other.innerRadiiH, sizeof(innerRadiiH)) == 0 &&
           std::memcmp(innerRadiiV, other.innerRadiiV, sizeof(innerRadiiV)) == 0 &&
           background == other.background &&
           borderColors[0] == other.borderColors[0] &&
           borderColors[1] == other.borderColors[1] &&
           borderColors[2] == other.borderColors[2] &&
           borderColors[3] == other.borderColors[3] &&
           uniformBorderColor == other.uniformBorderColor &&
           std::memcmp(apex, other.apex, sizeof(apex)) == 0 &&
           clipped == other.clipped && clip == other.clip && dashed == other.dashed &&
           std::memcmp(segments, other.segments, sizeof(segments)) == 0 &&
           dashLength == other.dashLength && gapLength == other.gapLength &&
           blend == other.blend;
}

QSGMaterialType *WebOSDecorationMaterial::type() const {
    // A different type per variant, because Qt caches one shader per type.
    // The blended variant is a type of its own so that its ESSL 3.10 program is compiled
    // once and used only by the draws that asked to blend - see WebOSBlendMode.h.
    return &g_types[(state_.clipped ? 1 : 0) | (state_.dashed ? 2 : 0) |
                    (blendModeIsAdvanced(state_.blend) ? 4 : 0)];
}

QSGMaterialShader *WebOSDecorationMaterial::createShader() const {
    return new Shader(state_.clipped, state_.dashed, blendModeIsAdvanced(state_.blend));
}

int WebOSDecorationMaterial::compare(const QSGMaterial *other) const {
    const auto *o = static_cast<const WebOSDecorationMaterial *>(other);
    if (state_ == o->state_) {
        return 0;
    }
    // Ordering only has to be consistent for the renderer to batch by it.
    return this < o ? -1 : 1;
}

void WebOSDecorationMaterial::setState(const DecorationState &state) {
    state_ = state;
    setFlag(Blending, true);
}

}  // namespace facebook::react::webos
