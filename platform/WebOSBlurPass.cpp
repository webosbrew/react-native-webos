#include "WebOSBlurPass.h"

#include <QtGui/QOpenGLContext>
#include <QtGui/QOpenGLFunctions>
#include <QtQuick/QQuickWindow>

#include <algorithm>
#include <cmath>

namespace facebook::react::webos {

namespace {

// The most bilinear taps one pass will use. Entry 0 is the centre; the rest are pairs,
// mirrored either side, so 16 entries reach 30 texels - a sigma of 10 at three sigma.
// Anything wider is handled by rendering smaller rather than by sampling more, which is
// both cheaper and what every real-time blur does.
constexpr int kMaxTaps = 16;
constexpr float kMaxSigma = 10.0f;

// React Native inherits its radius from Android's ScriptIntrinsicBlur, which is what the
// numbers in an app's stylesheet were chosen against. Its sigma is this.
float sigmaForRadius(qreal radius) {
    return 0.4f * static_cast<float>(radius) + 0.6f;
}

struct Kernel {
    int taps{1};
    float offsets[kMaxTaps]{};
    float weights[kMaxTaps]{};
};

// A Gaussian, folded into bilinear taps: each pair of neighbouring texels becomes one
// sample taken between them, weighted so the hardware's own interpolation does the
// addition. Half the samples for the same kernel, which is what makes 30 texels affordable.
Kernel gaussianKernel(float sigma) {
    Kernel kernel;
    if (sigma <= 0.0f) {
        kernel.weights[0] = 1.0f;
        return kernel;
    }

    const int n = std::clamp(static_cast<int>(std::ceil(sigma * 3.0f)), 1, (kMaxTaps - 1) * 2);
    float discrete[(kMaxTaps - 1) * 2 + 1]{};
    float total = 0.0f;
    for (int i = 0; i <= n; ++i) {
        discrete[i] = std::exp(-static_cast<float>(i * i) / (2.0f * sigma * sigma));
        total += (i == 0) ? discrete[i] : 2.0f * discrete[i];
    }
    for (int i = 0; i <= n; ++i) {
        discrete[i] /= total;
    }

    kernel.offsets[0] = 0.0f;
    kernel.weights[0] = discrete[0];
    kernel.taps = 1;
    for (int i = 1; i <= n && kernel.taps < kMaxTaps; i += 2) {
        const float w1 = discrete[i];
        const float w2 = (i + 1 <= n) ? discrete[i + 1] : 0.0f;
        const float w = w1 + w2;
        kernel.offsets[kernel.taps] =
                w > 0.0f ? (static_cast<float>(i) * w1 + static_cast<float>(i + 1) * w2) / w
                         : static_cast<float>(i);
        kernel.weights[kernel.taps] = w;
        ++kernel.taps;
    }
    return kernel;
}

// A full-target triangle strip in clipspace. The texture coordinate is derived from the
// position, so there is no vertex buffer to keep - four vertices go in as an attribute
// array each pass, which costs nothing next to the fragments.
constexpr char kVertexShader[] = R"(
attribute highp vec2 aPos;
varying highp vec2 vTexCoord;
void main() {
    vTexCoord = aPos * 0.5 + 0.5;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

// uSrcRect exists for the first pass only, where the source may be a region of a texture
// atlas rather than a texture of its own. Every later pass reads something this file drew,
// so it passes the whole 0..1 square.
constexpr char kFragmentShader[] = R"(
uniform sampler2D uTexture;
uniform highp vec2 uStep;
uniform highp vec4 uSrcRect;
uniform int uTaps;
uniform highp float uOffsets[16];
uniform highp float uWeights[16];
varying highp vec2 vTexCoord;

void main() {
    highp vec2 base = uSrcRect.xy + vTexCoord * uSrcRect.zw;
    lowp vec4 colour = texture2D(uTexture, base) * uWeights[0];
    for (int i = 1; i < 16; ++i) {
        if (i >= uTaps) {
            break;
        }
        highp vec2 offset = uStep * uOffsets[i];
        colour += texture2D(uTexture, base + offset) * uWeights[i];
        colour += texture2D(uTexture, base - offset) * uWeights[i];
    }
    gl_FragColor = colour;
}
)";

void setLinearClamp(GLuint texture) {
    QOpenGLFunctions *gl = QOpenGLContext::currentContext()->functions();
    gl->glBindTexture(GL_TEXTURE_2D, texture);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

}  // namespace

WebOSBlurPass::WebOSBlurPass() = default;

WebOSBlurPass::~WebOSBlurPass() = default;

void WebOSBlurPass::invalidate() {
    dirty_ = true;
}

bool WebOSBlurPass::ensureProgram() {
    if (program_ != nullptr) {
        return program_->isLinked();
    }
    // addShaderFromSourceCode, not the addCacheable... variant: that one arrived in Qt
    // 5.9 and is missing on webOS 4.4.2 and 4.10.0, and all it buys is a binary shader
    // cache for two shaders compiled once per process.
    program_ = std::make_unique<QOpenGLShaderProgram>();
    program_->addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader);
    program_->addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader);
    program_->bindAttributeLocation("aPos", 0);
    if (!program_->link()) {
        qWarning("blur: shader did not link: %s", qPrintable(program_->log()));
        return false;
    }
    uTexture_ = program_->uniformLocation("uTexture");
    uStep_ = program_->uniformLocation("uStep");
    uSrcRect_ = program_->uniformLocation("uSrcRect");
    uTaps_ = program_->uniformLocation("uTaps");
    uOffsets_ = program_->uniformLocation("uOffsets");
    uWeights_ = program_->uniformLocation("uWeights");
    return true;
}

void WebOSBlurPass::releaseTargets() {
    result_.reset();
    ping_.reset();
    pong_.reset();
}

