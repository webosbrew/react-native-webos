#include "WebOSBlendMode.h"

#include <QtCore/QByteArray>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>
#include <QtGui/QOpenGLContext>
#include "WebOSGL.h"

namespace facebook::react::webos {

namespace {

// KHR_blend_equation_advanced. Spelled out rather than included: the extension header is
// not on the sysroot this cross-compiles against, and these are stable numbers. The gaps
// at 0x929D and 0x929F are in the spec - they are the two NV equations KHR left out.
constexpr unsigned kMultiply = 0x9294;
constexpr unsigned kScreen = 0x9295;
constexpr unsigned kOverlay = 0x9296;
constexpr unsigned kDarken = 0x9297;
constexpr unsigned kLighten = 0x9298;
constexpr unsigned kColorDodge = 0x9299;
constexpr unsigned kColorBurn = 0x929A;
constexpr unsigned kHardLight = 0x929B;
constexpr unsigned kSoftLight = 0x929C;
constexpr unsigned kDifference = 0x929E;
constexpr unsigned kExclusion = 0x92A0;
constexpr unsigned kHslHue = 0x92AD;
constexpr unsigned kHslSaturation = 0x92AE;
constexpr unsigned kHslColor = 0x92AF;
constexpr unsigned kHslLuminosity = 0x92B0;

constexpr unsigned kFuncAdd = 0x8006;
constexpr unsigned kOne = 1;
constexpr unsigned kOneMinusSrcAlpha = 0x0303;

// The equation for a mode, or zero when it is not one of the fifteen.
unsigned equationFor(BlendMode mode) {
    switch (mode) {
        case BlendMode::Multiply: return kMultiply;
        case BlendMode::Screen: return kScreen;
        case BlendMode::Overlay: return kOverlay;
        case BlendMode::Darken: return kDarken;
        case BlendMode::Lighten: return kLighten;
        case BlendMode::ColorDodge: return kColorDodge;
        case BlendMode::ColorBurn: return kColorBurn;
        case BlendMode::HardLight: return kHardLight;
        case BlendMode::SoftLight: return kSoftLight;
        case BlendMode::Difference: return kDifference;
        case BlendMode::Exclusion: return kExclusion;
        case BlendMode::Hue: return kHslHue;
        case BlendMode::Saturation: return kHslSaturation;
        case BlendMode::Color: return kHslColor;
        case BlendMode::Luminosity: return kHslLuminosity;
        case BlendMode::Normal:
        case BlendMode::PlusLighter:
            return 0;
    }
    return 0;
}

// Whether anything was applied, so that reset does nothing in the ordinary case - which is
// almost every batch, and this is called once per shader switch.
bool applied = false;

}  // namespace

bool advancedBlendingAvailable() {
    // Cached against the context it was asked about: a scene graph can lose its context and
    // build another with different capabilities, and a stale yes would draw nothing.
    static const QOpenGLContext *asked = nullptr;
    static bool answer = false;
    auto *context = QOpenGLContext::currentContext();
    if (context == nullptr) {
        return false;
    }
    if (context != asked) {
        asked = context;
        answer = context->hasExtension(QByteArrayLiteral("GL_KHR_blend_equation_advanced"));
    }
    return answer;
}

bool blendModeIsActive(BlendMode mode) {
    if (mode == BlendMode::Normal) {
        return false;
    }
    if (mode == BlendMode::PlusLighter) {
        // Additive, which every GL has had since the beginning.
        return true;
    }
    return equationFor(mode) != 0 && advancedBlendingAvailable();
}

void applyBlendMode(BlendMode mode) {
    if (!blendModeIsActive(mode)) {
        return;
    }
    auto *context = QOpenGLContext::currentContext();
    if (context == nullptr) {
        return;
    }
    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        return;
    }
    if (mode == BlendMode::PlusLighter) {
        // Source plus destination, clamped. Both are premultiplied already, so the source
        // needs no alpha factor of its own.
        gl->BlendFunc(kOne, kOne);
    } else {
        // An advanced equation ignores glBlendFunc entirely - the equation is the whole
        // formula - so the func Qt set for the pass can stay where it is.
        gl->BlendEquation(equationFor(mode));
    }
    applied = true;
}

