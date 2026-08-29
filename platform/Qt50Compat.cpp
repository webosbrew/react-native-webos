/*
 * The one Qt symbol that has to be supplied per ABI half rather than once.
 *
 * Its neighbours - ~QRunnable and the QString conversion helpers - live in
 * platform/QtOldSymbols.cpp, defined once for the whole binary, because supplying them
 * where the firmware already has them costs nothing. This one is different: an empty
 * ~QSGMaterialShader is right on webOS 1, whose QSGMaterialShader has no private object,
 * and wrong on everything since, where it would leak the one the constructor allocated.
 * So it is compiled only into the half that needs it, and hidden so the other half cannot
 * see it - Qt declares its own classes with explicit default visibility, which
 * -fvisibility=hidden does not override, so it says so itself.
 *
 * qt5/CMakeLists.txt decides, by looking for the symbol in that generation's dump rather
 * than by comparing version numbers.
 */
#include <QtCore/QString>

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
__attribute__((visibility("hidden"))) void *rnQt50MaterialShaderDtor(void *self) {
    return self;
}
// The complete-object and base-object destructors. Nothing needs the deleting one: it is
// reached through a vtable, and every vtable that has a slot for it belongs to one of this
// port's own subclasses, which emit their own.
// nothrow on both, because GCC infers it for the definition above and an alias that
// promises less than what it points at is -Wmissing-attributes. A destructor that cannot
// throw is also the truth: this one does nothing.
void *_ZN17QSGMaterialShaderD1Ev(void *self) __attribute__((
        alias("rnQt50MaterialShaderDtor"), visibility("hidden"), nothrow));
void *_ZN17QSGMaterialShaderD2Ev(void *self) __attribute__((
        alias("rnQt50MaterialShaderDtor"), visibility("hidden"), nothrow));
}

#endif  // RN_WEBOS_QT_NO_MATERIALSHADER_DTOR
