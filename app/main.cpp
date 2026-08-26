/*
 * A React Native app on a webOS television.
 *
 * The window is a QQuickWindow built in C++ - no QML engine, no .qml file - because Fabric
 * already produces a tree of views with layout resolved, and handing that to a second
 * declarative system would mean two layout engines disagreeing. Each React view becomes a
 * QQuickItem painting through Qt's scene graph; see platform/WebOSView.h.
 *
 * The webOS-specific parts are the three in webos_shell.h: the QPA plugin is LG's own
 * wayland-egl, the window must be told its appId before it is shown, and a key mask has to
 * be set or the remote's arrow keys never arrive.
 */
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QSurfaceFormat>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include "DevServer.h"
#include "ReactHost.h"
#include "Startup.h"
#include "webos_shell.h"

#include <signal.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

// The bundle sits next to the binary, which on webOS is /media/developer/apps/usr/palm/...
QString bundlePath(const QString &fileName) {
    return QCoreApplication::applicationDirPath() + QLatin1Char('/') + fileName;
}

}  // namespace

namespace {

// A crash on a television is a fault dialog and a gzipped core file nobody can read. This
// prints what addr2line needs instead: the faulting address, the link register - which
// names the caller when the pc is garbage - and where each library was loaded.
void reportCrash(int signalNumber, siginfo_t *info, void *rawContext) {
    auto *context = static_cast<ucontext_t *>(rawContext);
    fprintf(stderr, "\nsignal %d at %p\n", signalNumber, info->si_addr);
#if defined(__arm__)
    fprintf(stderr, "  pc = 0x%lx\n  lr = 0x%lx\n  sp = 0x%lx\n",
            static_cast<unsigned long>(context->uc_mcontext.arm_pc),
            static_cast<unsigned long>(context->uc_mcontext.arm_lr),
            static_cast<unsigned long>(context->uc_mcontext.arm_sp));
#endif
    if (FILE *maps = fopen("/proc/self/maps", "r")) {
        char line[512];
        while (fgets(line, sizeof(line), maps) != nullptr) {
            if (strstr(line, "r-xp") != nullptr) {
                fputs(line, stderr);
            }
        }
        fclose(maps);
    }
    std::fflush(nullptr);
    _exit(1);
}

void installCrashHandler() {
    struct sigaction action {};
    action.sa_sigaction = &reportCrash;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGABRT, &action, nullptr);
}

}  // namespace

