#include "WebOSDecorationMaterial.h"

#include <QtGui/QVector2D>
#include <QtGui/QVector4D>

#include <cmath>
#include <cstring>
#include <string>

namespace facebook::react::webos {

namespace {

QSGMaterialType g_typePlain;
QSGMaterialType g_typeClipped;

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
    lowp vec4 ring = vec4(border.rgb * border.a, border.a) * covRing;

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
constexpr char kClipApply[] = R"(
    gl_FragColor *= rrCoverage(vPos, uClipRect, uClipRadiiH, uClipRadiiV, aa);
)";

std::string buildFragment(bool clipped) {
    std::string source = kFragmentPrologue;
    if (clipped) {
        source += kClipUniforms;
    }
    source += kRoundedRectGLSL;
    source += kFragmentBody;
    const std::string hook = "CLIP_HOOK";
    const size_t at = source.find(hook);
    source.replace(at, hook.size(), clipped ? kClipApply : "");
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
    explicit Shader(bool clipped)
        : clipped_(clipped), fragment_(buildFragment(clipped)) {}

    const char *vertexShader() const override { return kVertexShader; }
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
        if (clipped_) {
            const RoundedRect &c = s.clip;
            program()->setUniformValue(clipRect_, QVector4D(c.x, c.y, c.width, c.height));
            setVec4Array(program(), clipRadiiH_, c.radiiH);
            setVec4Array(program(), clipRadiiV_, c.radiiV);
        }
    }

private:
    const bool clipped_;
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
           clipped == other.clipped && clip == other.clip;
}

QSGMaterialType *WebOSDecorationMaterial::type() const {
    // A different type per variant, because Qt caches one shader per type.
    return state_.clipped ? &g_typeClipped : &g_typePlain;
}

QSGMaterialShader *WebOSDecorationMaterial::createShader() const {
    return new Shader(state_.clipped);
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
