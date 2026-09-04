/*
 * Whether this binary's Qt ABI is the one the television actually has.
 *
 * A single-ABI build has nothing to choose between, so for a long time it asked nothing at
 * all. What that costs was measured on a uh6100 (webOS 3.4.0) given a binary built for
 * webOS 1: it started, brought up Qt and wayland, read and evaluated the whole JS bundle,
 * and then died about 200 ms in at the first paint with
 *
 *     symbol lookup error: undefined symbol: _ZN6QColor8fromRgbFEffff
 *
 * because that set exports fromRgbF(double,double,double,double). Lazy binding is why it
 * got that far - nothing minds an undefined function until something calls it - and SAM
 * giving a native app no console is why the message went nowhere. The link-time gate was
 * right and said so: rn-example-verify checks the binary against the dumps for the range
 * the build declares, and against webOS 1's dumps the float symbol genuinely exists.
 * Nothing between "correct artifact for target X" and "running on target Y" had ever asked
 * whether X and Y were the same set. This asks, before anything Qt runs.
 *
 * NOTHING HERE MAY TOUCH Qt, for the same reason as app/compat.cpp: qreal decides the size
 * of QRectF, QPointF and QSizeF, so one Qt header would fix one ABI into a file whose whole
 * job is to be right about both. dlopen and dlsym and nothing else.
 *
 * Only the single-ABI executables link this. A compat build has already chosen a half in
 * compat.cpp by asking the same library the same question, and a second opinion there could
 * only ever agree or contradict - see app/CMakeLists.txt, where the source is listed on
 * rn-example and rn-official and on neither of the compat targets.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

// Only for the refusal below, and it obeys this file's rule about headers: it includes
// <dlfcn.h> and libc and nothing else. Deliberately not glog, which is the logging API
// everywhere else in this port: glog is not initialised until app/main.cpp is several
// statements in, and this runs before Qt, before QGuiApplication and before that. A refusal
// routed through an uninitialised glog goes to stderr, which under SAM is /dev/null, which
// is the silent death this whole file exists to replace.
#include "PmLog.h"

// What this binary was compiled against, as a type rather than as a word about a type.
// qt5/CMakeLists.txt reads `float` or `double` off the floor firmware's dump at configure
// time - _qt5_detect_qreal, from QQuickItem::setX's mangled name - and app/CMakeLists.txt
// passes that same word here. sizeof is then the ABI question itself rather than a name
// this file has to trust: qreal is the type, and its size is what makes the two Qts
// incompatible.
#ifndef RN_WEBOS_BUILT_QREAL
#error "RN_WEBOS_BUILT_QREAL must name the qreal type this binary was built for"
#endif

namespace {

constexpr bool kBuiltForDouble = sizeof(RN_WEBOS_BUILT_QREAL) == sizeof(double);

const char *qrealName(bool isDouble) { return isDouble ? "double" : "float"; }

}  // namespace

extern "C" void rn_webos_check_qt_abi() {
    void *quick = dlopen("libQt5Quick.so.5", RTLD_LAZY | RTLD_LOCAL);
    if (quick == nullptr) {
        // No answer is not a wrong answer. compat.cpp has to pick a half here and picks
        // the modern one; this has nothing to pick, and refusing to start over a question
        // the system declined to answer would be worse than the failure it is guarding
        // against. Say so and continue - and note that the executable's own DT_NEEDED
        // names libQt5Quick.so.5, so a process that reached main() at all has it mapped
        // already and this branch means something stranger than a missing television Qt.
        fprintf(stderr, "[abi] no libQt5Quick.so.5 (%s) - cannot check the qreal ABI\n",
                dlerror());
        return;
    }
    // setXEd is double, setXEf is float. The same probe as compat.cpp, deliberately: if
    // these two ever disagreed about how to ask, a compat binary and a single-ABI binary
    // would sort the same television into different halves.
    const bool haveDouble = dlsym(quick, "_ZN10QQuickItem4setXEd") != nullptr;
    dlclose(quick);

    if (getenv("RN_WEBOS_ABI") != nullptr) {
        fprintf(stderr, "[abi] built for qreal=%s, television has qreal=%s\n",
                qrealName(kBuiltForDouble), qrealName(haveDouble));
    }
    if (haveDouble == kBuiltForDouble) {
        return;
    }

    // Exit rather than continue. Continuing is exactly the silent death this replaces: the
    // app would run for another fifth of a second and stop inside the scene graph, at a
    // symbol whose name says nothing about installing the wrong artifact.
    //
    // Said TWICE, and the second one is the one that matters on a television. A native app's
    // stdout and stderr go nowhere under SAM, so a refusal printed only to stderr is still a
    // black screen to anyone who launches the app normally - and not being invisible is the
    // whole point of this guard.
    //
    // PmLog is what gets out of the jail AND lands somewhere anyone looks. This used to be
    // a syslog(3) call, which also escapes - /dev/log is bound into the jail - but which
    // puts a SAM-launched app's message in **/var/log/legacy-log**, NOT in
    // /var/log/messages. Measured on uh6100 (webOS 3.4.0): a wrong-ABI launch left exactly
    // this, and left nothing at all in the file one greps first.
    //
    //   user.err rn-app[805] [abi] refusing to start: built for qreal=float, this
    //   television's Qt is qreal=double. ...
    //
    //   ares-shell -d <tv> -r "grep qreal /var/log/legacy-log"
    //
    // PmLogLib is how every other webOS component logs and is what reaches
    // /var/log/messages, so that is where this goes now - see platform/PmLog.h for why it
    // is reached by dlopen and why NOT through the deprecated PmLogPrint_.
    //
    //   ares-shell -d <tv> -r "grep qreal /var/log/messages"
    //
    // The _quiet form, because the long-form wording above has already gone to stderr and
    // the helper would otherwise print a second, shorter copy of the same news. stderr
    // matters for the by-hand case - `jailer -t native_devmode`, which is how one runs an
    // app to watch it start - where it is what one actually sees.
    fprintf(stderr,
            "[abi] refusing to start: this binary was built for a Qt with qreal=%s, and "
            "this television's Qt has qreal=%s.\n"
            "[abi] That is the qreal ABI split, not a version floor - QRectF, QPointF and "
            "QSizeF are different sizes on the two, so no amount of the right symbols would "
            "make this one run here.\n"
            "[abi] webOS 1 is the qreal=float side; everything from webOS 2 on is double. "
            "Install the runtime built for this set, or the compat runtime "
            "(-DRN_WEBOS_COMPAT=ON, build/runtime-compat/), which carries both halves and "
            "runs on either.\n",
            qrealName(kBuiltForDouble), qrealName(haveDouble));
    rn_webos_report_quiet(
            "RNABIMISMATCH",
            "[abi] refusing to start: built for qreal=%s, this television's Qt is qreal=%s. "
            "Install the runtime built for this set, or the compat runtime which carries both.",
            qrealName(kBuiltForDouble), qrealName(haveDouble));
    exit(EXIT_FAILURE);
}
