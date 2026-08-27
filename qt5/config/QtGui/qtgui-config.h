// QtGui's feature config, corrected for the television.
//
// The NDK's Qt was configured without OpenGL - `QT_FEATURE_opengl -1` in its own
// qtgui-config.h - and this build uses the NDK only for headers. The television's Qt was
// not: its libQt5Quick exports QSGMaterialShader::vertexShader, ::fragmentShader and
// ::compile, and its libQt5Gui exports the QOpenGLShaderProgram class entire. Those are the
// symbols a custom scene graph material is written against, and with the NDK's answer they
// are compiled out of the headers before the linker ever gets a chance to find them.
//
// Same reasoning as config/QtQuick and config/QtQml beside this: configure is not being run
// here, so a header configure would have written has to be written instead. This one only
// corrects the three features rather than restating the file, so the rest keeps tracking
// whatever the NDK says.
#pragma once

#include_next <QtGui/qtgui-config.h>

#undef QT_FEATURE_opengl
#define QT_FEATURE_opengl 1

// The same fact stated the other way round, and in the same file: configure writes both a
// feature value and a QT_NO_ macro, and every OpenGL header guards on this one.
#undef QT_NO_OPENGL

#undef QT_FEATURE_opengles2
#define QT_FEATURE_opengles2 1

// Which OpenGL. The television is GLES 2 - it is an embedded GPU and LSM is a Wayland
// compositor on top of EGL - and qopengl.h branches on this macro rather than on the
// feature, reaching for desktop GL/gl.h without it. The sysroot has GLES2/gl2.h and
// EGL/egl.h; it has no desktop GL at all, which is the other half of the evidence.
#ifndef QT_OPENGL_ES_2
#define QT_OPENGL_ES_2
#endif
#ifndef QT_OPENGL_ES
#define QT_OPENGL_ES
#endif