int main(int argc, char *argv[]) {
    // First statement: the clock everything below is reported against.
    facebook::react::webos::processStart();

    installCrashHandler();
    // SAM gives a native app no console: stdout and stderr go nowhere, and an app that
    // fails at startup does so silently. Everything printed - React Native's own glog
    // output included - goes to a file instead, which is the only way to see why.
    // SAM gives a native app no console: stdout and stderr go nowhere, and an app that
    // fails at startup does so silently. Everything printed - React Native's own glog
    // output included - goes to a file instead, named after the binary so that two React
    // Native apps installed at once do not truncate each other's.
    //
    // RN_WEBOS_LOG=- keeps the console, which is what you want when running the binary
    // yourself rather than through SAM:
    //
    //   jailer -t native_devmode -i <appid> -p <appdir> <appdir>/<binary>
    //
    // and RN_WEBOS_LOG=<path> sends it somewhere else.
    {
        // Diagnostics that have to be on before the first frame, and SAM passes launch
        // parameters rather than an environment - so argv[1] is where they come from.
        if (argc > 1 && argv[1] != nullptr &&
            QByteArray(argv[1]).contains("focusLog")) {
            qputenv("RN_WEBOS_FOCUS", "1");
        }
        if (argc > 1 && argv[1] != nullptr &&
            QByteArray(argv[1]).contains("componentLog")) {
            qputenv("RN_WEBOS_COMPONENTS", "1");
        }
        if (argc > 1 && argv[1] != nullptr &&
            QByteArray(argv[1]).contains("videoFullscreen")) {
            qputenv("RN_WEBOS_VIDEO_FULLSCREEN", "1");
        }
        const QByteArray requested = qgetenv("RN_WEBOS_LOG");
        if (requested != "-") {
            std::string logPath = requested.isEmpty()
                                  ? "/tmp/" +
                                            ((argc > 0 && argv[0] != nullptr)
                                                     ? QFileInfo(QString::fromUtf8(argv[0]))
                                                               .fileName()
                                                               .toStdString()
                                                     : std::string("rn-app")) +
                                            ".log"
                                  : requested.toStdString();
            if (std::freopen(logPath.c_str(), "w", stdout) != nullptr) {
                dup2(fileno(stdout), fileno(stderr));
            }
        }
    }

    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    // LG ships its QPA plugin as libwebos-wayland-egl.so, registered under both names.
    // Without this Qt looks for a plugin the TV does not have and exits.
    qputenv("QT_QPA_PLATFORM", "wayland");

    // The on-screen keyboard. LG's is MaliitServer, which speaks the wayland text-input
    // protocol, and Qt reaches it through the platform input context plugin the TV ships
    // at /usr/lib/plugins/platforminputcontexts. Without QT_IM_MODULE naming it, Qt loads
    // no input context at all and QInputMethod::show() is a silent no-op.
    qputenv("QT_IM_MODULE", "wayland");

    QGuiApplication app(argc, argv);

    // The application name is the app id, because that is where webOS looks for it.
    //
    // Qt defaults it to the executable's name, which for this port is "rn-example" - a
    // string the television has never heard of. The media pipeline reads it when it builds
    // a video connector and says so when it is wrong: `avc.video VideoConnector
    // appId[undefined]`, after which nothing is punched through and the picture has nowhere
    // to go. LG's own QtQuick video sample sets it as its second statement, which is the
    // clue that it matters.
    {
        const QByteArray launchedAs = qgetenv("APPID");
        app.setApplicationName(launchedAs.isEmpty()
                                       ? QStringLiteral("org.webosbrew.rn.example")
                                       : QString::fromUtf8(launchedAs));
    }

    QQuickWindow window;
    // Transparent, and with an alpha channel to be transparent *in*. A video plane sits
    // behind this surface, and the compositor can only show it where the app has left a
    // hole - punching through is a request about a region, but the pixels in that region
    // still have to be see-through. An app that wants a background paints one, in its own
    // root view, which is what every React Native app does anyway.
    QSurfaceFormat surfaceFormat = QSurfaceFormat::defaultFormat();
    surfaceFormat.setAlphaBufferSize(8);
    window.setFormat(surfaceFormat);
    window.setColor(QColor(Qt::transparent));
    window.resize(1920, 1080);

    // create() before the appId, and the appId before showing: the shell surface only
    // exists after the platform window does, and SAM expires an app whose surface has no
    // appId after 30 seconds - "fullscreen app, but expired" in /var/log/messages.
    window.create();
    // The same id SAM launched this binary under; the surface and the service bus must
    // agree, and hard-coding one of them makes a second app in the same tree wrong.
    const QByteArray appId = qgetenv("APPID");
    webos::setAppId(&window, appId.isEmpty() ? QStringLiteral("org.webosbrew.rn.example")
                                             : QString::fromUtf8(appId));
    webos::setKeyMask(&window, webos::KeyMaskDefault);
    // Back, claimed before the surface is mapped - the same point in a window's life at
    // which SDL's webOS driver sets it. Without it LSM answers the Back button itself, with
    // "Do you want to exit the app?", and the key never reaches Qt: BackHandler would have
    // nothing to hear and react-navigation could not pop a screen.
    //
    // Taking it means owning it. An app that receives Back must also be the thing that
    // leaves when there is nothing left to go back to, which is what BackHandler's exitApp
    // does - see platform/CoreModules.cpp. Home and Exit stay with LSM.
    webos::setAccessPolicyKey(&window, QStringLiteral("BACK"), true);

    facebook::react::webos::ReactHost host(window.contentItem());
    // argv[1] is SAM's launch payload for a native app: which lifecycle interface to
    // register with, and any parameters the launch carried.
    if (argc > 1 && argv[1] != nullptr) {
        host.setLaunchArguments(argv[1]);
    }

    // Metro first, when one was named; the packaged bundle otherwise. Falling back rather
    // than failing matters: a television that shows nothing because a laptop was closed is
    // a worse outcome than one running slightly stale code.
    const std::string served =
            facebook::react::webos::devServerBundleUrl(host.launchParameters());
    // Bytecode when it is there, source otherwise. Hermes reads a .hbc by mapping it -
    // there is nothing to parse - and on this television that is the difference between a
    // first frame at 951 ms and one at 199 ms, measured with -p ... and [startup] below.
    // The source bundle stays the fallback so that a build without hermesc still runs.
    QString bundle = bundlePath(QStringLiteral("bundle.webos.hbc"));
    if (!QFileInfo::exists(bundle)) {
        bundle = bundlePath(QStringLiteral("bundle.webos.js"));
    }

    if (served.empty() || !host.loadBundleFromServer(served)) {
        if (!served.empty()) {
            fprintf(stderr, "[dev] falling back to the packaged bundle\n");
        }
        if (!host.loadBundle(bundle.toStdString())) {
            fprintf(stderr, "cannot read %s\n", qPrintable(bundle));
            return 1;
        }
    }

    // What an app means by "active": it has the screen. On a television that is the
    // window being exposed - SAM gives the surface away when another app comes forward,
    // and a viewer pressing Home should stop a video rather than leave it playing unseen.
    QObject::connect(&window, &QWindow::activeChanged,
                     [&host, &window]() { host.setApplicationActive(window.isActive()); });
    QObject::connect(&window, &QWindow::visibilityChanged,
                     [&host](QWindow::Visibility visibility) {
                         host.setApplicationActive(visibility != QWindow::Hidden &&
                                                   visibility != QWindow::Minimized);
                     });

    // Coming back from a pause. SAM does not restart an app registered for lifecycle
    // version 2, so the window has to be shown again by the app itself - without this the
    // process is alive and answering, and the viewer is looking at the home screen.
    host.setRelaunchHandler([&window]() {
        window.showFullScreen();
        window.raise();
        window.requestActivate();
    });

    host.attachKeyInput(&window);

    // What the scene graph actually managed, rather than what was asked of it.
    // QQuickWindow::frameSwapped fires once per composited frame, so counting it over a
    // second is the honest frame rate - a tick timer set to 16 ms proves only that a timer
    // was set. `-p fpsLog=1` at launch turns it on.
    if (argc > 1 && argv[1] != nullptr && QByteArray(argv[1]).contains("fpsLog")) {
        auto *frames = new int(0);
        QObject::connect(&window, &QQuickWindow::frameSwapped, &window,
                         [frames]() { ++*frames; });
        auto *report = new QTimer(&window);
        report->setInterval(1000);
        QObject::connect(report, &QTimer::timeout, &window, [frames]() {
            fprintf(stderr, "[fps] %d\n", *frames);
            *frames = 0;
        });
        report->start();
    }

    window.showFullScreen();

    // React's work arrives on the event loop by itself - the RuntimeScheduler posts through
    // the message queue, and timers are Qt timers. What still needs asking for is the
    // microtask checkpoint React 19 renders inside, so that happens once a frame.
    host.startSurface("WebOSExample", 1920, 1080);
    host.enableFastRefresh();

    const int status = app.exec();

    // Leave without unwinding. The event loop returns cleanly, and then the destructors
    // run: a ReactInstance holding a Hermes runtime that still has references from C++,
    // a Qt scene graph, an image loader with a thread pool. Tearing that down in an order
    // nothing agrees on crashes - and on webOS a crash on exit is not invisible, it is a
    // fault dialog in front of a viewer who just closed an app.
    //
    // Nothing here needs to be flushed to disk, and the kernel reclaims memory, sockets
    // and file descriptors regardless. Android and iOS end a React Native process the same
    // way: the OS kills it rather than the app unwinding.
    std::fflush(nullptr);
    _exit(status);
}
