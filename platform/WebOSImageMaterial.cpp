#include "WebOSImageMaterial.h"

#include <QtQuick/QSGTexture>

namespace facebook::react::webos {

namespace {

QSGMaterialType g_type;
// The ESSL 3.10 variant, for draws that go through an advanced blend equation.
QSGMaterialType g_blendedType;

// This draws an image, optionally recoloured. The blur is not here: it is a separable
// Gaussian run into framebuffers of its own before this material ever binds - see
// WebOSBlurPass - and reaches this file as an ordinary texture. A material cannot blur
// well, because it only ever sees the pixels it was asked to produce.
// aLocal carries the position within the item. It cannot be read back off aVertex.xy,
// because the batch renderer rewrites vertex positions into root coordinates whenever it
// merges nodes into one draw call. Reading aVertex.xy works for exactly as long as every
// node is drawn on its own; the moment Qt merges several into one call it transforms their
// vertices into root coordinates, the distance field is evaluated somewhere else entirely,
// and the shape vanishes for every merged node while surviving on whichever one happened to
// be batched alone - most of the screen empty and one view perfect, which is a confusing
// thing to look at. Texture coordinates are passed through untouched, so the item-local
// position travels as an attribute of its own.
constexpr char kVertexShader[] = R"(
attribute highp vec4 aVertex;
attribute highp vec2 aTexCoord;
attribute highp vec2 aLocal;
uniform highp mat4 qt_Matrix;
varying highp vec2 vTexCoord;
varying highp vec2 vPos;
void main() {
    gl_Position = qt_Matrix * aVertex;
    vTexCoord = aTexCoord;
    vPos = aLocal;
}
)";

constexpr char kFragmentPrologue[] = R"(
uniform sampler2D uTexture;
uniform lowp float qt_Opacity;
uniform lowp vec4 uTint;
uniform lowp float uTintAmount;
uniform highp vec4 uSelfRect;
uniform highp vec4 uSelfRadiiH;
uniform highp vec4 uSelfRadiiV;
uniform highp vec4 uClipRect;
uniform highp vec4 uClipRadiiH;
uniform highp vec4 uClipRadiiV;
uniform highp float uAA;
uniform mediump mat4 uFilter;
uniform mediump vec4 uFilterOffset;
uniform lowp float uFilterAmount;
varying highp vec2 vTexCoord;
varying highp vec2 vPos;
)";

constexpr char kFragmentBody[] = R"(
void main() {
    lowp vec4 colour = texture2D(uTexture, vTexCoord);

    // tintColor keeps the alpha and replaces the colour, which is what makes one white
    // icon usable at any colour. Premultiplied, because that is what the scene graph
    // expects of a texture material.
    if (uTintAmount > 0.5) {
        colour = vec4(uTint.rgb * colour.a * uTint.a, colour.a * uTint.a);
    }
    // The filter is defined on straight alpha, so the colour is divided out and put back.
    // Doing it premultiplied would darken anything translucent towards black.
    if (uFilterAmount > 0.5) {
        mediump float a = max(colour.a, 0.0001);
        mediump vec4 straight = vec4(colour.rgb / a, colour.a);
        straight = clamp(uFilter * straight + uFilterOffset, 0.0, 1.0);
        colour = vec4(straight.rgb * straight.a, straight.a);
    }

    gl_FragColor = colour * qt_Opacity;

    // A width of zero means the mask is not in use. Multiplying the premultiplied result
    // by coverage cuts alpha and colour together, so a masked edge fades out instead of
    // darkening towards black.
    if (uSelfRect.z > 0.0) {
        gl_FragColor *= rrCoverage(vPos, uSelfRect, uSelfRadiiH, uSelfRadiiV, uAA);
    }
    if (uClipRect.z > 0.0) {
        gl_FragColor *= rrCoverage(vPos, uClipRect, uClipRadiiH, uClipRadiiV, uAA);
    }
}
)";

