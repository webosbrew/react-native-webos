#include "WebOSGradientMaterial.h"

#include <QtGui/QVector2D>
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
uniform sampler2D uRamp;
uniform highp vec4 uShapeRect;
uniform highp vec4 uShapeRadiiH;
uniform highp vec4 uShapeRadiiV;
uniform highp vec4 uClipRect;
uniform highp vec4 uClipRadiiH;
uniform highp vec4 uClipRadiiV;
uniform highp vec4 uGeometry;
uniform highp vec4 uParams;   // kind, aa, unused, unused
uniform lowp float qt_Opacity;
varying highp vec2 vPos;
)";

constexpr char kFragmentBody[] = R"(
void main() {
    highp float aa = uParams.y;

    highp float t;
    if (uParams.x < 0.5) {
        // Linear: the direction is already divided by the gradient line's length, so a
        // single dot product gives the position along it.
        t = dot(vPos - uGeometry.xy, uGeometry.zw);
    } else {
        // Radial: distance from the centre in units of the two radii, which makes an
        // ellipse a circle.
        highp vec2 d = (vPos - uGeometry.xy) / max(uGeometry.zw, vec2(0.0001, 0.0001));
        t = length(d);
    }

    // The ramp is premultiplied, which is also how CSS says to interpolate a gradient
    // whose stops differ in alpha.
    lowp vec4 colour = texture2D(uRamp, vec2(clamp(t, 0.0, 1.0), 0.5));

    colour *= rrCoverage(vPos, uShapeRect, uShapeRadiiH, uShapeRadiiV, aa);
    gl_FragColor = colour * qt_Opacity;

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
        clipRect_ = program()->uniformLocation("uClipRect");
        clipRadiiH_ = program()->uniformLocation("uClipRadiiH");
        clipRadiiV_ = program()->uniformLocation("uClipRadiiV");
        geometry_ = program()->uniformLocation("uGeometry");
        params_ = program()->uniformLocation("uParams");
        program()->setUniformValue("uRamp", 0);
    }

    void updateState(const RenderState &renderState, QSGMaterial *newMaterial,
                     QSGMaterial * /*oldMaterial*/) override {
        auto *material = static_cast<WebOSGradientMaterial *>(newMaterial);
        const GradientState &s = material->state();

        applyBlendMode(s.blend);

        program()->setUniformValue(matrix_, renderState.combinedMatrix());
        program()->setUniformValue(opacity_, renderState.opacity());

        program()->setUniformValue(shapeRect_, QVector4D(s.shape.x, s.shape.y, s.shape.width,
                                                         s.shape.height));
        setRadii(program(), shapeRadiiH_, shapeRadiiV_, s.shape);
        if (s.clipped && !s.clip.isEmpty()) {
            program()->setUniformValue(clipRect_, QVector4D(s.clip.x, s.clip.y, s.clip.width,
                                                            s.clip.height));
            setRadii(program(), clipRadiiH_, clipRadiiV_, s.clip);
        } else {
            program()->setUniformValue(clipRect_, QVector4D(0, 0, 0, 0));
        }
        program()->setUniformValue(geometry_, s.geometry);
        program()->setUniformValue(
                params_, QVector4D(s.kind == GradientState::Kind::Radial ? 1.0f : 0.0f,
                                   antialiasWidth(renderState), 0.0f, 0.0f));

        if (QSGTexture *ramp = material->ramp()) {
            ramp->bind();
        }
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
    int clipRect_{-1};
    int clipRadiiH_{-1};
    int clipRadiiV_{-1};
    int geometry_{-1};
    int params_{-1};
};

}  // namespace

bool GradientState::operator==(const GradientState &o) const {
    return kind == o.kind && geometry == o.geometry && shape == o.shape &&
           clipped == o.clipped && clip == o.clip && blend == o.blend;
}

QSGMaterialType *WebOSGradientMaterial::type() const {
    // A type of its own for the blended variant, so its ESSL 3.10 program is compiled once
    // and only the draws that asked to blend use it - see WebOSBlendMode.h.
    return blendModeIsAdvanced(state_.blend) ? &g_blendedType : &g_type;
}

QSGMaterialShader *WebOSGradientMaterial::createShader() const {
    return new Shader(blendModeIsAdvanced(state_.blend));
}

int WebOSGradientMaterial::compare(const QSGMaterial *other) const {
    const auto *o = static_cast<const WebOSGradientMaterial *>(other);
    if (ramp_ == o->ramp_ && state_ == o->state_) {
        return 0;
    }
    return this < o ? -1 : 1;
}

void WebOSGradientMaterial::setState(const GradientState &state) {
    state_ = state;
    setFlag(Blending, true);
}

// The one place a ramp is freed. Reached from the scene graph's own node teardown, which
// runs on the render thread with the context current, so glDeleteTextures actually fires.
WebOSGradientMaterial::~WebOSGradientMaterial() {
    delete ramp_;
}

void WebOSGradientMaterial::setOwnedRamp(QSGTexture *ramp) {
    if (ramp_ == ramp) {
        return;
    }
    // Only ever called from updatePaintNode - render thread, context current - so the old
    // ramp can go here rather than being queued. See the header for why it may not go
    // anywhere else.
    delete ramp_;
    ramp_ = ramp;
    if (ramp_ != nullptr) {
        // Clamped, because t is clamped: past either end of the ramp a gradient continues
        // with its first or last colour rather than wrapping round to the other one.
        ramp_->setHorizontalWrapMode(QSGTexture::ClampToEdge);
        ramp_->setVerticalWrapMode(QSGTexture::ClampToEdge);
        ramp_->setFiltering(QSGTexture::Linear);
    }
    setFlag(Blending, true);
}

}  // namespace facebook::react::webos
