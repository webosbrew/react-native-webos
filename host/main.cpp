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
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtCore/QFileInfo>
#include <QtGui/QGuiApplication>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include "DevServer.h"
#include "ReactHost.h"

#include <cstdio>

int main(int argc, char *argv[]) {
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
    // A television is 1920x1080 and this window is not, so the size is a flag: layout
    // depends on it, and a renderer bug that only shows at one size is worth reaching.
    const QCommandLineOption sizeOption({"S", "size"}, "Window size, WxH.", "size",
                                        QStringLiteral("1280x720"));
    parser.addOption(bundleOption);
    parser.addOption(serverOption);
    parser.addOption(entryOption);
    parser.addOption(sizeOption);
    // Grabbing the window is how this target proves what it drew. Effects now live in
    // scene graph materials, so there is no QImage to inspect on the way past - the only
    // honest check is the rendered frame, and on a headless or Wayland desktop no external
    // screenshot tool can reach it.
    const QCommandLineOption grabOption("grab", "Save a PNG of the window and exit.", "path");
    const QCommandLineOption grabAfterOption("grab-after", "Milliseconds to wait first.",
                                             "ms", QStringLiteral("2000"));
    parser.addOption(grabOption);
    parser.addOption(grabAfterOption);
    parser.process(app);

    const QStringList wh = parser.value(sizeOption).split(QLatin1Char('x'));
    const int width = wh.value(0).toInt() > 0 ? wh.value(0).toInt() : 1280;
    const int height = wh.value(1).toInt() > 0 ? wh.value(1).toInt() : 720;

    QQuickWindow window;
    window.setTitle(QStringLiteral("react-native-webos (host)"));
    window.resize(width, height);
    // The television clears to transparent so video can show through a punched hole; here
    // there is no video plane and no compositor behind, so an opaque window is honest.
    window.setColor(Qt::black);

    facebook::react::webos::ReactHost host(window.contentItem());
    host.setScreenSize(QSize(width, height));
    host.setAppId("org.webosbrew.rn.host");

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
        if (!QFileInfo::exists(bundle)) {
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

    host.attachKeyInput(&window);
    window.show();

    // The same surface name the television starts, so an app needs no host-specific entry.
    host.startSurface("WebOSExample", width, height);
    host.enableFastRefresh();

    if (parser.isSet(grabOption)) {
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

    return app.exec();
}
