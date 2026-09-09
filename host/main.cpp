// The renderer, on this machine.
//
// Same React instance, same Fabric mounting, same QQuickItems as the television build -
// everything in platform/ except LunaService, which a desktop cannot honour and which
// platform/LunaService.host.cpp answers for instead.
//
// What is deliberately absent: no SAM lifecycle, no shell surface, no key mask, no crash
// handler, no ipk. Those are a television's concerns and none of them are what anyone
// wants to iterate on. What is here is a window, a bundle, and the remote's keys mapped
// to the arrow keys and Enter, so that the focus and paint paths can be worked on with a
// debugger attached and a rebuild measured in seconds.
//
// This target does not get a vote on what works. The desktop's Qt is 5.15 and the
// television's is 5.12.3, so an API that arrived in between builds cleanly here and fails
// against the firmware symbol table on the target - which is what qt5/ is for. Run the
// target build before believing anything.
//
//   cmake -B build-host -G Ninja -DRN_WEBOS_HOST=ON
//   cmake --build build-host --target rn-host
//   ./build-host/host/rn-host --bundle build/bundle/example/bundle.webos.js
//
#include <QtCore/QCommandLineParser>
#include <QtCore/QElapsedTimer>
#include <QtCore/QVector>
#include <QtCore/QTimer>
#include <QtCore/QMap>
#include "CrashHandler.h"

#include <QtGui/QImage>
#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QWheelEvent>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include "DevServer.h"
#include "MountingManager.h"
#include "JsLog.h"
#include "ReactHost.h"

#include <folly/json.h>
#include <glog/logging.h>

#include <cstdio>
#include <cstdlib>
#include <functional>

namespace {

// The keys --type and --hold both understand, by name. Shared rather than copied, so that
// a key reachable by one flag is reachable by the other - holding is only interesting for
// keys somebody would actually hold, and those are exactly the named ones: OK, and the
// arrows.
const QMap<QString, int> &namedKeys() {
    static const QMap<QString, int> named{
            {QStringLiteral("down"), Qt::Key_Down},
            {QStringLiteral("up"), Qt::Key_Up},
            {QStringLiteral("left"), Qt::Key_Left},
            {QStringLiteral("right"), Qt::Key_Right},
            {QStringLiteral("enter"), Qt::Key_Return},
            {QStringLiteral("back"), Qt::Key_Backspace},
            {QStringLiteral("tab"), Qt::Key_Tab},
            // The media keys, which the focus manager never consumes and which therefore
            // reach JavaScript as `webosKey` - the only keys that can exercise
            // useTVEventHandler from here. A television remote has colour buttons too, but
            // those are LG vendor codes rather than Qt ones and are not reachable through
            // QKeySequence.
            {QStringLiteral("play"), Qt::Key_MediaPlay},
            {QStringLiteral("pause"), Qt::Key_MediaPause},
            {QStringLiteral("stop"), Qt::Key_MediaStop},
            {QStringLiteral("next"), Qt::Key_MediaNext},
            {QStringLiteral("previous"), Qt::Key_MediaPrevious},
    };
    return named;
}

// "enter", "{enter}" or "a" - a name from the table above, with or without the braces
// --type wants around it, or a single character. 0 when it is neither.
int keyFromSpec(const QString &spec) {
    QString name = spec.trimmed();
    if (name.startsWith(QLatin1Char('{')) && name.endsWith(QLatin1Char('}'))) {
        name = name.mid(1, name.length() - 2);
    }
    const QMap<QString, int> &named = namedKeys();
    if (named.contains(name.toLower())) {
        return named.value(name.toLower());
    }
    if (name.length() == 1) {
        return QKeySequence(name.at(0))[0];
    }
    return 0;
}

}  // namespace