bool WebOSBlurPass::ensureTargets(const QSize &size) {
    if (ping_ != nullptr && ping_->size() == size) {
        return true;
    }
    releaseTargets();

    // No depth or stencil attachment: this draws two triangles over the whole target with
    // no test of any kind. The TV's scene graph already warns that it has neither.
    QOpenGLFramebufferObjectFormat format;
    format.setAttachment(QOpenGLFramebufferObject::NoAttachment);
    format.setInternalTextureFormat(GL_RGBA);

    ping_ = std::make_unique<QOpenGLFramebufferObject>(size, format);
    pong_ = std::make_unique<QOpenGLFramebufferObject>(size, format);
    if (!ping_->isValid() || !pong_->isValid()) {
        qWarning("blur: could not create %dx%d framebuffers", size.width(), size.height());
        releaseTargets();
        return false;
    }
    setLinearClamp(ping_->texture());
    setLinearClamp(pong_->texture());
    return true;
}

QSGTexture *WebOSBlurPass::apply(QQuickWindow *window, QSGTexture *source, qreal radius) {
    if (window == nullptr || source == nullptr || radius <= 0) {
        releaseTargets();
        sourceTexture_ = nullptr;
        radius_ = -1;
        return nullptr;
    }

    const QSize sourceSize = source->textureSize();
    if (sourceSize.isEmpty()) {
        return nullptr;
    }

    const bool unchanged = !dirty_ && source == sourceTexture_ && sourceSize == sourceSize_ &&
                           qFuzzyCompare(radius + 1, radius_ + 1) && result_ != nullptr;
    if (unchanged) {
        return result_.get();
    }

    if (QOpenGLContext::currentContext() == nullptr || !ensureProgram()) {
        return nullptr;
    }

    // Beyond a sigma of ten the kernel is widened by rendering smaller rather than by
    // taking more samples. Halving the target halves the sigma it has to express, and the
    // result is drawn back through a linear filter - which is itself a blur, so the error
    // goes the right way.
    float sigma = sigmaForRadius(radius);
    int scale = 1;
    while (sigma / static_cast<float>(scale) > kMaxSigma && scale < 4) {
        scale *= 2;
    }
    const QSize targetSize(std::max(1, sourceSize.width() / scale),
                           std::max(1, sourceSize.height() / scale));
    sigma /= static_cast<float>(scale);

    if (!ensureTargets(targetSize)) {
        return nullptr;
    }

    QOpenGLFunctions *gl = QOpenGLContext::currentContext()->functions();
    GLint previousFbo = 0;
    gl->glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);

    // Everything about the GL state here is set explicitly and restored below, because
    // this runs in the middle of the scene graph's own use of the same context.
    GLboolean wasBlend = gl->glIsEnabled(GL_BLEND);
    GLboolean wasDepth = gl->glIsEnabled(GL_DEPTH_TEST);
    GLboolean wasScissor = gl->glIsEnabled(GL_SCISSOR_TEST);
    gl->glDisable(GL_BLEND);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_SCISSOR_TEST);

    static const GLfloat quad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};

    program_->bind();
    program_->setUniformValue(uTexture_, 0);
    program_->enableAttributeArray(0);
    program_->setAttributeArray(0, quad, 2);
    gl->glActiveTexture(GL_TEXTURE0);

    const Kernel kernel = gaussianKernel(sigma);
    const Kernel copy = gaussianKernel(0.0f);

    // Pass 1 copies the source into a target of our own, at the scale the blur will run
    // at. It is also the only pass that has to know about atlases, and having it means
    // every later pass reads a texture whose whole area is ours.
    auto draw = [&](QOpenGLFramebufferObject *target, const Kernel &k, const QVector2D &step,
                    const QVector4D &rect) {
        target->bind();
        gl->glViewport(0, 0, target->width(), target->height());
        program_->setUniformValue(uStep_, step);
        program_->setUniformValue(uSrcRect_, rect);
        program_->setUniformValue(uTaps_, k.taps);
        program_->setUniformValueArray(uOffsets_, k.offsets, kMaxTaps, 1);
        program_->setUniformValueArray(uWeights_, k.weights, kMaxTaps, 1);
        gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        target->release();
    };

    const QRectF sub = source->normalizedTextureSubRect();
    source->bind();
    draw(ping_.get(), copy, QVector2D(0, 0),
         QVector4D(sub.x(), sub.y(), sub.width(), sub.height()));

    const QVector4D whole(0, 0, 1, 1);
    const float texelX = 1.0f / static_cast<float>(targetSize.width());
    const float texelY = 1.0f / static_cast<float>(targetSize.height());

    gl->glBindTexture(GL_TEXTURE_2D, ping_->texture());
    draw(pong_.get(), kernel, QVector2D(texelX, 0.0f), whole);

    gl->glBindTexture(GL_TEXTURE_2D, pong_->texture());
    draw(ping_.get(), kernel, QVector2D(0.0f, texelY), whole);

    program_->disableAttributeArray(0);
    program_->release();

    if (wasBlend) {
        gl->glEnable(GL_BLEND);
    }
    if (wasDepth) {
        gl->glEnable(GL_DEPTH_TEST);
    }
    if (wasScissor) {
        gl->glEnable(GL_SCISSOR_TEST);
    }
    gl->glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));

    // Not TextureOwnsGLTexture: the framebuffer object owns it, and outlives this.
    result_.reset(window->createTextureFromId(ping_->texture(), ping_->size(),
                                              QQuickWindow::TextureHasAlphaChannel));
    sourceTexture_ = source;
    sourceSize_ = sourceSize;
    radius_ = radius;
    dirty_ = false;
    return result_.get();
}

}  // namespace facebook::react::webos