void resetBlendMode() {
    if (!applied) {
        return;
    }
    applied = false;
    auto *context = QOpenGLContext::currentContext();
    if (context == nullptr) {
        return;
    }
    const gl::Functions *gl = gl::functions();
    if (gl == nullptr) {
        return;
    }
    // Back to what Qt's batch renderer set at the top of the pass. Both are put back
    // whichever one was changed: which mode was applied is not worth remembering, and
    // setting a value that is already current costs nothing the driver notices.
    gl->BlendEquation(kFuncAdd);
    gl->BlendFunc(kOne, kOneMinusSrcAlpha);
}

bool blendModeIsAdvanced(BlendMode mode) {
    return equationFor(mode) != 0 && advancedBlendingAvailable();
}

namespace {

// A whole-word replacement, so that `varying` inside an identifier or a comment is left
// alone. QRegularExpression rather than a hand-rolled scan because the word boundaries are
// exactly what \b means and getting them wrong here produces a shader that does not compile
// with an error message pointing at the wrong line.
QString replaceWord(QString source, const QString &word, const QString &with) {
    return source.replace(QRegularExpression(QStringLiteral("\\b") + word +
                                             QStringLiteral("\\b")),
                          with);
}

const char *kVersionAndExtension =
        "#version 310 es\n"
        // require, not enable: this shader is only built when the extension is there, and a
        // silent downgrade would be the empty swatches all over again.
        "#extension GL_KHR_blend_equation_advanced : require\n";

}  // namespace

std::string es310VertexShader(const char *essl100) {
    QString source = QString::fromLatin1(essl100);
    source = replaceWord(std::move(source), QStringLiteral("attribute"), QStringLiteral("in"));
    source = replaceWord(std::move(source), QStringLiteral("varying"), QStringLiteral("out"));
    return (QString::fromLatin1(kVersionAndExtension) + source).toStdString();
}

std::string es310FragmentShader(const std::string &essl100) {
    QString source = QString::fromStdString(essl100);
    source = replaceWord(std::move(source), QStringLiteral("varying"), QStringLiteral("in"));
    source = replaceWord(std::move(source), QStringLiteral("texture2D"),
                         QStringLiteral("texture"));
    source = replaceWord(std::move(source), QStringLiteral("gl_FragColor"),
                         QStringLiteral("rnFragColor"));

    // ESSL 3 has no default float precision in a fragment shader - 1.00 did not either, but
    // these shaders lean on `highp` per declaration and a redeclared default is legal, so
    // stating it costs nothing and removes the one way this translation could fail to
    // compile on a driver stricter than the one it was written against.
    return (QString::fromLatin1(kVersionAndExtension) +
            QStringLiteral("precision highp float;\n"
                           "precision highp int;\n"
                           // What consents to the blend. all_equations rather than the one
                           // mode in hand because this shader is shared by every advanced
                           // mode - the equation is a uniform of the pipeline, not of the
                           // program.
                           "layout(blend_support_all_equations) out;\n"
                           "out highp vec4 rnFragColor;\n") +
            source)
            .toStdString();
}

const char *blendModeName(BlendMode mode) {
    switch (mode) {
        case BlendMode::Normal: return "normal";
        case BlendMode::Multiply: return "multiply";
        case BlendMode::Screen: return "screen";
        case BlendMode::Overlay: return "overlay";
        case BlendMode::Darken: return "darken";
        case BlendMode::Lighten: return "lighten";
        case BlendMode::ColorDodge: return "color-dodge";
        case BlendMode::ColorBurn: return "color-burn";
        case BlendMode::HardLight: return "hard-light";
        case BlendMode::SoftLight: return "soft-light";
        case BlendMode::Difference: return "difference";
        case BlendMode::Exclusion: return "exclusion";
        case BlendMode::Hue: return "hue";
        case BlendMode::Saturation: return "saturation";
        case BlendMode::Color: return "color";
        case BlendMode::Luminosity: return "luminosity";
        case BlendMode::PlusLighter: return "plus-lighter";
    }
    return "?";
}

}  // namespace facebook::react::webos
