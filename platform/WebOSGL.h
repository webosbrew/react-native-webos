/*
 * The GL entry points this port calls directly, resolved by the loader rather than by Qt.
 *
 * QOpenGLFunctions is the obvious way to make a GL call from Qt code, and it is not safe
 * here. Its methods are inline wrappers compiled out of the headers this port builds
 * against - 5.15 - that read function pointers out of a structure the TV's Qt filled in.
 * When those two Qts disagree about that structure, the wrapper reads a slot nobody wrote
 * and calls it. On webOS 3.4.0 (Qt 5.4.1) that is exactly what happens: <Video> and the
 * ordinary views are fine, because everything they draw goes through QSGMaterialShader and
 * Qt's own plumbing, while mixBlendMode and blurRadius die at first paint with
 *
 *     signal 11 at (nil)
 *       pc = 0x0
 *
 * - a jump through a null pointer, from applyBlendMode and from setLinearClamp, on
 * glBlendEquation and glBindTexture. Core GL ES 2 functions, which no driver can be
 * missing. It is the route, not the destination.
 *
 * This is the qreal problem again in different clothes, and the same lesson: a structure
 * whose layout comes from headers newer than the library that laid it out cannot be read.
 * The verify targets cannot see it either - every symbol involved resolves. They measure
 * what a linker can measure.
 *
 * So the pointers are taken from the process itself. dlsym(RTLD_DEFAULT) finds whatever GL
 * the loader already has open - libGLESv2 on a television, libGL on a development desktop -
 * which is the same library Qt is calling, and asks nothing of Qt's headers beyond the
 * types. Deliberately not QOpenGLContext::getProcAddress: that is eglGetProcAddress
 * underneath, which the EGL specification only obliges to answer for extensions.
 *
 * Resolved once, on first use, which is during rendering - by which time whatever draws
 * the screen has long been loaded.
 */
#pragma once

#include <QtGui/qopengl.h>

namespace facebook::react::webos::gl {

// Every GL function this port calls outside a QSGMaterialShader. Keep it that way: each
// one here is a promise that the television has it, and the firmware dumps are what says
// so - libGLESv2.so.2 exports all of these as far back as webOS 1.
struct Functions {
    void(QOPENGLF_APIENTRYP ActiveTexture)(GLenum texture);
    void(QOPENGLF_APIENTRYP BindFramebuffer)(GLenum target, GLuint framebuffer);
    void(QOPENGLF_APIENTRYP BindTexture)(GLenum target, GLuint texture);
    void(QOPENGLF_APIENTRYP BlendEquation)(GLenum mode);
    void(QOPENGLF_APIENTRYP BlendFunc)(GLenum sfactor, GLenum dfactor);
    void(QOPENGLF_APIENTRYP Disable)(GLenum cap);
    void(QOPENGLF_APIENTRYP DrawArrays)(GLenum mode, GLint first, GLsizei count);
    void(QOPENGLF_APIENTRYP Enable)(GLenum cap);
    void(QOPENGLF_APIENTRYP GetIntegerv)(GLenum pname, GLint *params);
    const GLubyte *(QOPENGLF_APIENTRYP GetString)(GLenum name);
    GLboolean(QOPENGLF_APIENTRYP IsEnabled)(GLenum cap);
    void(QOPENGLF_APIENTRYP TexParameteri)(GLenum target, GLenum pname, GLint param);
    void(QOPENGLF_APIENTRYP Viewport)(GLint x, GLint y, GLsizei width, GLsizei height);
};

// Null only if the process has no GL at all, which on a television means something has
// gone wrong far below this. Callers check once and do nothing rather than crash.
const Functions *functions();

}  // namespace facebook::react::webos::gl
