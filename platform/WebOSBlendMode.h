/*
 * mixBlendMode, as fixed-function blend equations.
 *
 * CSS gives seventeen ways to composite an element against what is behind it, and the hard
 * part has always been the "what is behind it": a blend mode needs the destination pixel,
 * and a fragment shader cannot ordinarily read the framebuffer it is writing to. The usual
 * answer is to render the subtree to its own texture and blend that - which needs QSGLayer,
 * private Qt API this port does not use: the firmware does export it, but private symbols
 * are not ABI-stable across the Qt versions televisions ship, and compiling against public
 * API alone is the whole reason one binary runs on all of them. The other route that looks
 * open, fixed-function blending, covers six of the seventeen modes on paper and none of
 * them in practice - QSGMaterial::Flag has exactly one blending control, `Blending`, on or
 * off, with no public way to ask for an equation.
 *
 * The television made that unnecessary. Asking the up7560 what its GL can do (RN_WEBOS_GL=1
 * or -p glLog=1, see CrashHandler.cpp) answered ARM / Mali-G52 / OpenGL ES 3.2, with
 * GL_EXT_shader_framebuffer_fetch NO but GL_ARM_shader_framebuffer_fetch yes - and above
 * that line, better than either of them, KHR_blend_equation_advanced with its coherent
 * variant, which is what means overlapping draws need no barrier between them:
 * the Photoshop blend set as BLEND EQUATIONS, evaluated by the blending hardware after the
 * shader has run. Fifteen of the seventeen modes are one glBlendEquation call. `normal` is
 * what everything already does, and `plus-lighter` is glBlendFunc(GL_ONE, GL_ONE). Nothing
 * reads the destination, nothing is rendered twice, and the cost is a state change.
 *
 * The extension assumes a premultiplied source and uncorrelated overlap, which is exactly
 * how Qt's scene graph composites already - so no colour has to be converted on the way in.
 *
 * WHY THE STATE DOES NOT LEAK. This was the objection that kept the task shut: glBlendEquation
 * is global, Qt owns blend state per render pass, and a material that changes it would have
 * poisoned every batch drawn afterwards. QSGMaterialShader::deactivate() is the answer, and
 * it is public Qt 5.0 API: the batch renderer calls it when it stops using a shader - when
 * it switches to another one, and once at the end of the pass. Setting the equation in
 * updateState() and putting it back in deactivate() brackets exactly the draws that wanted
 * it. Materials also have to compare unequal across modes so the renderer does not merge a
 * multiply batch into a normal one; see each material's compare(). The test that says the
 * bracketing holds is the last row of the blend example: a white bar and an unblended
 * orange square drawn AFTER every blended swatch, which have to come out white and orange.
 *
 * WHAT THIS IS NOT. CSS blends an element as a GROUP: the subtree is composited to a layer
 * and the layer is blended once. Blending each draw against the framebuffer as it goes is
 * the same result whenever the subtree does not overlap itself, and differs where it does -
 * two overlapping children each blend with the backdrop rather than with the group. Getting
 * that exactly right needs the render target this port cannot have, and the approximation is
 * the one every non-layered renderer makes. `isolation` follows from the same limit: it can
 * stop a mode being inherited, which is the half that shows, and cannot give the subtree a
 * backdrop of its own. Text is the other exception: it is drawn with Qt's own text
 * material, which knows nothing about any of this, so a blend mode does not reach a <Text>
 * inside the blended subtree.
 */
#pragma once

// Before BlendMode.h, which returns a std::string and calls abort() without including
// either - it gets both from whatever a React Native translation unit happens to have
// pulled in first, and this header is included from places that have not.
#include <cstdlib>
#include <string>

#include <react/renderer/graphics/BlendMode.h>

namespace facebook::react::webos {

// Whether this GL can do the fifteen non-trivial modes. Answered from the current context,
// so it must be called with one current - which the scene graph always has. Cached.
bool advancedBlendingAvailable();

// Whether this mode needs any state change at all. Normal does not, and neither does a mode
// the driver cannot do, which is how an unsupported mode degrades to source-over rather
// than to nothing being drawn.
bool blendModeIsActive(BlendMode mode);

// From QSGMaterialShader::updateState, before the draw.
void applyBlendMode(BlendMode mode);

// From QSGMaterialShader::deactivate, after it. Safe to call when nothing was applied.
void resetBlendMode();

// Whether this mode goes through KHR_blend_equation_advanced, and so needs a shader built
// by the two functions below. False for Normal and PlusLighter, which ordinary blending
// does, and false when the driver has no advanced blending to offer.
bool blendModeIsAdvanced(BlendMode mode);

// ESSL 1.00 in, ESSL 3.10 out.
//
// An advanced blend equation is not something the shader participates in - the blending
// hardware does the work after the shader has written its colour - but the shader still has
// to CONSENT to it, by declaring a blend_support layout qualifier. Without one the spec says
// the result is undefined, and on Mali undefined turns out to mean nothing is drawn at all:
// the first run of this on the television had fifteen empty swatches beside a correct
// `normal` and a correct `plus-lighter`.
//
// ESSL 1.00 has no syntax for that qualifier, so a shader that wants an advanced equation
// has to be ESSL 3.10, which the television's context is (it reports OpenGL ES 3.2). These
// two do the translation - `attribute` and `varying` become `in` and `out`, gl_FragColor
// becomes a declared output, texture2D becomes texture - so that each material keeps one
// copy of its GLSL rather than two that have to be edited in step.
//
// Only materials actually asked to blend get the converted shader; see each material's
// type(), which returns a distinct QSGMaterialType for the blended variant. A tile-based GPU
// pays to read back the tile for a draw that declares blend_support, and there is no reason
// for every view in the tree to pay it.
std::string es310VertexShader(const char *essl100);
std::string es310FragmentShader(const std::string &essl100);

// The CSS spelling of a mode, for the log.
const char *blendModeName(BlendMode mode);

}  // namespace facebook::react::webos
