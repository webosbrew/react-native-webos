#include "WebOSImageMaterial.h"

#include <QtQuick/QSGTexture>

#include <cmath>

namespace facebook::react::webos {

namespace {

QSGMaterialType g_type;

// Nine taps in a 3x3 grid, spaced by the radius. A true Gaussian is separable and wants two
// passes through a render target, which from C++ means an FBO of our own; nine taps is what
// fits in one pass without one, and at the radii interfaces actually use - a scrim behind
// text, a de-emphasised backdrop - the difference is not visible. It is also a fixed cost
// per pixel however large the radius, which the CPU version was not.
//
// The weights are a 3x3 binomial kernel, which is the Gaussian a 3x3 grid can express.
constexpr char kVertexShader[] = R"(
attribute highp vec4 aVertex;
attribute highp vec2 aTexCoord;
uniform highp mat4 qt_Matrix;
varying highp vec2 vTexCoord;
void main() {
    gl_Position = qt_Matrix * aVertex;
    vTexCoord = aTexCoord;
}
)";

constexpr char kFragmentShader[] = R"(
uniform sampler2D uTexture;
uniform lowp float qt_Opacity;
uniform lowp vec4 uTint;
uniform lowp float uTintAmount;
uniform highp vec2 uBlurStep;
uniform lowp float uBlurAmount;
varying highp vec2 vTexCoord;

void main() {
    lowp vec4 colour;
    if (uBlurAmount < 0.5) {
        colour = texture2D(uTexture, vTexCoord);
    } else {
        colour = texture2D(uTexture, vTexCoord) * 0.25;
        colour += texture2D(uTexture, vTexCoord + vec2(-uBlurStep.x, 0.0)) * 0.125;
        colour += texture2D(uTexture, vTexCoord + vec2( uBlurStep.x, 0.0)) * 0.125;
        colour += texture2D(uTexture, vTexCoord + vec2(0.0, -uBlurStep.y)) * 0.125;
        colour += texture2D(uTexture, vTexCoord + vec2(0.0,  uBlurStep.y)) * 0.125;
        colour += texture2D(uTexture, vTexCoord + vec2(-uBlurStep.x, -uBlurStep.y)) * 0.0625;
        colour += texture2D(uTexture, vTexCoord + vec2( uBlurStep.x, -uBlurStep.y)) * 0.0625;
        colour += texture2D(uTexture, vTexCoord + vec2(-uBlurStep.x,  uBlurStep.y)) * 0.0625;
        colour += texture2D(uTexture, vTexCoord + vec2( uBlurStep.x,  uBlurStep.y)) * 0.0625;
    }

    // tintColor keeps the alpha and replaces the colour, which is what makes one white
    // icon usable at any colour. Premultiplied, because that is what the scene graph
    // expects of a texture material.
    if (uTintAmount > 0.5) {
        colour = vec4(uTint.rgb * colour.a * uTint.a, colour.a * uTint.a);
    }
    gl_FragColor = colour * qt_Opacity;
}
)";

class Shader : public QSGMaterialShader {
public:
    const char *vertexShader() const override { return kVertexShader; }
    const char *fragmentShader() const override { return kFragmentShader; }

    char const *const *attributeNames() const override {
        static char const *const names[] = {"aVertex", "aTexCoord", nullptr};
        return names;
    }

    void initialize() override {
        QSGMaterialShader::initialize();
        matrix_ = program()->uniformLocation("qt_Matrix");
        opacity_ = program()->uniformLocation("qt_Opacity");
        tint_ = program()->uniformLocation("uTint");
        tintAmount_ = program()->uniformLocation("uTintAmount");
        blurStep_ = program()->uniformLocation("uBlurStep");
        blurAmount_ = program()->uniformLocation("uBlurAmount");
        program()->setUniformValue("uTexture", 0);
    }

    void updateState(const RenderState &state, QSGMaterial *newMaterial,
                     QSGMaterial * /*oldMaterial*/) override {
        auto *material = static_cast<WebOSImageMaterial *>(newMaterial);
        if (state.isMatrixDirty()) {
            program()->setUniformValue(matrix_, state.combinedMatrix());
        }
        if (state.isOpacityDirty()) {
            program()->setUniformValue(opacity_, state.opacity());
        }

        const QColor tint = material->tint();
        const bool tinted = tint.isValid() && tint.alpha() != 0;
        program()->setUniformValue(tintAmount_, tinted ? 1.0f : 0.0f);
        if (tinted) {
            program()->setUniformValue(tint_, QVector4D(tint.redF(), tint.greenF(),
                                                        tint.blueF(), tint.alphaF()));
        }

        QSGTexture *texture = material->texture();
        const qreal radius = material->blurRadius();
        const bool blurred = radius > 0 && texture != nullptr && !texture->textureSize().isEmpty();
        program()->setUniformValue(blurAmount_, blurred ? 1.0f : 0.0f);
        if (blurred) {
            // The tap spacing, in texture coordinates. The grid is three taps wide, so a
            // radius of r wants them r apart to cover it.
            const QSize size = texture->textureSize();
            program()->setUniformValue(blurStep_,
                                       QVector2D(static_cast<float>(radius / size.width()),
                                                 static_cast<float>(radius / size.height())));
        }

        if (texture != nullptr) {
            texture->bind();
        }
    }

private:
    int matrix_{-1};
    int opacity_{-1};
    int tint_{-1};
    int tintAmount_{-1};
    int blurStep_{-1};
    int blurAmount_{-1};
};

}  // namespace

QSGMaterialType *WebOSImageMaterial::type() const {
    return &g_type;
}

QSGMaterialShader *WebOSImageMaterial::createShader() const {
    return new Shader();
}

// Ordering only has to be consistent, so that the renderer can batch materials that are
// actually the same. Texture first, because it is what most often differs.
int WebOSImageMaterial::compare(const QSGMaterial *other) const {
    const auto *o = static_cast<const WebOSImageMaterial *>(other);
    if (texture_ != o->texture_) {
        return texture_ < o->texture_ ? -1 : 1;
    }
    if (tint_ != o->tint_) {
        return tint_.rgba() < o->tint_.rgba() ? -1 : 1;
    }
    if (!qFuzzyCompare(blurRadius_ + 1, o->blurRadius_ + 1)) {
        return blurRadius_ < o->blurRadius_ ? -1 : 1;
    }
    return 0;
}

void WebOSImageMaterial::setTexture(QSGTexture *texture) {
    texture_ = texture;
    // Blurring reads outside a pixel, so the edge tap has to come back as the edge rather
    // than wrapping to the far side of the image.
    if (texture_ != nullptr) {
        texture_->setHorizontalWrapMode(QSGTexture::ClampToEdge);
        texture_->setVerticalWrapMode(QSGTexture::ClampToEdge);
        texture_->setFiltering(QSGTexture::Linear);
    }
    setFlag(Blending, true);
}

void WebOSImageMaterial::setTint(const QColor &tint) {
    tint_ = tint;
}

void WebOSImageMaterial::setBlurRadius(qreal radius) {
    blurRadius_ = std::max<qreal>(0, radius);
}

}  // namespace facebook::react::webos
