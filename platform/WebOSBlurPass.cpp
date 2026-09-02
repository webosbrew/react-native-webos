#include "WebOSBlurPass.h"

#include <QtGui/QOpenGLContext>
#include "WebOSGL.h"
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

// When may the blur run at half resolution? Three constants and not one, because the
// error of a downsampled blur is not a function of any single quantity - measured on
// uh6100 against the full-resolution output of the same pass (issue #66).
//
// kMinResultRadius is the floor on the radius left AFTER the reduction, which is what
// decides whether the kernel is still wide enough to hide the resampling. The knee is
// content dependent: photographic material is still clean at a resulting radius of about
// 2.1, hard-edged UI - flat fills, one-pixel borders, text - only at about 3.5. The
// stricter of the two governs, because the pass is handed a texture and not a genre; it
// has no way to know which it is looking at, and being wrong on UI content shows as edge
// crawl rather than as a slightly soft photograph. 4 measures a worst hard-edged cell of
// 0.56 MAE / 4.0 p99, finer than the 1.45 MAE that a one-step change of `blurRadius`
// produces - so the reduction is below the granularity of the control that asked for it.
//
// kMinTargetShortSide is a floor on the reduced target's smaller dimension, and it is
// load bearing on its own: error tracks the target's absolute size, not the source's and
// not the resulting radius. At a resulting radius of 4 the same blur measures 0.29 MAE
// into 640x480, 0.77 into 160x120, 1.10 into 80x60, 1.80 into 40x30 and 3.4-7.2 into
// 20x15. Without this an 80x60 image at radius 32 would satisfy the radius floor at scale
// 8 and measure 9.69 MAE. The short side is the metric because it is the one that runs
// out first.
//
// kMaxDownsampleScale is a ceiling, and it exists because the error does not track the
// resulting radius alone: at every resulting radius a larger scale measures worse, and
// with the single strided reduction this pass does, scale 4 has a floor of about 3 MAE on
// hard edges no matter how large the radius - the detail is gone by then and no amount of
// blur puts it back. A repeated halve-and-blur chain would not have that floor, but it is
// not what this is. The ceiling costs little: on uh6100 at 1920x1080 the first halving
// returns about 60 ms of the ~76 ms a full-resolution radius-8 blur spends, the second
// about 16 ms, and the third nothing measurable.
constexpr int kMinResultRadius = 4;
constexpr int kMinTargetShortSide = 64;
constexpr int kMaxDownsampleScale = 2;

// Past this the kernel no longer fits in kMaxTaps and gaussianKernel truncates it, which
// is a worse artefact than resampling: a truncated Gaussian is narrower than the radius
// asked for and visibly boxy at its edge. So a sigma over kMaxSigma may reduce beyond
// kMaxDownsampleScale, quality ceiling or not - the alternative is not a better picture,
// it is a blur of the wrong width. This only engages above radius ~48.
//
// It overrides kMinTargetShortSide as well, which is worth saying out loud because it is
// the one place a target may end up smaller than the floor above allows: a 128x128 source
// at radius 60 lands on 32x32. That is tolerated rather than measured, on the argument
// that a radius that large against an image that small is a flat wash whichever way it is
// computed - the kernel is already wider than the picture. It is also exactly what the
// code did before this change, whose loop had no notion of size at all, so nothing
// regresses here. If it ever needs to be right rather than merely unchanged, the fix is a
// chained halve-and-blur, which has no tap budget to run out of.
constexpr int kMaxTapBudgetScale = 4;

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

