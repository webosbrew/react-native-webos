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
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QTimer>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtGui/QGuiApplication>
#include <QtGui/QSurfaceFormat>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include "DevServer.h"
// glog is this port's logging API, and compat/glog_init.cpp is what points it at the
// television's own log. Started from here because nothing else does: React Native calls
// gloginit::initialize from Android's JNI onload, which does not exist on webOS.
#include "glog_init.h"
#include <glog/logging.h>
#include "JsLog.h"
// The system log, for the one message below that goes out before glog is up. Header-only on
// purpose - a compat build compiles this file twice into two sealed halves; platform/PmLog.h
// says why that rules out a shared translation unit.
#include "PmLog.h"
#include "ReactHost.h"
#include "Startup.h"
#include "webos_shell.h"

#include <signal.h>

#include "CrashHandler.h"
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

// Window state without the Qt 5.1 signals - see where it is installed, below.
class WindowStateWatcher : public QObject {
public:
    WindowStateWatcher(facebook::react::webos::ReactHost *host, QWindow *window)
        : QObject(window), host_(host), window_(window) {}

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (object == window_) {
            switch (event->type()) {
            case QEvent::FocusIn:
            case QEvent::FocusOut:
                host_->setApplicationActive(window_->isActive());
                break;
            case QEvent::Show:
            case QEvent::Hide:
            case QEvent::WindowStateChange:
                host_->setApplicationActive(window_->isVisible() &&
                                            window_->windowState() != Qt::WindowMinimized);
                break;
            default:
                break;
            }
        }
        return QObject::eventFilter(object, event);
    }

private:
    facebook::react::webos::ReactHost *host_;
    QWindow *window_;
};

// The bundle sits next to the binary, which on webOS is /media/developer/apps/usr/palm/...
QString bundlePath(const QString &fileName) {
    return QCoreApplication::applicationDirPath() + QLatin1Char('/') + fileName;
}

// One launch parameter's VALUE, before there is a ReactHost to ask for it.
//
// Every diagnostic below this line has so far been a switch, and a switch can be found by
// looking for its name anywhere in the payload - which is what the contains() tests do. The
// heap instrument is the first one that takes an argument: an interval, a list of times, a
// directory. So the payload has to be parsed rather than searched, and it is parsed here
// rather than in ReactHost because these have to be in the environment BEFORE the host is
// constructed - the sampler starts in its constructor.
//
// Both shapes, for the reason launchParametersFrom in platform/ReactHost.cpp gives at
// length: modern SAM wraps an app's parameters in "parameters" and webOS 3 passes them
// flat, and a diagnostic that worked on one generation and not the other would be found out
// on exactly the set where it was needed. Anything that is not an object, or not JSON at
// all, yields nothing and turns nothing on.
QByteArray launchParameterValue(const char *payload, const char *key) {
    const QJsonObject arguments =
            QJsonDocument::fromJson(QByteArray(payload)).object();
    const QJsonValue nested = arguments.value(QStringLiteral("parameters"));
    const QJsonObject source = nested.isObject() ? nested.toObject() : arguments;
    // QString::fromLatin1 rather than a QLatin1String key: the overload of
    // QJsonObject::value taking one arrived in Qt 5.7, and webOS 1 ships Qt 5.0.
    const QJsonValue value = source.value(QString::fromLatin1(key));
    if (value.isUndefined() || value.isNull()) {
        return QByteArray();
    }
    // toVariant() rather than toString(), so that `-p heapLog=1000` - which ares-launch
    // sends as the string "1000" - and --launch-params '{"heapLog":1000}' - a JSON number -
    // reach HeapLog as the same thing.
    return value.toVariant().toString().toUtf8();
}

}  // namespace

namespace {

}  // namespace

// The entry point's name belongs to the build, not to this file.
//
// An ordinary build compiles this once and it is main(). A compat build compiles it
// twice, once per Qt ABI, and each copy answers to a name of its own - everything from
// QGuiApplication down is ABI-specific, so main() is inside the seam rather than above
// it. app/compat.cpp is what then holds main() and chooses. The explicit visibility is
// because the halves compile with -fvisibility=hidden and this is the one symbol that
// must survive the sealing pass; see cmake/seal.cmake.
//
// The same seam decides who checks the Qt ABI. A half was chosen by app/compat.cpp before
// it was called, having asked the installed libQt5Quick which qreal it uses; a single-ABI
// build was never asked anything, and app/abiguard.cpp is that question for it. The guard
// is linked into rn-example and rn-official only, so the macro that is not the compat one
// is also the macro that has a guard to call - the two cannot get out of step, and a
// compat half cannot second-guess the choice already made above it.
#if defined(RN_WEBOS_ENTRY)
#define RN_WEBOS_MAIN \
    extern "C" __attribute__((visibility("default"))) int RN_WEBOS_ENTRY(int argc, char *argv[])