std::string buildFragment() {
    return std::string(kFragmentPrologue) + kRoundedRectGLSL + kFragmentBody;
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
        static char const *const names[] = {"aVertex", "aTexCoord", "aLocal", nullptr};
        return names;
    }

    void initialize() override {
        QSGMaterialShader::initialize();
        matrix_ = program()->uniformLocation("qt_Matrix");
        opacity_ = program()->uniformLocation("qt_Opacity");
        tint_ = program()->uniformLocation("uTint");
        tintAmount_ = program()->uniformLocation("uTintAmount");
        selfRect_ = program()->uniformLocation("uSelfRect");
        selfRadiiH_ = program()->uniformLocation("uSelfRadiiH");
        selfRadiiV_ = program()->uniformLocation("uSelfRadiiV");
        clipRect_ = program()->uniformLocation("uClipRect");
        clipRadiiH_ = program()->uniformLocation("uClipRadiiH");
        clipRadiiV_ = program()->uniformLocation("uClipRadiiV");
        aa_ = program()->uniformLocation("uAA");
        filter_ = program()->uniformLocation("uFilter");
        filterOffset_ = program()->uniformLocation("uFilterOffset");
        filterAmount_ = program()->uniformLocation("uFilterAmount");
        program()->setUniformValue("uTexture", 0);
    }

    void updateState(const RenderState &state, QSGMaterial *newMaterial,
                     QSGMaterial * /*oldMaterial*/) override {
        auto *material = static_cast<WebOSImageMaterial *>(newMaterial);

        applyBlendMode(material->blendMode());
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

        auto uploadMask = [&](int rect, int rh, int rv, bool active, const RoundedRect &m) {
            if (!active || m.isEmpty()) {
                program()->setUniformValue(rect, QVector4D(0, 0, 0, 0));
                return;
            }
            program()->setUniformValue(rect, QVector4D(m.x, m.y, m.width, m.height));
            program()->setUniformValue(rh, QVector4D(m.radiiH[0], m.radiiH[1], m.radiiH[2],
                                                     m.radiiH[3]));
            program()->setUniformValue(rv, QVector4D(m.radiiV[0], m.radiiV[1], m.radiiV[2],
                                                     m.radiiV[3]));
        };
        uploadMask(selfRect_, selfRadiiH_, selfRadiiV_, material->hasSelfMask(),
                   material->selfMask());
        uploadMask(clipRect_, clipRadiiH_, clipRadiiV_, material->hasClip(), material->clip());
        program()->setUniformValue(aa_, antialiasWidth(state));

        const ColorFilter &filter = material->colorFilter();
        program()->setUniformValue(filterAmount_, filter.isActive() ? 1.0f : 0.0f);
        if (filter.isActive()) {
            const float *m = filter.matrix();
            // Column-major for QMatrix4x4's constructor is the transpose of the row-major
            // layout here, so this is written out rather than memcpy'd.
            program()->setUniformValue(filter_,
                                       QMatrix4x4(m[0], m[1], m[2], m[3],
                                                  m[5], m[6], m[7], m[8],
                                                  m[10], m[11], m[12], m[13],
                                                  m[15], m[16], m[17], m[18]));
            program()->setUniformValue(filterOffset_,
                                       QVector4D(m[4], m[9], m[14], m[19]));
        }

        QSGTexture *texture = material->texture();
        if (texture != nullptr) {
            texture->bind();
        }
    }

private:
    // How wide one device pixel is, in the item coordinates the masks are measured in.
    // The combined matrix maps item coordinates to clip space and clip space spans the
    // viewport, so a matrix column scaled by half the viewport is the device-pixel length
    // of one item unit. Not fwidth(): derivatives are an extension on GLES 2.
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
    int tint_{-1};
    int tintAmount_{-1};
    int selfRect_{-1};
    int selfRadiiH_{-1};
    int selfRadiiV_{-1};
    int clipRect_{-1};
    int clipRadiiH_{-1};
    int clipRadiiV_{-1};
    int aa_{-1};
    int filter_{-1};
    int filterOffset_{-1};
    int filterAmount_{-1};
};

}  // namespace

const QSGGeometry::AttributeSet &maskedAttributes() {
    static const QSGGeometry::Attribute attributes[] = {
            QSGGeometry::Attribute::create(0, 2, GL_FLOAT, true),
            QSGGeometry::Attribute::create(1, 2, GL_FLOAT),
            QSGGeometry::Attribute::create(2, 2, GL_FLOAT),
    };
    static const QSGGeometry::AttributeSet set = {3, sizeof(MaskedVertex), attributes};
    return set;
}

QSGMaterialType *WebOSImageMaterial::type() const {
    // A type of its own for the blended variant, so its ESSL 3.10 program is compiled once
    // and only the draws that asked to blend use it - see WebOSBlendMode.h.
    return blendModeIsAdvanced(blend_) ? &g_blendedType : &g_type;
}

QSGMaterialShader *WebOSImageMaterial::createShader() const {
    return new Shader(blendModeIsAdvanced(blend_));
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
    if (filter_ != o->filter_) {
        return this < o ? -1 : 1;
    }
    if (selfMaskActive_ != o->selfMaskActive_ || clipActive_ != o->clipActive_ ||
        selfMask_ != o->selfMask_ || clip_ != o->clip_) {
        return this < o ? -1 : 1;
    }
    if (blend_ != o->blend_) {
        return blend_ < o->blend_ ? -1 : 1;
    }
    return 0;
}

WebOSImageMaterial::~WebOSImageMaterial() {
    delete ownedTexture_;
}

void WebOSImageMaterial::setOwnedTexture(QSGTexture *texture) {
    if (ownedTexture_ == texture) {
        return;
    }
    // The one being replaced goes now, on the render thread, while nothing is drawing:
    // setOwnedTexture is only ever called from updatePaintNode.
    delete ownedTexture_;
    ownedTexture_ = texture;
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

void WebOSImageMaterial::setColorFilter(const ColorFilter &filter) {
    filter_ = filter;
}

void WebOSImageMaterial::setTint(const QColor &tint) {
    tint_ = tint;
}

void WebOSImageMaterial::setSelfMask(bool active, const RoundedRect &shape) {
    selfMaskActive_ = active;
    selfMask_ = shape;
}

void WebOSImageMaterial::setClip(bool active, const RoundedRect &shape) {
    clipActive_ = active;
    clip_ = shape;
}

}  // namespace facebook::react::webos
