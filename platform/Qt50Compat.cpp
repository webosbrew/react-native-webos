/*
 * Symbols an older Qt never exported, put back.
 *
 * This port compiles against Qt 5.15's headers and links against whatever the oldest
 * supported television ships - Qt 5.0.0 on webOS 1. Qt's binary compatibility promise runs
 * the other way: code built against 5.0 runs on 5.15, not the reverse. Most of the gap is
 * genuinely new API, which is a compile error and gets a real answer elsewhere. This file
 * is for the narrower case where a function that used to be INLINE moved out of line: the
 * old library exports nothing for it, because every caller carried its own copy, and the
 * new headers call it by name. Compiling the old header's copy back into the binary is
 * exactly what a build against that set's own headers produced.
 *
 * Each definition is behind its own probe from qt5/CMakeLists.txt rather than a version
 * check, and none of them is compiled for a set that has the symbol - unlike
 * ~QRunnable in ImageLoader.cpp, which is empty in every Qt and so is safe to define
 * unconditionally, these two are not: the destructor below would leak the private object
 * a newer QSGMaterialShader allocates, and the QString thunks would recurse forever on a
 * Qt where the member they call is itself inline.
 */
#include <QtCore/QByteArray>
#include <QtCore/QString>

#if defined(RN_WEBOS_QT_NO_QSTRING_HELPERS)

// Qt 5.15 renders QString::toUtf8() as `return toUtf8_helper(*this)`, and the rvalue
// overload of toLatin1() as `return toLatin1_helper_inplace(*this)`. Before 5.4 those
// helpers did not exist and the conversions were plain const member functions.
//
// The members are named here by their mangled symbols because the header in scope no
// longer declares them: writing s.toUtf8() would inline straight back into the helper
// being defined. A const member function returning by value takes (return slot, this), so
// a free function taking a reference and returning the same type calls it correctly - the
// declaration below IS the old member, spelled the only way that reaches it.
namespace {
QByteArray legacyToUtf8(const QString &) asm("_ZNK7QString6toUtf8Ev");
QByteArray legacyToLatin1(const QString &) asm("_ZNK7QString8toLatin1Ev");
QByteArray legacyToLocal8Bit(const QString &) asm("_ZNK7QString11toLocal8BitEv");
}  // namespace

QByteArray QString::toUtf8_helper(const QString &string) {
    return legacyToUtf8(string);
}

// The inplace overload exists so a temporary can be converted without a second allocation.
// The old Qt has no such thing, so this is the ordinary conversion; the caller was going
// to throw the string away either way.
QByteArray QString::toLatin1_helper_inplace(QString &string) {
    return legacyToLatin1(string);
}

// The only one that is not the same call under a different name: this helper takes the
// characters rather than the string, so the string has to be put back together. The
// QChar-and-length constructor is Qt 5.0 and does not route through any helper.
QByteArray QString::toLocal8Bit_helper(const QChar *data, int size) {
    return legacyToLocal8Bit(QString(data, size));
}

#endif  // RN_WEBOS_QT_NO_QSTRING_HELPERS

#if defined(RN_WEBOS_QT_NO_MATERIALSHADER_DTOR)

// A destructor that does nothing at all - not even what an empty body would do.
//
// The class gained a QScopedPointer to a private object after 5.0, in what had been a
// reserved pointer; that is why the size did not change and why linking a 5.15-header
// build against a 5.0 library works at all. Writing `QSGMaterialShader::~QSGMaterialShader()
// {}` here does not compile - and would be wrong if it did - because the compiler destroys
// that scoped pointer on the way out, and on this Qt the constructor that ran never
// created it. Doing nothing is what the 5.0 header's own inline destructor did.
//
// So the symbol is emitted directly rather than written as a destructor. On the ARM C++
// ABI a destructor returns `this`, which is what the signature says; on an ABI where it
// returns void the extra value is ignored.
extern "C" {
void *rnQt50MaterialShaderDtor(void *self) {
    return self;
}
// The complete-object and base-object destructors. Nothing needs the deleting one: it is
// reached through a vtable, and every vtable that has a slot for it belongs to one of this
// port's own subclasses, which emit their own.
void *_ZN17QSGMaterialShaderD1Ev(void *self) __attribute__((alias("rnQt50MaterialShaderDtor")));
void *_ZN17QSGMaterialShaderD2Ev(void *self) __attribute__((alias("rnQt50MaterialShaderDtor")));
}

#endif  // RN_WEBOS_QT_NO_MATERIALSHADER_DTOR
