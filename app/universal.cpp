/*
 * Which Qt is installed, and therefore which half of this binary runs.
 *
 * webOS 1 runs a Qt built with qreal=float; everything from webOS 2 on runs qreal=double.
 * That changes the size of QRectF, QPointF and QSizeF, so it is an ABI rather than an API
 * - one compilation cannot serve both, and no amount of runtime checking inside one makes
 * it. This binary therefore contains the Qt-facing layer twice, sealed so the two copies
 * cannot see each other (cmake/seal.cmake), and this file picks one and never returns.
 *
 * NOTHING HERE MAY TOUCH Qt. This translation unit is compiled once, outside both halves,
 * so a single Qt header would give it one sizeof(QRectF) and make it wrong for the other
 * half. It uses dlopen and dlsym and nothing else.
 *
 * Why this works at all: the half that does not run leaves its Qt calls unresolved, and
 * lazy binding means the loader only minds an undefined function when something calls it.
 * That is the default - the verify target checks the binary has no DT_BIND_NOW - but it is
 * an assumption, and LD_BIND_NOW in the environment would break it. RN_WEBOS_UNIVERSAL=OFF
 * builds one half and one ABI for anyone who cannot accept that.
 */
#include <dlfcn.h>
#include <stdlib.h>
#include <stdio.h>

extern "C" int rn_webos_main_double(int argc, char *argv[]);
extern "C" int rn_webos_main_float(int argc, char *argv[]);

namespace {

// The fact itself, not a proxy for it.
//
// The tempting probe is qVersion() and a comparison against 5.2, which is where Qt changed
// the default. But that is a guess about how each vendor configured each build, and this
// question has an exact answer available: QQuickItem::setX takes the coordinate type, so
// its mangled name carries it. `d` is double, `f` is float. qt5/CMakeLists.txt reads the
// same fact out of the firmware dump at build time - one asks the file, this asks the
// library, and they have to agree or the binary would not have been built this way.
bool qtIsDouble() {
    void *quick = dlopen("libQt5Quick.so.5", RTLD_LAZY | RTLD_LOCAL);
    if (quick == nullptr) {
        // No Qt Quick at all is not a question this program can answer, and guessing wrong
        // means an unresolved symbol at the first paint rather than here. Take the modern
        // half, which is every television made since 2015, and say so.
        fprintf(stderr, "[universal] no libQt5Quick.so.5 (%s) - assuming qreal=double\n",
                dlerror());
        return true;
    }
    const bool isDouble = dlsym(quick, "_ZN10QQuickItem4setXEd") != nullptr;
    dlclose(quick);
    return isDouble;
}

}  // namespace

int main(int argc, char *argv[]) {
    // dlclose'd before the half starts, so the mapping this probe made is not still open
    // when the real Qt is loaded through the executable's own DT_NEEDED.
    const bool isDouble = qtIsDouble();
    if (getenv("RN_WEBOS_ABI") != nullptr) {
        fprintf(stderr, "[universal] qreal=%s\n", isDouble ? "double" : "float");
    }
    return isDouble ? rn_webos_main_double(argc, argv) : rn_webos_main_float(argc, argv);
}
