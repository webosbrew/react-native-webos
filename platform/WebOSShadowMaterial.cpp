#include "WebOSShadowMaterial.h"

#include <QtGui/QVector2D>
#include <QtGui/QVector4D>
#include <QtQuick/QSGMaterialShader>

#include <algorithm>
#include <cmath>
#include <string>

namespace facebook::react::webos {

namespace {

QSGMaterialType g_type;
// The ESSL 3.10 variant, for draws that go through an advanced blend equation.
QSGMaterialType g_blendedType;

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

constexpr char kFragmentPrologue[] = R"(
uniform highp vec4 uShapeRect;
uniform highp vec4 uShapeRadiiH;
uniform highp vec4 uShapeRadiiV;
uniform highp vec4 uOutlineRect;
uniform highp vec4 uOutlineRadiiH;
uniform highp vec4 uOutlineRadiiV;
uniform highp vec4 uClipRect;
uniform highp vec4 uClipRadiiH;
uniform highp vec4 uClipRadiiV;
uniform lowp vec4 uColor;
uniform highp vec4 uParams;   // sigma, inset, aa, unused
uniform lowp float qt_Opacity;
varying highp vec2 vPos;
)";

constexpr char kFragmentBody[] = R"(
// Blurred coverage of a shape at signed distance d.
//
// A Gaussian blur of a half-plane is exactly the Gaussian CDF, and the logistic function
// with a scale of 1.702 approximates that CDF to better than half a percent - a standard
// substitution, and far cheaper than sampling. Below about a pixel of sigma there is
// nothing to blur, so it falls back to an antialiased edge.
highp float blurredCoverage(highp float d, highp float sigma, highp float aa) {
    highp float s = max(sigma, aa * 0.4);
    return 1.0 / (1.0 + exp(1.702 * d / s));
}

highp float shapeDistance(highp vec2 pos, highp vec4 rect, highp vec4 rh, highp vec4 rv) {
    highp vec2 halfSize = rect.zw * 0.5;
    highp vec2 p = pos - (rect.xy + halfSize);
    highp vec2 r = min(rrCornerRadius(p, rh, rv), halfSize);
    return rrBoxSDF(p, halfSize, r);
}

void main() {
    highp float sigma = uParams.x;
    highp float aa = uParams.z;

    highp vec2 halfSize = uShapeRect.zw * 0.5;
    if (halfSize.x <= 0.0 || halfSize.y <= 0.0) {
        discard;
    }

    highp float d = shapeDistance(vPos, uShapeRect, uShapeRadiiH, uShapeRadiiV);
    lowp float coverage = blurredCoverage(d, sigma, aa);

    if (uParams.y > 0.5) {
        // Inset: the light comes from inside, so the shadow is what the shape does NOT
        // cover, confined to the view's own outline.
        coverage = 1.0 - coverage;
        coverage *= rrCoverage(vPos, uOutlineRect, uOutlineRadiiH, uOutlineRadiiV, aa);
    }

    gl_FragColor = vec4(uColor.rgb * uColor.a, uColor.a) * coverage * qt_Opacity;

    if (uClipRect.z > 0.0) {
        gl_FragColor *= rrCoverage(vPos, uClipRect, uClipRadiiH, uClipRadiiV, aa);
    }
}
)";

std::string buildFragment() {
    return std::string(kFragmentPrologue) + kRoundedRectGLSL + kFragmentBody;
}

void setRadii(QOpenGLShaderProgram *program, int h, int v, const RoundedRect &r) {
    program->setUniformValue(h, QVector4D(r.radiiH[0], r.radiiH[1], r.radiiH[2], r.radiiH[3]));
    program->setUniformValue(v, QVector4D(r.radiiV[0], r.radiiV[1], r.radiiV[2], r.radiiV[3]));
}

class Shader : public QSGMaterialShader {
public:
    explicit Shader(bool blended)
        : vertex_(blended ? es310VertexShader(kVertexShader) : std::string(kVertexShader)),
          fragment_(blended ? es310FragmentShader(buildFragment()) : buildFragment()) {}