int main(int argc, char *argv[]) {
    // glog, started here rather than through compat/glog_init.cpp - and that is the whole
    // point of doing it by hand.
    //
    // platform/ is shared with the television build and logs through glog now, so this has
    // to happen before the first LOG(): glog prints `WARNING: Logging before
    // InitGoogleLogging() is written to STDERR` otherwise, once, into the output the
    // conformance suites read.
    //
    // What it must NOT do is install the PmLog sink gloginit::initialize() installs. There
    // is no libPmLogLib.so.3 on a development desktop, so platform/PmLog.h would fall
    // through to syslog(3) and this target would spray a developer's system log every time
    // anyone ran it. A desktop has a real console; stderr is the right and only
    // destination, which is exactly the half of that function this takes.
    google::InitGoogleLogging(argv[0]);
    FLAGS_logtostderr = true;

    // The same handler the television installs. A segfault on a desktop is no more
    // legible by default, and sharing it is the only way to know the unwinder works
    // without crashing a set on purpose.
    facebook::react::webos::installCrashHandler();

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("rn-host"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
            "React Native for webOS, rendered on this machine instead of a television.");
    parser.addHelpOption();
    const QCommandLineOption bundleOption(
            {"b", "bundle"}, "Bundle to load - .js or .hbc.", "path",
            QStringLiteral("build/bundle/example/bundle.webos.js"));
    const QCommandLineOption serverOption(
            {"s", "dev-server"}, "Load from Metro instead, e.g. 127.0.0.1:8081.", "host");
    const QCommandLineOption entryOption(
            {"e", "entry"}, "Entry to ask the dev server for.", "module",
            QStringLiteral("index"));
    // 1920x1080, because that is what a television is and everything this port draws is
    // sized for it: the defaults read out of Enact are that panel's pixels, and a window
    // that is not it makes every comparison a conversion. Still a flag, because a renderer
    // bug that only shows at another size is worth being able to reach.
    const QCommandLineOption sizeOption({"S", "size"}, "Window size, WxH.", "size",
                                        QStringLiteral("1920x1080"));
    // What SAM hands a television app as argv[1] and what a desktop has to invent. Until
    // there was a way to pass these, nothing that reads a launch parameter could be
    // exercised off a set at all - which covers the deep link an app is launched with, the
    // props its root component is given, and the three development-only keys that decide
    // where the bundle comes from.
    //
    //   --launch-param contentId=12345           repeatable, assembled into the nested
    //                                            form that modern SAM sends
    //   --launch-params '{"contentId":"12345"}'  the payload verbatim, which is how the
    //                                            flat webOS 3 shape gets exercised - SAM's
    //                                            own fields, @-prefixed keys and all
    //
    // Both go through ReactHost::setLaunchArguments, so what the desktop normalises is
    // what a television normalises; see launchParametersFrom in platform/ReactHost.cpp for
    // why there are two shapes to normalise. A --launch-param value that parses as JSON is
    // passed on as JSON, so `fastRefresh=true` is a boolean and `count=3` is a number;
    // anything else is a string, which is what ares-launch -p actually sends.
    const QCommandLineOption launchParamOption(
            "launch-param", "Launch parameter, key=value (repeatable).", "key=value");
    const QCommandLineOption launchParamsOption(
            "launch-params", "The whole SAM launch payload as JSON - nested or flat.",
            "json");
    parser.addOption(bundleOption);
    parser.addOption(serverOption);
    parser.addOption(entryOption);
    parser.addOption(sizeOption);
    parser.addOption(launchParamOption);
    parser.addOption(launchParamsOption);
    // Grabbing the window is how this target proves what it drew. Effects now live in
    // scene graph materials, so there is no QImage to inspect on the way past - the only
    // honest check is the rendered frame, and on a headless or Wayland desktop no external
    // screenshot tool can reach it.
    const QCommandLineOption grabOption("grab", "Save a PNG of the window and exit.", "path");
    const QCommandLineOption grabAfterOption("grab-after", "Milliseconds to wait first.",
                                             "ms", QStringLiteral("2000"));
    parser.addOption(grabOption);
    parser.addOption(grabAfterOption);

    // A sequence of grabs rather than one, for the things a single frame cannot show: a
    // transition, a fade, anything that is only wrong while it is moving. --grab then names
    // a pattern, %1 being the frame number.
    //
    // It has to be Qt doing the grabbing. An external recorder cannot see this window at
    // all - the scene graph draws through OpenGL, and a GL surface does not appear in an
    // X11 screen capture, which is how an afternoon went into an ffmpeg recording that
    // turned out to be six seconds of black. Stitching separate runs together does not work
    // either: each process starts a few milliseconds differently and the frames do not
    // belong to one animation, which looks convincing and is not.
    const QCommandLineOption grabEveryOption("grab-every",
                                             "With --grab as a %1 pattern: grab a frame this "
                                             "often, in milliseconds.", "ms");
    const QCommandLineOption grabCountOption("grab-count", "How many frames to grab.", "n",
                                             QStringLiteral("20"));
    // Frames are buffered until the sequence ends, so this is what keeps a long capture out
    // of swap: a 1920x1080 frame is 8MB, and 0.5 takes that to 2.
    // The root component's name, as passed to AppRegistry.registerComponent. Defaults to
    // this repository's examples so nothing here needs a flag.
    const QCommandLineOption componentOption("component", "Registered component to start.",
                                             "name", QStringLiteral("WebOSExample"));
    parser.addOption(componentOption);

    const QCommandLineOption grabScaleOption("grab-scale", "Scale each frame by this before "
                                             "keeping it (0-1).", "factor",
                                             QStringLiteral("1.0"));
    parser.addOption(grabEveryOption);
    parser.addOption(grabCountOption);
    parser.addOption(grabScaleOption);

    // Typing, for the same reason as --grab: a text input cannot be checked by looking at
    // it. autoCapitalize, maxLength and readOnly are all rules about what happens to a
    // keystroke, and a screenshot of a field nobody has typed into proves none of them.
    // Keys go to the window, which is where a real one would arrive.
    const QCommandLineOption typeOption("type", "Type this text before grabbing.", "text");
    const QCommandLineOption typeAfterOption("type-after", "Milliseconds to wait first.",
                                             "ms", QStringLiteral("1500"));
    parser.addOption(typeOption);
    parser.addOption(typeAfterOption);

    // Committing text the way LG's on-screen keyboard does, which --type cannot reach.
    //
    // A television types through an input method, not through key events: Maliit sends a
    // QInputMethodEvent and the field reads commitString() out of it. That is a different
    // function from keyPressEvent and a different set of rules - the commit goes in at the
    // cursor, and replacementStart/Length name a range relative to that cursor - so
    // everything about it was unreachable from a desktop, and the bug where a commit was
    // APPENDED rather than inserted survived because nothing here could produce one.
    //
    //   --commit "xy"                     type xy at the caret, as the keyboard would
    //   --commit "s:-2:2"                 replace 2 characters starting 2 before the caret
    //
    // The second form is what a predictive keyboard does when it corrects a word behind the
    // caret, and it is the case that deletes the wrong characters when the range is measured
    // from the wrong end.
    const QCommandLineOption commitOption(
            "commit", "Commit text through the input method: \"<text>\" or "
                      "\"<text>:<replaceFrom>:<replaceLength>\" (repeatable).", "spec");
    const QCommandLineOption commitAfterOption("commit-after", "Milliseconds to wait first.",
                                               "ms", QStringLiteral("1500"));
    parser.addOption(commitOption);
    parser.addOption(commitAfterOption);

    // HOLDING a key, which --type cannot do: it posts a press and a release back to back,
    // and a press with no duration is not a press anyone can make with a thumb. Everything
    // about a held button - onLongPress, delayLongPress, and the auto-repeat filter in
    // KeyInput that turned out never to have fired - was unreachable from here, which is
    // why it went unmeasured for as long as it did (#19).
    //
    //   --hold "enter,1000"                 OK held for a second
    //   --hold "down,3000" --hold-repeat 40 an arrow held while the platform repeats it
    //
    // Repeatable, and holds run one after another in the order given.
    const QCommandLineOption holdOption("hold", "Hold a key: \"<key>,<ms>\" (repeatable). "
                                                "Key names are --type's, in or out of braces.",
                                        "key,ms");
    const QCommandLineOption holdAfterOption("hold-after", "Milliseconds to wait first.", "ms",
                                             QStringLiteral("1500"));
    // Auto-repeat as this platform actually delivers it, which is the only reason this
    // option exists. LG's compositor re-sends a held key as a fresh wl_keyboard.key with
    // state=pressed and no release between, so Qt marks NONE of them isAutoRepeat() -
    // measured on uh6100 as 70 downs and 1 up for a three-second hold of ENTER. Sending
    // plain KeyPress events during the hold reproduces that here rather than modelling the
    // flagged repeats of a desktop, which this stack never sees.
    const QCommandLineOption holdRepeatOption("hold-repeat",
                                              "Re-send an unflagged KeyPress this often "
                                              "during a hold. 0 disables.",
                                              "ms", QStringLiteral("0"));
    parser.addOption(holdOption);
    parser.addOption(holdAfterOption);
    parser.addOption(holdRepeatOption);

    // Clicking, for the same reason as --type: hitSlop and pointerEvents are rules about
    // where a press counts, and a screenshot cannot show where a press would have landed.
    // Deliberate crash, so the backtrace can be checked without waiting for a real one.
    const QCommandLineOption crashOption("crash", "Segfault after this many milliseconds.",
                                         "ms");
    parser.addOption(crashOption);

    // Going to the background, which on a television is somebody pressing Home and here is
    // nothing at all: a desktop window under QT_QPA_PLATFORM=offscreen is never deactivated
    // by anything, so QWindow::activeChanged - the signal the line below hangs the state
    // change on - never fires and the backgrounded path cannot be reached from this target
    // at all. That path now COLLECTS (see ReactHost::setApplicationActive), which is a
    // behaviour rather than a report, and a behaviour that can only be exercised on
    // hardware is a behaviour that gets shipped untested.
    //
    // So this synthesises the transition, the same way --type synthesises a keystroke and
    // --click a press: background at <ms>, foreground again 2 s later, so one run shows the
    // collection AND that the app comes back.
    const QCommandLineOption backgroundOption("background",
                                              "Go to the background after this many "
                                              "milliseconds, and return 2 s later.", "ms");
    parser.addOption(backgroundOption);

    // Dragging, because a snap only happens on release and a click has no travel. Sent as
    // press, a few moves, then release - the same shape a real gesture has, and enough for
    // the drag slop to be exceeded.
    const QCommandLineOption dragOption("drag", "Drag x1,y1 to x2,y2.", "x1,y1,x2,y2");
    // How long to leave between the moves, because a gesture with no time in it has no
    // speed in it. The eight moves used to go out inside a single event-loop callback, so
    // every interval between them was zero milliseconds - fine for a snap, which only needs
    // the travel, and useless for onScrollEndDrag's `velocity`, which is a distance divided
    // by exactly that interval. Zero keeps the old instantaneous behaviour, so nothing that
    // already uses --drag changes.
    const QCommandLineOption dragStepOption("drag-step",
                                            "Milliseconds between the moves of a --drag.",
                                            "ms", QStringLiteral("0"));

    // Turning the wheel, which no other flag can stand in for. A wheel is not a small drag:
    // it arrives as QWheelEvent, it is delivered by a different path through QQuickWindow
    // than a press is, and until WebOSScrollView overrode wheelEvent nothing in this port
    // saw one at all. The deltas are Qt's own - eighths of a degree, 120 to a detent - so
    // "one notch down" is 0,-120 and the flag reads the way the event does.
    const QCommandLineOption wheelOption("wheel", "Turn the wheel at x,y by dx,dy in "
                                                  "eighths of a degree (repeatable).",
                                         "x,y,dx,dy");
    // Notches spread out in time, for the same reason --drag-step exists: a wheel that
    // stops turning is what triggers the settle, and a burst delivered inside one callback
    // is a single turn however many notches are in it.
    const QCommandLineOption wheelStepOption("wheel-step",
                                             "Milliseconds between the notches of --wheel.",
                                             "ms", QStringLiteral("0"));

    const QCommandLineOption clickOption("click", "Click at x,y (repeatable).", "x,y");
    parser.addOption(dragOption);
    parser.addOption(dragStepOption);
    parser.addOption(wheelOption);
    parser.addOption(wheelStepOption);
    const QCommandLineOption clickAfterOption("click-after", "Milliseconds to wait first.",
                                              "ms", QStringLiteral("1500"));
    parser.addOption(clickOption);
    parser.addOption(clickAfterOption);

    // Did the app start? Nothing automated ever asked before this.
    //
    // The workflows bundle every example, cross-compile the native half, seal it and check
    // every symbol it needs against LG's firmware dumps - and not one of those steps runs a
    // line of JavaScript. A duplicated react-native in node_modules split the view-config
    // registry so that every bundle died on its first <Text>, and both workflows were green
    // on it; it was found by starting rn-host by hand.
    //
    // So: run for a while, then answer. Two questions, because either alone can be passed
    // by an app that is broken:
    //
    //   did JavaScript report an error   React reports a render that threw through
    //                                    console.error - see ReactHost::jsErrorCount
    //   did anything mount               a tree that throws while rendering mounts nothing,
    //                                    quietly, and an error nobody printed is invisible
    //
    // --smoke rather than a mode of --grab: it needs no window contents, and so it runs
    // under QT_QPA_PLATFORM=offscreen, on a runner with no display at all.
    const QCommandLineOption smokeOption("smoke",
                                         "Run for this long, then exit non-zero unless the "
                                         "app mounted views and reported no errors.", "ms");
    const QCommandLineOption smokeViewsOption("smoke-views",
                                              "How many mounted items --smoke should insist "
                                              "on.", "n", QStringLiteral("1"));
    parser.addOption(smokeOption);
    parser.addOption(smokeViewsOption);

    // React Native's dev overlay - LogBox's notification strip - and whether it is allowed
    // to draw over the app.
    //
    // A development bundle installs LogBox during InitializeCore and mounts that strip for
    // every console.warn and console.error the app makes. It is not part of the app, and
    // it ruins all three things this target is for at once: it is in the frame --grab was
    // asked to measure (measured here at 1900x199 across the top, two thirds of the way to
    // the middle of a 1080p window, over whatever the app had drawn there); it mounts
    // QQuickItems that --smoke counts as the app's own, so an app that rendered nothing but
    // a warning can pass "did anything mount"; and it arrives as a SIBLING of the root
    // rather than inside it, because React Native flattens the views it marks collapsable,
    // so FocusManager reads it as content and --type can move the focus into a Dismiss
    // button. Measured with `-p focusLog=1`: an ordinary app arrives with no container at
    // all - `root children=13`, the app's own buttons and LogBox's strip all siblings of
    // each other - and LogBox, being last, is genuinely last in reading order. The rule
    // that saves a navigator here cannot save a flattened app: focus is contained only by a
    // frontmost root child that covers the whole screen, and such an app has none. See
    // platform/FocusManager.cpp:291.
    //
    // Hence `auto`, meaning suppressed under --grab and --smoke and drawn otherwise. That
    // is a default with a rule behind it rather than a preference: those two flags are the
    // only ones that say "nobody is watching this, a machine is reading the result", and a
    // measurement taken through the dev furniture is a measurement of the dev furniture.
    // Every other run - a person with a window open, --dev-server and Fast Refresh - has
    // someone there to read the strip, and keeps it.
    //
    // `on` overrides that, for the case the automatic rule cannot serve: grabbing a frame
    // OF the overlay, which is the only way to check that LogBox itself still renders on
    // this platform. `off` overrides the other way, for an interactive run against a dev
    // bundle where the strip is simply in the way of the thing being looked at.
    //
    // Nothing is lost either way. Suppression stops LogBox drawing, not console.warn and
    // console.error: both still print to stderr as [js warn] and [js error] exactly as
    // before, --smoke counts and reports them, and --log-file writes them down.
    const QCommandLineOption devOverlayOption("dev-overlay",
                                              "Let LogBox draw over the app: auto, on, off. "
                                              "auto suppresses it for --grab and --smoke.",
                                              "when", QStringLiteral("auto"));
    parser.addOption(devOverlayOption);

    // Everything JavaScript said, in a file, timestamped.
    //
    // stderr already has it - the console binding in platform/ReactHost.cpp prints every
    // console call as it happens and ExceptionsManager prints every error, which is where
    // a warning should be caught, in the output of the run that produced it. This is for
    // the machine where that stream has no reader: SAM sends a native webOS app's stdout
    // and stderr nowhere, and they do not reach /var/log/messages on at least some
    // firmware, so an app that fails at startup fails silently - which is the whole reason
    // app/main.cpp redirects both into a file under /tmp before anything else runs. On a
    // television the line explaining a failure is otherwise written into a void. Appended rather than truncated, because the
    // run worth reading is usually the one before the restart.
    const QCommandLineOption logFileOption("log-file",
                                           "Also write every console message, error and "
                                           "unhandled rejection here, with timestamps.",
                                           "path");
    parser.addOption(logFileOption);
    // The fonts an app ships. On a television these are in the ipk and the runtime finds
    // them beside the executable; here the executable is build-host/host/rn-host and the
    // app is a bundle passed by path, so there is nowhere for the runtime to look and the
    // directory has to be said out loud. Without this the desktop could not exercise an
    // app's own fonts at all, and a font bug would only be reachable on a set.
    const QCommandLineOption fontsOption("fonts",
                                         "Directory of .ttf/.otf files to register, as an "
                                         "ipk's fonts/ would be.", "dir");
    parser.addOption(fontsOption);
    // The native modules an app ships as .so files, for the same reason --fonts exists: on
    // a television they are at <appdir>/lib/modules and the runtime finds them beside the
    // executable, but here the executable is build-host/host/rn-host and the app is a
    // bundle passed by path, so there is nowhere for the runtime to look. Without this the
    // whole loader - the ABI checks, the registrar, the refusals - would be reachable only
    // on a set, which is exactly the position that makes a mechanism go untested.
    const QCommandLineOption modulesOption("modules",
                                           "Directory of native module .so files and their "
                                           "sidecar .json, as an ipk's lib/modules/ would "
                                           "be.", "dir");
    parser.addOption(modulesOption);
    parser.process(app);

    // Read by platform/FontRegistry.cpp when ReactHost is constructed, a few dozen lines
    // below. Through the environment rather than a call, because on a television the same
    // registration runs inside a compat build's ABI seam and main() is outside it - see
    // registerApplicationFonts.
    if (parser.isSet(fontsOption)) {
        qputenv("RN_WEBOS_FONTS", parser.value(fontsOption).toLocal8Bit());
    }
    // Read by platform/ReactHost.cpp's loadNativeModules, through the environment for the
    // reason above it: on a television the same registration runs inside a compat build's
    // ABI seam, and main() is outside it.
    if (parser.isSet(modulesOption)) {
        qputenv("RN_WEBOS_MODULES", parser.value(modulesOption).toLocal8Bit());
    }

    if (parser.isSet(logFileOption)) {
        const QString path = parser.value(logFileOption);
        if (!facebook::react::webos::openJsLogFile(path.toStdString())) {
            fprintf(stderr, "[host] could not open %s for logging\n", qPrintable(path));
            return 1;
        }
        fprintf(stderr, "[host] logging JavaScript to %s\n", qPrintable(path));
    }

    // Decided before the host is constructed, and not a moment later: the flag reaches
    // JavaScript as a global installed with the rest of the runtime's bindings, and LogBox
    // reads it while InitializeCore runs, which is the first thing any bundle does.
    const QString devOverlay = parser.value(devOverlayOption);
    if (devOverlay != QLatin1String("auto") && devOverlay != QLatin1String("on") &&
        devOverlay != QLatin1String("off")) {
        fprintf(stderr, "[host] --dev-overlay takes auto, on or off, not %s\n",
                qPrintable(devOverlay));
        return 1;
    }
    const bool automated = parser.isSet(grabOption) || parser.isSet(smokeOption);
    const bool suppressDevOverlay = devOverlay == QLatin1String("off") ||
                                    (devOverlay == QLatin1String("auto") && automated);
    facebook::react::webos::ReactHost::setTestRun(suppressDevOverlay);

    const QStringList wh = parser.value(sizeOption).split(QLatin1Char('x'));
    const int width = wh.value(0).toInt() > 0 ? wh.value(0).toInt() : 1920;
    const int height = wh.value(1).toInt() > 0 ? wh.value(1).toInt() : 1080;

    QQuickWindow window;
    window.setTitle(QStringLiteral("react-native-webos (host)"));
    // The same GL report the television prints, so the probe itself can be checked here
    // before it is trusted there.
    QObject::connect(&window, &QQuickWindow::sceneGraphInitialized, &window,
                     [] { facebook::react::webos::reportOpenGLCapabilities(); },
                     Qt::DirectConnection);
    window.resize(width, height);
    // The television clears to transparent so video can show through a punched hole; here
    // there is no video plane and no compositor behind, so an opaque window is honest.
    window.setColor(Qt::black);

    // Before the host is constructed, not after: ReactHost reads APPID in its constructor
    // and bakes it into its luna subscriptions there, so a setter called on the next line
    // would have renamed the string and nothing else. On this target luna is a stub and it
    // could not matter, which is exactly why it was worth removing rather than leaving as a
    // trap for the device build to fall into.
    qputenv("APPID", "org.webosbrew.rn.host");

    facebook::react::webos::ReactHost host(window.contentItem());
    host.setScreenSize(QSize(width, height));

    // Before the bundle loads, exactly where app/main.cpp does it: __webosLaunchParameters
    // is installed with the runtime's other globals, and an app reading it while its
    // modules evaluate has to find the real thing already there.
    if (parser.isSet(launchParamsOption) || parser.isSet(launchParamOption)) {
        std::string payload;
        if (parser.isSet(launchParamsOption)) {
            payload = parser.value(launchParamsOption).toStdString();
        } else {
            folly::dynamic parameters = folly::dynamic::object;
            for (const QString &pair : parser.values(launchParamOption)) {
                const int split = pair.indexOf(QLatin1Char('='));
                if (split <= 0) {
                    fprintf(stderr, "[host] --launch-param wants key=value, not \"%s\"\n",
                            qPrintable(pair));
                    return 1;
                }
                const std::string key = pair.left(split).toStdString();
                const std::string value = pair.mid(split + 1).toStdString();
                try {
                    parameters[key] = folly::parseJson(value);
                } catch (const std::exception &) {
                    parameters[key] = value;
                }
            }
            payload = folly::toJson(folly::dynamic::object("parameters", parameters));
        }
        fprintf(stderr, "[host] launch payload %s\n", payload.c_str());
        host.setLaunchArguments(payload);
    }

    bool loaded = false;
    if (parser.isSet(serverOption)) {
        std::string url = parser.value(serverOption).toStdString();
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
            url = "http://" + url;
        }
        url += "/" + parser.value(entryOption).toStdString() +
               ".bundle?platform=webos&dev=true&hot=true&minify=false";
        fprintf(stderr, "[host] %s\n", url.c_str());
        loaded = host.loadBundleFromServer(url);
    }
    if (!loaded) {
        const QString bundle = parser.value(bundleOption);
        // The member form, not the static one: QFileInfo::exists(QString) is Qt 5.2.
        if (!QFileInfo(bundle).exists()) {
            fprintf(stderr,
                    "[host] no bundle at %s\n"
                    "       build one:  cmake --build build --target rn-example-bundle\n"
                    "       or serve:   --dev-server 127.0.0.1:8081\n",
                    qPrintable(bundle));
            return 1;
        }
        fprintf(stderr, "[host] %s\n", qPrintable(bundle));
        loaded = host.loadBundle(bundle.toStdString());
    }
    if (!loaded) {
        fprintf(stderr, "[host] the bundle would not load\n");
        return 1;
    }

    QObject::connect(&window, &QWindow::activeChanged,
                     [&host, &window]() { host.setApplicationActive(window.isActive()); });

    if (parser.isSet(backgroundOption)) {
        const int atMs = parser.value(backgroundOption).toInt();
        QTimer::singleShot(atMs, &window, [&host, &window]() {
            fprintf(stderr, "[host] backgrounding\n");
            host.setApplicationActive(false);
            QTimer::singleShot(2000, &window, [&host]() {
                fprintf(stderr, "[host] foregrounding\n");
                host.setApplicationActive(true);
            });
        });
    }

    host.attachKeyInput(&window);
    window.show();

    // The same surface name the television starts, so an app needs no host-specific entry.
    // Matches the packaged runtime, which reads this from appinfo.json - see app/main.cpp.
    // Here it is a flag, because the desktop host has no appinfo to read.
    host.startSurface(parser.value(componentOption).toStdString(), width, height);
    host.enableFastRefresh();

    if (parser.isSet(crashOption)) {
        QTimer::singleShot(parser.value(crashOption).toInt(), &window, [] {
            volatile int *nowhere = nullptr;
            *nowhere = 1;
        });
    }

    if (parser.isSet(dragOption)) {
        const QStringList n = parser.value(dragOption).split(QLatin1Char(','));
        const QPointF from(n.value(0).toDouble(), n.value(1).toDouble());
        const QPointF to(n.value(2).toDouble(), n.value(3).toDouble());
        const int stepMs = parser.value(dragStepOption).toInt();
        QTimer::singleShot(parser.value(clickAfterOption).toInt(), &window,
                           [&window, from, to, stepMs]() {
                               auto send = [&window](QEvent::Type type, const QPointF &at,
                                                     Qt::MouseButton button,
                                                     Qt::MouseButtons buttons) {
                                   QMouseEvent event(type, at, at, button, buttons,
                                                     Qt::NoModifier);
                                   QCoreApplication::sendEvent(&window, &event);
                               };
                               send(QEvent::MouseButtonPress, from, Qt::LeftButton,
                                    Qt::LeftButton);
                               if (stepMs <= 0) {
                                   for (int step = 1; step <= 8; ++step) {
                                       const QPointF at = from + (to - from) * (step / 8.0);
                                       send(QEvent::MouseMove, at, Qt::NoButton,
                                            Qt::LeftButton);
                                   }
                                   send(QEvent::MouseButtonRelease, to, Qt::LeftButton,
                                        Qt::NoButton);
                                   return;
                               }
                               // Spread out in time, one timer per move rather than a loop
                               // with a sleep in it: sleeping would deliver the whole
                               // gesture without the event loop ever running between the
                               // moves, which is not what a pointer does and not what the
                               // code under test would see from one.
                               for (int step = 1; step <= 8; ++step) {
                                   const QPointF at = from + (to - from) * (step / 8.0);
                                   QTimer::singleShot(stepMs * step, &window,
                                                      [send, at]() {
                                                          send(QEvent::MouseMove, at,
                                                               Qt::NoButton, Qt::LeftButton);
                                                      });
                               }
                               QTimer::singleShot(stepMs * 9, &window, [send, to]() {
                                   send(QEvent::MouseButtonRelease, to, Qt::LeftButton,
                                        Qt::NoButton);
                               });
                           });
    }

    if (parser.isSet(wheelOption)) {
        const QStringList turns = parser.values(wheelOption);
        const int stepMs = parser.value(wheelStepOption).toInt();
        QTimer::singleShot(parser.value(clickAfterOption).toInt(), &window,
                           [&window, turns, stepMs]() {
                               int index = 0;
                               for (const QString &spec : turns) {
                                   const QStringList n = spec.split(QLatin1Char(','));
                                   const QPointF at(n.value(0).toDouble(),
                                                    n.value(1).toDouble());
                                   const QPoint angle(n.value(2).toInt(), n.value(3).toInt());
                                   auto send = [&window, at, angle]() {
                                       // pixelDelta empty and angleDelta filled, which is
                                       // what a notched wheel reports; a high-resolution
                                       // device fills in both and the renderer prefers the
                                       // pixels. NoScrollPhase is the ordinary mouse case -
                                       // phases belong to trackpads.
                                       QWheelEvent event(at, at, QPoint(), angle,
                                                         Qt::NoButton, Qt::NoModifier,
                                                         Qt::NoScrollPhase, false);
                                       QCoreApplication::sendEvent(&window, &event);
                                   };
                                   if (stepMs <= 0) {
                                       send();
                                   } else {
                                       QTimer::singleShot(stepMs * index, &window, send);
                                   }
                                   ++index;
                               }
                           });
    }

    if (parser.isSet(clickOption)) {
        const QStringList points = parser.values(clickOption);
        QTimer::singleShot(parser.value(clickAfterOption).toInt(), &window,
                           [&window, points]() {
                               for (const QString &spec : points) {
                                   const QStringList xy = spec.split(QLatin1Char(','));
                                   const QPointF at(xy.value(0).toDouble(),
                                                    xy.value(1).toDouble());
                                   QMouseEvent press(QEvent::MouseButtonPress, at, at,
                                                     Qt::LeftButton, Qt::LeftButton,
                                                     Qt::NoModifier);
                                   QMouseEvent release(QEvent::MouseButtonRelease, at, at,
                                                       Qt::LeftButton, Qt::NoButton,
                                                       Qt::NoModifier);
                                   QCoreApplication::sendEvent(&window, &press);
                                   QCoreApplication::sendEvent(&window, &release);
                               }
                           });
    }

    if (parser.isSet(typeOption)) {
        const QString text = parser.value(typeOption);
        QTimer::singleShot(parser.value(typeAfterOption).toInt(), &window, [&window, text]() {
            // Named keys in braces, so that one flag can move focus and type:
            //   --type "abc{down}def{enter}"
            // Focus on this platform moves by arrow key, so reaching the second field in a
            // form is {down} and nothing else.
            const QMap<QString, int> &named = namedKeys();
            auto send = [&window](int key, const QString &payload) {
                QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, payload);
                QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, payload);
                QCoreApplication::sendEvent(&window, &press);
                QCoreApplication::sendEvent(&window, &release);
            };

            for (int i = 0; i < text.length(); ++i) {
                if (text.at(i) == QLatin1Char('{')) {
                    const int close = text.indexOf(QLatin1Char('}'), i);
                    if (close > i) {
                        const QString name = text.mid(i + 1, close - i - 1).toLower();
                        if (named.contains(name)) {
                            send(named.value(name), QString());
                            i = close;
                            continue;
                        }
                    }
                }
                const QChar character = text.at(i);
                send(QKeySequence(character)[0], QString(character));
            }
        });
    }

    if (parser.isSet(commitOption)) {
        // Sent to the focus OBJECT rather than to the window, because that is where Qt
        // delivers an input-method event and the only thing that can answer
        // inputMethodQuery. A field that never took Qt's active focus has none, and the
        // commit goes nowhere - which is itself worth knowing when a test using this
        // silently asserts nothing.
        const QStringList specs = parser.values(commitOption);
        int at = parser.value(commitAfterOption).toInt();
        constexpr int gapBetweenCommits = 250;
        for (const QString &spec : specs) {
            QTimer::singleShot(at, &window, [spec, &window]() {
                QString text = spec;
                int replaceFrom = 0;
                int replaceLength = 0;
                // "<text>:<from>:<length>", parsed from the RIGHT so that text containing a
                // colon still works - only the trailing two fields are the range.
                const int lastColon = spec.lastIndexOf(QLatin1Char(':'));
                if (lastColon > 0) {
                    const int firstColon = spec.lastIndexOf(QLatin1Char(':'), lastColon - 1);
                    if (firstColon > 0) {
                        bool okFrom = false;
                        bool okLength = false;
                        const int from = spec.mid(firstColon + 1, lastColon - firstColon - 1)
                                                 .toInt(&okFrom);
                        const int length = spec.mid(lastColon + 1).toInt(&okLength);
                        if (okFrom && okLength) {
                            text = spec.left(firstColon);
                            replaceFrom = from;
                            replaceLength = length;
                        }
                    }
                }
                // The window's active focus item, not QGuiApplication::focusObject().
                // They are the same thing on a television and differ here: focusObject() is
                // the focus object of the application's focus WINDOW, and under xvfb there
                // is no window manager to activate a window, so it stays null while the item
                // inside genuinely holds active focus. Qt delivers an input-method event to
                // the active focus item of the window it arrives at, so that is the honest
                // target and the one that works in both places.
                QObject *target = window.activeFocusItem();
                if (target == nullptr) {
                    target = QGuiApplication::focusObject();
                }
                if (target == nullptr) {
                    fprintf(stderr, "[host] --commit: nothing holds input-method focus, so "
                                    "there is nobody to commit to. A field focused during the "
                                    "mounting transaction takes active focus a couple of "
                                    "milliseconds later, when Qt replays the flag on being "
                                    "parented - so if this fired early, give it longer with "
                                    "--commit-after, or focus the field from an effect.\n");
                    return;
                }
                QInputMethodEvent event;
                event.setCommitString(text, replaceFrom, replaceLength);
                QCoreApplication::sendEvent(target, &event);
            });
            at += gapBetweenCommits;
        }
    }

    if (parser.isSet(holdOption)) {
        const int repeatEvery = parser.value(holdRepeatOption).toInt();
        // Each hold begins where the previous one ended, with a gap between them, so that
        // several can be given on one command line and read in the order they were written.
        // The gap is not cosmetic: Pressability's own press-out handling runs on a timer,
        // and two holds butted together would have the second's press-in racing the first's
        // press-out.
        int at = parser.value(holdAfterOption).toInt();
        constexpr int gapBetweenHolds = 250;
        for (const QString &spec : parser.values(holdOption)) {
            const int comma = spec.lastIndexOf(QLatin1Char(','));
            if (comma < 0) {
                fprintf(stderr, "[host] --hold wants \"<key>,<ms>\", got \"%s\"\n",
                        qPrintable(spec));
                continue;
            }
            const int key = keyFromSpec(spec.left(comma));
            const int duration = spec.mid(comma + 1).toInt();
            if (key == 0 || duration <= 0) {
                fprintf(stderr, "[host] --hold cannot make sense of \"%s\"\n", qPrintable(spec));
                continue;
            }

            auto press = [&window, key]() {
                // autorep FALSE even for the repeats, which is the whole point of modelling
                // them: see --hold-repeat above, and the note in KeyInput::eventFilter.
                QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, QString(),
                                /*autorep=*/false);
                QCoreApplication::sendEvent(&window, &event);
            };
            // PRECISE timers, and that is not a nicety. The default coarse timer is allowed
            // 5% of slack and Qt spends it by grouping nearby deadlines - which at these
            // intervals is ±100ms, enough to deliver the release BEFORE the last repeats.
            // Measured while writing this: a 200ms hold repeating every 40ms delivered
            // down, repeat, repeat, up, down, repeat, so the probe saw two presses out of
            // one hold and the instrument was reporting its own reordering as the
            // platform's behaviour.
            QTimer::singleShot(at, Qt::PreciseTimer, &window, press);
            if (repeatEvery > 0) {
                for (int elapsed = repeatEvery; elapsed < duration; elapsed += repeatEvery) {
                    QTimer::singleShot(at + elapsed, Qt::PreciseTimer, &window, press);
                }
            }
            QTimer::singleShot(at + duration, Qt::PreciseTimer, &window, [&window, key]() {
                QKeyEvent event(QEvent::KeyRelease, key, Qt::NoModifier, QString());
                QCoreApplication::sendEvent(&window, &event);
            });
            at += duration + gapBetweenHolds;
        }
    }

    if (parser.isSet(grabOption) && parser.isSet(grabEveryOption)) {
        const QString pattern = parser.value(grabOption);
        const int every = parser.value(grabEveryOption).toInt();
        const int count = parser.value(grabCountOption).toInt();
        const int start = parser.value(grabAfterOption).toInt();
        // Encoding is what costs, not grabbing: measured on this desktop, grabWindow() is
        // 5-7ms and writing the PNG is 32. Doing both inside the timer put a floor of about
        // 50ms on the interval, which is too sparse to resolve a 100ms transition - and
        // worse, the encode starves the very animation being measured, so asking for 20ms
        // produced ninety identical frames rather than a faster capture.
        //
        // So the frames are held in memory and written after the last one. That takes the
        // per-frame cost down to the grab alone, which fits inside a 16ms frame.
        const double scale = parser.value(grabScaleOption).toDouble();
        auto *buffer = new QVector<QImage>();
        buffer->reserve(count);
        auto *remaining = new int(count);
        for (int i = 0; i < count; ++i) {
            QTimer::singleShot(start + i * every, &window,
                               [&window, pattern, buffer, remaining, scale]() {
                QImage image = window.grabWindow();
                // Scaled here rather than on the way out: a full-resolution frame is 8MB,
                // and sixty of them is half a gigabyte held while the capture runs.
                if (scale > 0 && scale < 1.0) {
                    image = image.scaled(image.size() * scale, Qt::IgnoreAspectRatio,
                                         Qt::FastTransformation);
                }
                buffer->append(image);
                if (--*remaining == 0) {
                    QElapsedTimer t;
                    t.start();
                    for (int n = 0; n < buffer->size(); ++n) {
                        const QString path = pattern.contains(QStringLiteral("%1"))
                                                     ? pattern.arg(n, 3, 10, QChar('0'))
                                                     : pattern;
                        buffer->at(n).save(path);
                    }
                    fprintf(stderr, "[host] grabbed %d frames, written in %lldms\n",
                            buffer->size(), t.elapsed());
                    QCoreApplication::quit();
                }
            });
        }
    } else if (parser.isSet(grabOption)) {
        const QString path = parser.value(grabOption);
        QTimer::singleShot(parser.value(grabAfterOption).toInt(), &window, [&window, path]() {
            // grabWindow renders the scene into an image, which is the material's real
            // output rather than anything on the way to it.
            const QImage frame = window.grabWindow();
            if (frame.save(path)) {
                fprintf(stderr, "[host] grabbed %dx%d to %s\n", frame.width(), frame.height(),
                        qPrintable(path));
            } else {
                fprintf(stderr, "[host] could not write %s\n", qPrintable(path));
            }
            QCoreApplication::quit();
        });
    }

    if (parser.isSet(smokeOption)) {
        const int minimum = parser.value(smokeViewsOption).toInt();
        QTimer::singleShot(parser.value(smokeOption).toInt(), &window, [&window, minimum]() {
            // Counted rather than grabbed. A screenshot would prove more, but it needs a
            // scene graph that has drawn, and the point of this check is to run where there
            // is no display - so it asks the mounting tree what it holds instead.
            std::function<int(QQuickItem *)> count = [&count](QQuickItem *item) {
                int n = 0;
                const auto children = item->childItems();
                for (QQuickItem *child : children) {
                    n += 1 + count(child);
                }
                return n;
            };
            const int views = count(window.contentItem());
            const int errors = facebook::react::webos::ReactHost::jsErrorCount();
            // Reported, never fatal. A warning is the class of thing that used to announce
            // itself by drawing a strip over the app, and now that the strip is suppressed
            // here (see --dev-overlay) nothing would say it happened unless this line did.
            // A count in every smoke line is what makes a warning that is new today visible
            // today, in the same place CI already reads - while leaving the pass/fail
            // judgement to the errors, which is where it belongs: a deprecation notice is
            // not a reason to fail a build, and making it one teaches everyone to ignore
            // the number.
            const int warnings = facebook::react::webos::ReactHost::jsWarningCount();
            const int unhandled =
                    facebook::react::webos::MountingManager::unhandledCommandCount();
            fprintf(stderr,
                    "[host] smoke: %d mounted item(s), %d JavaScript error(s), "
                    "%d warning(s), %d unhandled command(s)\n",
                    views, errors, warnings, unhandled);
            // A command nothing handled is a feature doing nothing in silence, and this is
            // the one failure here that needs no test written for it: scrollTo,
            // requestTVFocus, setDestinations and seek were all found this way.
            // QCoreApplication::exit, NOT ::exit. QGuiApplication is a local in main, so
            // ::exit() from inside this callback skips its destructor: the scene graph's
            // render thread is left running while static destruction tears down underneath
            // it, and the process dies in teardown. It did, on CI - "smoke OK" followed by
            // signal 11 and a non-zero status, so a healthy run was reported as a failure.
            // Asking the event loop to stop lets exec() return, main return, and the
            // application object destruct in order, which is what stops that thread.
            //
            // It did not reproduce on a developer's machine, which is a property of the GL
            // path rather than of the bug: under WSLg there is a real X server and a real
            // driver, and the teardown races differently.
            if (unhandled > 0) {
                fprintf(stderr,
                        "[host] smoke FAILED: %d command(s) reached no handler - see the "
                        "[mount] lines above.\n", unhandled);
                QCoreApplication::exit(1);
                return;
            }
            if (errors > 0) {
                fprintf(stderr, "[host] smoke FAILED: JavaScript reported an error above.\n");
                QCoreApplication::exit(1);
                return;
            }
            if (views < minimum) {
                fprintf(stderr,
                        "[host] smoke FAILED: %d mounted item(s), wanted at least %d.\n"
                        "       The bundle evaluated and the surface started, and then "
                        "nothing was mounted -\n"
                        "       which is what a render that threw looks like from here.\n",
                        views, minimum);
                QCoreApplication::exit(1);
                return;
            }
            fprintf(stderr, "[host] smoke OK\n");
            QCoreApplication::exit(0);
        });
    }

    return app.exec();
}
