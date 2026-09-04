/*
 * A separable Gaussian blur, run into framebuffer objects of our own.
 *
 * A blur is separable: blurring horizontally and then vertically gives the same answer as
 * one two-dimensional pass, for 2N samples instead of N^2. That is the only way to reach
 * the radii React Native allows - `blurRadius` goes to 25, which is a sigma of about 10
 * and a kernel 60 pixels wide - and it needs somewhere to put the intermediate result.
 * Hence an FBO: the scene graph will not give a material one, because a material is a
 * fragment shader over the pixels it was asked for and nothing else.
 *
 * This runs inside updatePaintNode, which is the one place in a QQuickItem where the
 * scene graph's OpenGL context is current and no frame is being recorded. Passes happen
 * only when the image or the radius has actually changed - the result is a texture that
 * is then sampled like any other, so a blurred image that is merely being re-rendered
 * costs exactly what an unblurred one costs.
 *
 * WHAT THIS REPLACED, because the cheaper thing looks reasonable until it is driven. The
 * first version was nine taps in a 3x3 binomial grid in a single pass, on the argument that
 * a render target was more machinery than the effect was worth. Driving RNTester on the
 * television settled it: at `blurRadius={5}` nine taps are fine, and from 10 upward they
 * stop blurring and start GHOSTING - the taps are spaced by the radius, so at a large one
 * they sample nine places far enough apart to read as nine copies of the image rather than
 * as one smeared one, and RNTester's zigzag comes out as several zigzags. No weighting
 * fixes an undersampled kernel. RNTester's Blur Radius row - 0, 5, 10, 15, 20, 25 side by
 * side, which has to be smooth and monotonic with no repeated copies at any radius - is the
 * check, and `--grab` on the host target gives the same ladder without a television.
 *
 * WHAT DOWNSAMPLING CANNOT REACH, so that nobody tunes the constants in the .cpp expecting
 * it to. On a uh6100 at 1920x1080 there is a fixed ~34 ms per frame for merely RUNNING the
 * pass, independent of how big the blur target is: a control rendering at 30 fps drops to
 * 15 even at scale 16, where the target is 120x67, so the best a 1080p radius-8 blur can
 * reach is ~83 ms a frame against that control's 33. Probably render-target switching on a
 * tiled GPU, and it is #70.
 */
#pragma once

#include <QtCore/QSize>
#include <QtGui/QOpenGLFramebufferObject>
#include <QtGui/QOpenGLShaderProgram>
#include <QtQuick/QSGTexture>

#include <memory>

QT_FORWARD_DECLARE_CLASS(QQuickWindow)

namespace facebook::react::webos {

class WebOSBlurPass {
public:
    WebOSBlurPass();
    ~WebOSBlurPass();

    WebOSBlurPass(const WebOSBlurPass &) = delete;
    WebOSBlurPass &operator=(const WebOSBlurPass &) = delete;

    // The blurred form of `source`, or nullptr if there is nothing to do - no radius, no
    // source, or the GL context is not what was expected. The returned texture belongs to
    // this object and stays valid until the next call to apply() or invalidate().
    //
    // Must be called with the scene graph's OpenGL context current.
    QSGTexture *apply(QQuickWindow *window, QSGTexture *source, qreal radius);

    // Say that the source pixels changed even though the pointer did not. Cheap; the next
    // apply() redraws.
    void invalidate();

private:
    bool ensureProgram();
    bool ensureTargets(const QSize &size);
    void releaseTargets();

    std::unique_ptr<QOpenGLShaderProgram> program_;
    std::unique_ptr<QOpenGLFramebufferObject> ping_;
    std::unique_ptr<QOpenGLFramebufferObject> pong_;
    std::unique_ptr<QSGTexture> result_;

    // What the cached result was made from. A blur is expensive and its inputs rarely
    // change, so this is what keeps it off the per-frame path.
    QSGTexture *sourceTexture_{nullptr};
    QSize sourceSize_;
    qreal radius_{-1};
    bool dirty_{true};

    int uTexture_{-1};
    int uStep_{-1};
    int uSrcRect_{-1};
    int uTaps_{-1};
    int uOffsets_{-1};
    int uWeights_{-1};
};

}  // namespace facebook::react::webos