    // Puts the blend equation back. The batch renderer calls this when it stops using this
    // shader, which is the only hook that brackets a material's draws from outside.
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
        shapeRect_ = program()->uniformLocation("uShapeRect");
        shapeRadiiH_ = program()->uniformLocation("uShapeRadiiH");
        shapeRadiiV_ = program()->uniformLocation("uShapeRadiiV");
        outlineRect_ = program()->uniformLocation("uOutlineRect");
        outlineRadiiH_ = program()->uniformLocation("uOutlineRadiiH");
        outlineRadiiV_ = program()->uniformLocation("uOutlineRadiiV");
        clipRect_ = program()->uniformLocation("uClipRect");
        clipRadiiH_ = program()->uniformLocation("uClipRadiiH");
        clipRadiiV_ = program()->uniformLocation("uClipRadiiV");
        colour_ = program()->uniformLocation("uColor");
        params_ = program()->uniformLocation("uParams");
    }

    void updateState(const RenderState &renderState, QSGMaterial *newMaterial,
                     QSGMaterial * /*oldMaterial*/) override {
        auto *material = static_cast<WebOSShadowMaterial *>(newMaterial);
        const ShadowState &s = material->state();

        applyBlendMode(s.blend);

        program()->setUniformValue(matrix_, renderState.combinedMatrix());
        program()->setUniformValue(opacity_, renderState.opacity());

        const float aa = antialiasWidth(renderState);
        program()->setUniformValue(shapeRect_, QVector4D(s.shape.x, s.shape.y, s.shape.width,
                                                         s.shape.height));
        setRadii(program(), shapeRadiiH_, shapeRadiiV_, s.shape);
        program()->setUniformValue(outlineRect_, QVector4D(s.outline.x, s.outline.y,
                                                           s.outline.width, s.outline.height));
        setRadii(program(), outlineRadiiH_, outlineRadiiV_, s.outline);
        if (s.clipped && !s.clip.isEmpty()) {
            program()->setUniformValue(clipRect_, QVector4D(s.clip.x, s.clip.y, s.clip.width,
                                                            s.clip.height));
            setRadii(program(), clipRadiiH_, clipRadiiV_, s.clip);
        } else {
            program()->setUniformValue(clipRect_, QVector4D(0, 0, 0, 0));
        }
        program()->setUniformValue(colour_,
                                   QVector4D(static_cast<float>(s.color.redF()),
                                             static_cast<float>(s.color.greenF()),
                                             static_cast<float>(s.color.blueF()),
                                             static_cast<float>(s.color.alphaF())));
        program()->setUniformValue(params_,
                                   QVector4D(s.sigma, s.inset ? 1.0f : 0.0f, aa, 0.0f));
    }

private:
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

    const std::string vertex_;

    const std::string fragment_;
    int matrix_{-1};
    int opacity_{-1};
    int shapeRect_{-1};
    int shapeRadiiH_{-1};
    int shapeRadiiV_{-1};
    int outlineRect_{-1};
    int outlineRadiiH_{-1};
    int outlineRadiiV_{-1};
    int clipRect_{-1};
    int clipRadiiH_{-1};
    int clipRadiiV_{-1};
    int colour_{-1};
    int params_{-1};
};

}  // namespace

const QSGGeometry::AttributeSet &shadowAttributes() {
    static const QSGGeometry::Attribute attributes[] = {
            QSGGeometry::Attribute::create(0, 2, GL_FLOAT, true),
            QSGGeometry::Attribute::create(1, 2, GL_FLOAT),
    };
    static const QSGGeometry::AttributeSet set = {2, sizeof(ShadowVertex), attributes};
    return set;
}

bool ShadowState::operator==(const ShadowState &o) const {
    return shape == o.shape && color == o.color && sigma == o.sigma && inset == o.inset &&
           outline == o.outline && clipped == o.clipped && clip == o.clip &&
           blend == o.blend;
}

QSGMaterialType *WebOSShadowMaterial::type() const {
    // A type of its own for the blended variant, so its ESSL 3.10 program is compiled once
    // and only the draws that asked to blend use it - see WebOSBlendMode.h.
    return blendModeIsAdvanced(state_.blend) ? &g_blendedType : &g_type;
}

QSGMaterialShader *WebOSShadowMaterial::createShader() const {
    return new Shader(blendModeIsAdvanced(state_.blend));
}

int WebOSShadowMaterial::compare(const QSGMaterial *other) const {
    const auto *o = static_cast<const WebOSShadowMaterial *>(other);
    if (state_ == o->state_) {
        return 0;
    }
    return this < o ? -1 : 1;
}

void WebOSShadowMaterial::setState(const ShadowState &state) {
    state_ = state;
    setFlag(Blending, true);
}

}  // namespace facebook::react::webos