#define RN_WEBOS_CHECK_QT_ABI() ((void) 0)
#else
extern "C" void rn_webos_check_qt_abi();
#define RN_WEBOS_MAIN int main(int argc, char *argv[])
#define RN_WEBOS_CHECK_QT_ABI() rn_webos_check_qt_abi()
#endif

RN_WEBOS_MAIN {
    // Before the clock, because it may not return: a binary built for the other qreal is
    // not going to render anything worth timing. It costs a dlopen of a library the
    // executable's own DT_NEEDED has already mapped.
    RN_WEBOS_CHECK_QT_ABI();

    // First statement of the run proper: the clock everything below is reported against.
    facebook::react::webos::processStart();

    facebook::react::webos::installCrashHandler();
    // SAM gives a native app no console: stdout and stderr go nowhere, and an app that
    // fails at startup does so silently. This used to be answered by redirecting both into
    // /tmp/<appid>.log at every launch, and that is no longer the default - PmLog is. Every
    // glog line, React Native's own included, goes to the television's log through the sink
    // compat/glog_init.cpp installs a few statements below, which is where webOS itself logs
    // and what reaches /var/log/messages:
    //
    //   ares-shell -d <tv> -r "grep rn-app /var/log/messages"
    //
    // What the /tmp file cost was the reason to stop: /tmp on webOS is tmpfs, so it was RAM
    // the app was meant to be rendering with, and it was a log nobody outside that app's
    // jail could reach. Writing one on every launch, whether or not anyone would ever read
    // it, is not a decision a binary should be making for its user.
    //
    // RN_WEBOS_LOG=<path> still asks for one explicitly, because somebody debugging a set
    // by hand may well want the whole stream in a file they can pull off with ares-get:
    //
    //   ares-launch -d <tv> <appid>          nothing is redirected; the log is PmLog
    //   RN_WEBOS_LOG=/tmp/rn.log             stdout and stderr into that file, capped
    //   RN_WEBOS_LOG=-                       the same as unset
    //
    // The dash is kept only so that an invocation carrying it from when the redirect was
    // the default does not now create a file called "-" in the working directory. It means
    // what it always meant - leave the console alone - which is now what nothing means too.
    //
    // Whether stdout ended up in a file, which decides whether anything below needs to keep
    // an eye on how big that file has become.
    bool redirected = false;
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
        if (argc > 1 && argv[1] != nullptr && QByteArray(argv[1]).contains("propLog")) {
            qputenv("RN_WEBOS_PROPS", "1");
        }
        if (argc > 1 && argv[1] != nullptr && QByteArray(argv[1]).contains("glLog")) {
            qputenv("RN_WEBOS_GL", "1");
        }
        // Every key the window is given, before anything decides what to do with it. The
        // one diagnostic that had no launch parameter, which meant the only way to see the
        // remote's keys on a set was to run the binary by hand under jailer with the
        // environment set - and so the auto-repeat filter in KeyInput sat dead for as long
        // as it existed with nothing able to say so. See #19.
        if (argc > 1 && argv[1] != nullptr && QByteArray(argv[1]).contains("keyLog")) {
            qputenv("RN_WEBOS_KEYS", "1");
        }
        // What the JavaScript heap is doing, sampled from inside the process alongside
        // VmRSS so that the two describe the same instant. The one diagnostic here that
        // takes a value, because an interval is what makes it useful: `-p heapLog=1000`
        // samples every second, and a bare `-p heapLog=1` means the same thing.
        //
        //   ares-launch -d <device> <appid> -p heapLog=1000
        //   ares-launch -d <device> <appid> -p heapSnapshot=2000,180000 -p heapDir=/tmp/usb
        //
        // Set here and read once by platform/HeapLog.cpp; nothing is sampled, and no timer
        // exists, unless one of these is present. See platform/HeapLog.h.
        if (argc > 1 && argv[1] != nullptr) {
            const QByteArray interval = launchParameterValue(argv[1], "heapLog");
            if (!interval.isEmpty()) {
                qputenv("RN_WEBOS_HEAP", interval);
            }
            const QByteArray snapshots = launchParameterValue(argv[1], "heapSnapshot");
            if (!snapshots.isEmpty()) {
                qputenv("RN_WEBOS_HEAP_SNAPSHOT", snapshots);
            }
            // The self-watching collection trigger, which unlike everything else in this
            // block is ON unless this turns it OFF. `-p heapWatch=off` is how it is
            // measured against its own absence - same binary, same bundle, one parameter -
            // and the comma fields are for sweeping the two numbers that decide whether the
            // trade is worth taking on a set that was already only managing 13 fps. See
            // platform/HeapLog.h.
            //
            //   ares-launch -d <tv> <appid> -p heapWatch=off
            //   ares-launch -d <tv> <appid> -p heapWatch=5000,8,15000
            const QByteArray watch = launchParameterValue(argv[1], "heapWatch");
            if (!watch.isEmpty()) {
                qputenv("RN_WEBOS_HEAP_WATCH", watch);
            }
            // Where the .heapsnapshot files go. Worth having as a parameter rather than a
            // constant because the default is /tmp, which on a television is tmpfs - RAM -
            // and a snapshot of a real heap is megabytes of the memory being measured. A
            // USB stick is the honest place for them.
            const QByteArray directory = launchParameterValue(argv[1], "heapDir");
            if (!directory.isEmpty()) {
                qputenv("RN_WEBOS_HEAP_DIR", directory);
            }
            // How the GC is configured, which until #73 was one compiled-in constant and is
            // now a rule derived from /proc/meminfo - see platform/JSRuntimeFactory.cpp.
            // These exist because the two knobs that govern the SWING, OccupancyTarget and
            // ShouldReleaseUnused, cannot be chosen from a desktop: the host has thirty
            // times a television's memory and four times its frame rate, so the trade
            // between RSS and frames lands somewhere else entirely. They have to be swept on
            // the set, which means they have to be settable on the set, which means launch
            // parameters.
            //
            //   ares-launch -d <tv> <appid> -p gcOccupancy=0.75 -p gcRelease=youngAlways
            //   ares-launch -d <tv> <appid> -p gcMaxHeap=48        megabytes, not bytes
            //
            // Read once by heapConfiguration() while the runtime is being built, and printed
            // in full on the [heap] config line whether or not any of them was given, so a
            // trace always says which configuration produced it. Note there is deliberately
            // NO parameter for the /proc/meminfo path: the test hook that fakes a smaller
            // machine is an environment variable only, so nothing that can reach ares-launch
            // can make a television derive its heap from a file somebody wrote.
            static const struct {
                const char *parameter;
                const char *variable;
            } kGcKnobs[] = {
                    {"gcMaxHeap", "RN_WEBOS_GC_MAX_MB"},
                    {"gcInitHeap", "RN_WEBOS_GC_INIT_MB"},
                    {"gcMinHeap", "RN_WEBOS_GC_MIN_MB"},
                    {"gcOccupancy", "RN_WEBOS_GC_OCCUPANCY"},
                    {"gcRelease", "RN_WEBOS_GC_RELEASE"},
            };
            for (const auto &knob : kGcKnobs) {
                const QByteArray value = launchParameterValue(argv[1], knob.parameter);
                if (!value.isEmpty()) {
                    qputenv(knob.variable, value);
                }
            }
        }
        const QByteArray requested = qgetenv("RN_WEBOS_LOG");
        if (!requested.isEmpty() && requested != "-") {
            const std::string logPath = requested.toStdString();
            // Through JsLog rather than a freopen here, because that file needs a CEILING
            // and this is not the place to grow one. /tmp on webOS is tmpfs - RAM - and the
            // redirect used to be a plain freopen with no rotation and no cap, so an app
            // that logs once a second wrote a few megabytes a day of memory it never got
            // back. platform/JsLog.h owns both of this port's log files and the one rule
            // they share; capRedirectedStdio below is what enforces it.
            redirected = facebook::react::webos::redirectStdioToFile(logPath);
            if (!redirected) {
                // Nowhere to say this except the system log: stdout is whatever SAM handed
                // over and stderr is /dev/null, which is exactly the situation being
                // reported. It goes through PmLog and so lands in /var/log/messages, the
                // same place app/abiguard.cpp writes - this was a syslog(3) call, and
                // syslog puts a jailed app's line in /var/log/legacy-log instead, measured
                // on uh6100 (webOS 3.4.0). See platform/PmLog.h.
                //
                // Direct rather than through glog, for the same two reasons abiguard's
                // refusal is: it happens before gloginit::initialize below, and it has a
                // msgid of its own that somebody greps for by name - the sink would file it
                // under MAIN, along with everything else this file ever says.
                //
                //   ares-shell -d <tv> -r "grep '\[log\]' /var/log/messages"
                //
                // The helper's stderr copy is kept rather than suppressed: nothing else
                // here prints this, and in the by-hand case under jailer stderr is real and
                // is the only thing the operator is watching.
                rn_webos_report(
                        "RNLOGOPENFAIL",
                        "[log] could not open %s for writing - this app will produce no log. "
                        "Another app's jail user probably owns it; remove it and relaunch.",
                        logPath.c_str());
            }
        }
    }

    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    // The log, opened. Everything above this line that had something to say said it through
    // platform/PmLog.h directly, because there was nothing else yet; everything below it,
    // and every LOG() in ReactCommon, goes through glog and comes out in /var/log/messages
    // under the msgid of the file that wrote it. compat/glog_init.cpp is the sink and the
    // reasoning.
    //
    // After the redirect above rather than before, so that the RN_WEBOS_LOG file - when one
    // was asked for - already owns stderr by the time glog starts writing its copy there.
    // In a compat build this file is compiled twice into two sealed halves and only the
    // half matching the television's Qt ABI runs, so this is called once; glog itself is a
    // single archive linked into the executable after the halves, so there is one sink list
    // between them either way.
    facebook::react::gloginit::initialize(argc > 0 ? argv[0] : nullptr);

    // LG ships its QPA plugin as libwebos-wayland-egl.so, registered under both names.
    // Without this Qt looks for a plugin the TV does not have and exits.
    qputenv("QT_QPA_PLATFORM", "wayland");

    // The on-screen keyboard. LG's is MaliitServer, which speaks the wayland text-input
    // protocol, and Qt reaches it through the platform input context plugin the TV ships
    // at /usr/lib/plugins/platforminputcontexts. Without QT_IM_MODULE naming it, Qt loads
    // no input context at all and QInputMethod::show() is a silent no-op.
    qputenv("QT_IM_MODULE", "wayland");

    QGuiApplication app(argc, argv);

    // The log's ceiling, enforced. Nothing here can see the writes - they are fprintf calls
    // from every corner of this port and from glog underneath it, straight down a
    // descriptor - so the size is looked at on a timer instead, which costs one fstat every
    // ten seconds and bounds the file to within one interval's output of the ceiling. That
    // is the trade: a wrapper around every write would be exact and would also mean routing
    // every printf in the process through it.
    if (redirected) {
        auto *logCap = new QTimer(&app);
        logCap->setInterval(10000);
        QObject::connect(logCap, &QTimer::timeout, &app,
                         []() { facebook::react::webos::capRedirectedStdio(); });
        logCap->start();
    }

    // The application name is the app id, because that is where webOS looks for it.
    //
    // Qt defaults it to the executable's name, which for this port is "rn-example" - a
    // string the television has never heard of. The media pipeline reads it when it builds
    // a video connector and says so when it is wrong: `avc.video VideoConnector
    // appId[undefined]`, after which nothing is punched through and the picture has nowhere
    // to go. LG's own QtQuick video sample sets it as its second statement, which is the
    // clue that it matters.
    //
    // Absent, this stops rather than guessing. The id reaches three places that all have to
    // agree - Qt's application name, the surface SAM watches, and every luna call this app
    // makes - and the old fallback was the literal id of one of this repository's examples.
    // A third-party app that started without APPID would have registered on the service bus
    // as org.webosbrew.rn.example, stamped another app's id on its own surface, and been
    // very hard to explain. Refusing is the smaller failure, and it names the cause.
    // APPID is what SAM sets when it launches a native app - verified on a uh6100, where
    // the running process has APPID=org.webosbrew.rn.tvapi in its environment.
    //
    // Absent, this stops rather than guessing. The id reaches three places that must agree:
    // Qt's application name, which the media pipeline reads when it builds a video
    // connector; the surface SAM watches, which it expires after 30 seconds if unstamped;
    // and every luna call this app makes. The old fallback was the literal id of one of
    // this repository's examples, so an app that lost its id would have registered on the
    // service bus as org.webosbrew.rn.example and answered for another app entirely.
    // Refusing is the smaller failure, and it names the cause.
    const QByteArray launchedAs = qgetenv("APPID");
    if (launchedAs.isEmpty()) {
        fprintf(stderr,
                "No APPID in the environment, which is what the application manager sets\n"
                "when it launches an app. Nothing here can invent it: the id names this app\n"
                "on the luna service bus and stamps the surface SAM watches, so guessing\n"
                "would mean answering for some other app.\n"
                "\n"
                "  ares-launch -d <device> <your.app.id>\n"
                "\n"
                "or set APPID to the id in appinfo.json to run it by hand for debugging.\n");
        return 1;
    }
    app.setApplicationName(QString::fromUtf8(launchedAs));

    QQuickWindow window;
    // On the render thread with the context current, which is the only place the driver
    // will answer. Direct connection for the same reason.
    QObject::connect(&window, &QQuickWindow::sceneGraphInitialized, &window,
                     [] { facebook::react::webos::reportOpenGLCapabilities(); },
                     Qt::DirectConnection);
    // Transparent, and with an alpha channel to be transparent *in*. A video plane sits
    // behind this surface, and the compositor can only show it where the app has left a
    // hole - punching through is a request about a region, but the pixels in that region
    // still have to be see-through. An app that wants a background paints one, in its own
    // root view, which is what every React Native app does anyway.
    // Default-constructed rather than QSurfaceFormat::defaultFormat(), which arrived in
    // Qt 5.4 and is absent on webOS 1. Nothing here calls setDefaultFormat, so there is no
    // application-wide format to inherit and the two are the same object.
    QSurfaceFormat surfaceFormat;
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
    // Cannot be empty: main() refused to start without it.
    webos::setAppId(&window, QString::fromUtf8(launchedAs));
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
    //
    // "When one was named" is not the same as "when a launch parameter said so": a served
    // bundle is executed with the whole of JSI behind it, and SAM launch parameters are
    // reachable by anything on the set that can talk to the service bus. So devServer= is
    // honoured only for a developer-mode install - see devServerParameterAllowed() in
    // platform/DevServer.h, and issue #55. On a retail install this returns empty and the
    // packaged bundle is the only bundle, which is also why no outbound request is made.
    const std::string served =
            facebook::react::webos::devServerBundleUrl(host.launchParameters());
    // Bytecode when it is there, source otherwise. Hermes reads a .hbc by mapping it -
    // there is nothing to parse - and on this television that is the difference between a
    // first frame at 951 ms and one at 199 ms, measured with -p ... and [startup] below.
    // The source bundle stays the fallback so that a build without hermesc still runs.
    QString bundle = bundlePath(QStringLiteral("bundle.webos.hbc"));
    // The member form, not the static one: QFileInfo::exists(QString) is Qt 5.2.
    if (!QFileInfo(bundle).exists()) {
        bundle = bundlePath(QStringLiteral("bundle.webos.js"));
    }

    if (served.empty() || !host.loadBundleFromServer(served)) {
        if (!served.empty()) {
            LOG(WARNING) << "[dev] falling back to the packaged bundle";
        }
        if (!host.loadBundle(bundle.toStdString())) {
            LOG(ERROR) << "cannot read " << qPrintable(bundle);
            return 1;
        }
    }

    // What an app means by "active": it has the screen. On a television that is the
    // window being exposed - SAM gives the surface away when another app comes forward,
    // and a viewer pressing Home should stop a video rather than leave it playing unseen.
    //
    // Read off the window rather than pushed by it, because QWindow::activeChanged and
    // QWindow::visibilityChanged are both Qt 5.1 and webOS 1 ships Qt 5.0. The events that
    // precede those signals go back to 5.0, and so do isActive(), isVisible() and
    // windowState() - and each of them is already settled by the time the event is
    // delivered, so reading in a filter gives the same answer the signal would have
    // carried. Which of the two rules applies still depends on which event arrived, as it
    // did when they were two separate connections.
    auto *watcher = new WindowStateWatcher(&host, &window);
    window.installEventFilter(watcher);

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
            LOG(INFO) << "[fps] " << *frames;
            *frames = 0;
        });
        report->start();
    }

    window.showFullScreen();

    // React's work arrives on the event loop by itself - the RuntimeScheduler posts through
    // the message queue, and timers are Qt timers. What still needs asking for is the
    // microtask checkpoint React 19 renders inside, so that happens once a frame.
    // The registered component's name, which is the app's to choose rather than this
    // runtime's. It used to be hardcoded to "WebOSExample", so every consumer had to
    // register their root under the name of one of this repository's examples - an
    // internal detail leaking into every app built on the platform.
    //
    // appinfo.json is where a webOS app already describes itself, so the name lives there
    // too, under "rnComponent". scripts/package-webos.js writes it. Absent, it is the old
    // name, so an app packaged before this keeps working.
    QString component = QStringLiteral("WebOSExample");
    QFile appinfo(bundlePath(QStringLiteral("appinfo.json")));
    if (appinfo.open(QIODevice::ReadOnly)) {
        const QJsonObject info =
                QJsonDocument::fromJson(appinfo.readAll()).object();
        // toString(QString()) - see the note on the id above.
        const QString named = info.value(QStringLiteral("rnComponent")).toString(QString());
        if (!named.isEmpty()) {
            component = named;
        }
    }
    host.startSurface(component.toStdString(), 1920, 1080);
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