// Filtering and wrapping for whatever is bound to GL_TEXTURE_2D on the active unit.
// Split out from setLinearClamp because the source of the first pass is bound by
// QSGTexture::bind() rather than by us, and there is no texture id to bind again.
void setLinearClampOnBound() {
    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        return;
    }
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void setLinearClamp(GLuint texture) {
    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        return;
    }
    gl->BindTexture(GL_TEXTURE_2D, texture);
    setLinearClampOnBound();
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

    // The kernel is widened by rendering smaller rather than by taking more samples.
    // Halving the target halves the sigma it has to express, and the result is drawn back
    // through a linear filter - which is itself a blur, so the error goes the right way.
    //
    // The question is asked one halving at a time - "may I halve once more?" - because
    // all three constraints are about what the reduction would leave, not about what was
    // asked for. Reading it as a loop over scale is the point: each iteration is a
    // separate decision with the same three tests.
    float sigma = sigmaForRadius(radius);
    int scale = 1;
    while (scale < kMaxDownsampleScale &&
           radius / static_cast<qreal>(scale * 2) >= kMinResultRadius &&
           std::min(sourceSize.width(), sourceSize.height()) / (scale * 2) >=
                   kMinTargetShortSide) {
        scale *= 2;
    }
    // ...and then the tap budget, which is not a quality judgement but an arithmetic
    // limit, and so overrides the ceiling above.
    while (sigma / static_cast<float>(scale) > kMaxSigma && scale < kMaxTapBudgetScale) {
        scale *= 2;
    }
    const QSize targetSize(std::max(1, sourceSize.width() / scale),
                           std::max(1, sourceSize.height() / scale));
    sigma /= static_cast<float>(scale);

    if (!ensureTargets(targetSize)) {
        return nullptr;
    }

    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        return nullptr;
    }
    GLint previousFbo = 0;
    gl->GetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);

    // Everything about the GL state here is set explicitly and restored below, because
    // this runs in the middle of the scene graph's own use of the same context.
    GLboolean wasBlend = gl->IsEnabled(GL_BLEND);
    GLboolean wasDepth = gl->IsEnabled(GL_DEPTH_TEST);
    GLboolean wasScissor = gl->IsEnabled(GL_SCISSOR_TEST);
    gl->Disable(GL_BLEND);
    gl->Disable(GL_DEPTH_TEST);
    gl->Disable(GL_SCISSOR_TEST);

    static const GLfloat quad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};

    program_->bind();
    program_->setUniformValue(uTexture_, 0);
    program_->enableAttributeArray(0);
    program_->setAttributeArray(0, quad, 2);
    gl->ActiveTexture(GL_TEXTURE0);

    const Kernel kernel = gaussianKernel(sigma);
    const Kernel copy = gaussianKernel(0.0f);

    // Pass 1 copies the source into a target of our own, at the scale the blur will run
    // at. It is also the only pass that has to know about atlases, and having it means
    // every later pass reads a texture whose whole area is ours.
    auto draw = [&](QOpenGLFramebufferObject *target, const Kernel &k, const QVector2D &step,
                    const QVector4D &rect) {
        target->bind();
        gl->Viewport(0, 0, target->width(), target->height());
        program_->setUniformValue(uStep_, step);
        program_->setUniformValue(uSrcRect_, rect);
        program_->setUniformValue(uTaps_, k.taps);
        program_->setUniformValueArray(uOffsets_, k.offsets, kMaxTaps, 1);
        program_->setUniformValueArray(uWeights_, k.weights, kMaxTaps, 1);
        gl->DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        target->release();
    };

    const QRectF sub = source->normalizedTextureSubRect();
    source->bind();
    // QSGTexture::bind() leaves the minification filter at GL_NEAREST unless the scene
    // graph happened to want otherwise, and the first pass above is the one that reduces
    // resolution - so without this the reduction point-samples, throwing away every texel
    // it does not land on. That is not residual blur, it is aliasing: it measured a flat
    // ~10 MAE at every radius and every scale, unmoved by making the blur wider, and it
    // has been shipping at radius >= 24 where the old rule already reduced. Setting
    // GL_LINEAR turns the reduction into a 2x2 box, which is free - the hardware does it -
    // and removes about 95% of the error: at radius 8, scale 2, on the worst hard-edged UI
    // content, 10.61 MAE / 27.0 p99 becomes 0.56 / 4.0. Every constant above is measured
    // with this in place and none of them hold without it.
    setLinearClampOnBound();
    draw(ping_.get(), copy, QVector2D(0, 0),
         QVector4D(sub.x(), sub.y(), sub.width(), sub.height()));

    const QVector4D whole(0, 0, 1, 1);
    const float texelX = 1.0f / static_cast<float>(targetSize.width());
    const float texelY = 1.0f / static_cast<float>(targetSize.height());

    gl->BindTexture(GL_TEXTURE_2D, ping_->texture());
    draw(pong_.get(), kernel, QVector2D(texelX, 0.0f), whole);

    gl->BindTexture(GL_TEXTURE_2D, pong_->texture());
    draw(ping_.get(), kernel, QVector2D(0.0f, texelY), whole);

    program_->disableAttributeArray(0);
    program_->release();

    if (wasBlend) {
        gl->Enable(GL_BLEND);
    }
    if (wasDepth) {
        gl->Enable(GL_DEPTH_TEST);
    }
    if (wasScissor) {
        gl->Enable(GL_SCISSOR_TEST);
    }
    gl->BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));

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
