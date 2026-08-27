#include "WebOSImageMaterial.h"

#include <QtQuick/QSGTexture>

namespace facebook::react::webos {

namespace {

QSGMaterialType g_type;

// This draws an image, optionally recoloured. The blur is not here: it is a separable
// Gaussian run into framebuffers of its own before this material ever binds - see
// WebOSBlurPass - and reaches this file as an ordinary texture. A material cannot blur
// well, because it only ever sees the pixels it was asked to produce.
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
varying highp vec2 vTexCoord;

void main() {
    lowp vec4 colour = texture2D(uTexture, vTexCoord);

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
        if (texture != nullptr) {
            texture->bind();
        }
    }

private:
    int matrix_{-1};
    int opacity_{-1};
    int tint_{-1};
    int tintAmount_{-1};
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
    return 0;
}

void WebOSImageMaterial::setTexture(QSGTexture *texture) {
    texture_ = texture;
    // Edge taps come back as the edge rather than wrapping to the far side of the image:
    // the blur pass reads outside the texture, and so does any filtering at the seam.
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

}  // namespace facebook::react::webos
