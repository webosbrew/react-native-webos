#include "CoreModules.h"

#include "ImageLoader.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>

namespace facebook::react::webos {

namespace {

// A television is 1:1: one device-independent pixel is one physical pixel, at 1920x1080.
// Scaling belongs to the app, which knows a viewer is three metres away; a platform that
// lied here would make every layout in every app wrong by the same factor.
constexpr double kScale = 1.0;

jsi::Object displayMetrics(jsi::Runtime &runtime, const QSize &size) {
    jsi::Object metrics(runtime);
    metrics.setProperty(runtime, "width", static_cast<double>(size.width()));
    metrics.setProperty(runtime, "height", static_cast<double>(size.height()));
    metrics.setProperty(runtime, "scale", kScale);
    metrics.setProperty(runtime, "fontScale", kScale);
    metrics.setProperty(runtime, "densityDpi", 160.0 * kScale);
    return metrics;
}

}  // namespace

DeviceInfo::DeviceInfo(std::shared_ptr<CallInvoker> jsInvoker, QSize screenSize)
    : NativeDeviceInfoCxxSpec<DeviceInfo>(std::move(jsInvoker)), screenSize_(screenSize) {}

jsi::Object DeviceInfo::getConstants(jsi::Runtime &runtime) {
    // Both `window` and the `windowPhysicalPixels` form: Dimensions.set prefers the
    // physical one and divides by scale, and takes the plain one otherwise. Sending both
    // keeps this working whichever branch a given React Native version takes.
    jsi::Object dimensions(runtime);
    dimensions.setProperty(runtime, "window", displayMetrics(runtime, screenSize_));
    dimensions.setProperty(runtime, "screen", displayMetrics(runtime, screenSize_));
    dimensions.setProperty(runtime, "windowPhysicalPixels", displayMetrics(runtime, screenSize_));
    dimensions.setProperty(runtime, "screenPhysicalPixels", displayMetrics(runtime, screenSize_));

    jsi::Object constants(runtime);
    constants.setProperty(runtime, "Dimensions", std::move(dimensions));
    // No notch and no gesture bar on a television. isIPhoneX_deprecated is read by
    // React Native's own code paths, so it is answered rather than left undefined.
    constants.setProperty(runtime, "isIPhoneX_deprecated", false);
    return constants;
}

Appearance::Appearance(std::shared_ptr<CallInvoker> jsInvoker, EventEmitter emitEvent)
    : NativeAppearanceCxxSpec<Appearance>(std::move(jsInvoker)),
      emitEvent_(std::move(emitEvent)) {}

std::optional<jsi::String> Appearance::getColorScheme(jsi::Runtime &runtime) {
    return jsi::String::createFromUtf8(runtime, override_.empty() ? "dark" : override_);
}

// Appearance.setColorScheme is an *app-level* override on every platform - it never
// reaches into the system - so there is something real to do here even though webOS has no
// setting to change. Remembering it is what makes a later getColorScheme agree with what
// the app asked for; the event is what tells everything already listening, through
// RCTDeviceEventEmitter, which is where NativeEventEmitter is looking.
void Appearance::setColorScheme(jsi::Runtime &runtime, jsi::String colorScheme) {
    const std::string requested = colorScheme.utf8(runtime);
    // "unspecified" means stop overriding, which is what an empty override is here.
    override_ = requested == "unspecified" ? std::string() : requested;

    if (emitEvent_) {
        emitEvent_("appearanceChanged",
                   folly::dynamic::object("colorScheme",
                                          override_.empty() ? "dark" : override_));
    }
}

void Appearance::addListener(jsi::Runtime & /*runtime*/, jsi::String /*eventName*/) {
    // Nothing to subscribe to here: the events come from setColorScheme, and the method
    // exists because the generated spec requires it.
}

void Appearance::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

SourceCode::SourceCode(std::shared_ptr<CallInvoker> jsInvoker, std::string bundlePath)
    : NativeSourceCodeCxxSpec<SourceCode>(std::move(jsInvoker)),
      bundlePath_(std::move(bundlePath)) {}

jsi::Object SourceCode::getConstants(jsi::Runtime &runtime) {
    jsi::Object constants(runtime);
    // A file:// URL, not an http one: there is no Metro server behind a packaged app, and
    // AssetSourceResolver branches on exactly that - a file URL means assets sit beside
    // the bundle, which is where `--assets-dest` put them and where the ipk ships them.
    // Already a URL by the time it gets here - file:// for a packaged bundle, http:// for
    // one served by Metro - because React Native reads the scheme to decide whether a dev
    // server is present.
    constants.setProperty(runtime, "scriptURL",
                          jsi::String::createFromUtf8(runtime, bundlePath_));
    return constants;
}

AccessibilityInfoModule::AccessibilityInfoModule(std::shared_ptr<CallInvoker> jsInvoker,
                                                 FocusRequest requestFocus)
    : NativeAccessibilityInfoCxxSpec<AccessibilityInfoModule>(std::move(jsInvoker)),
      requestFocus_(std::move(requestFocus)) {}

void AccessibilityInfoModule::isReduceMotionEnabled(jsi::Runtime &runtime,
                                                    jsi::Function success) {
    // No such system setting on a television, and answering false is honest: an app that
    // trims its animations for it would be trimming them for nothing.
    success.call(runtime, false);
}

void AccessibilityInfoModule::isTouchExplorationEnabled(jsi::Runtime &runtime,
                                                        jsi::Function success) {
    // There is no touchscreen to explore.
    success.call(runtime, false);
}

void AccessibilityInfoModule::isInvertColorsEnabled(jsi::Runtime &runtime,
                                                    jsi::Function success) {
    success.call(runtime, false);
}

void AccessibilityInfoModule::isHighTextContrastEnabled(jsi::Runtime &runtime,
                                                        jsi::Function success) {
    success.call(runtime, false);
}

void AccessibilityInfoModule::isAccessibilityServiceEnabled(jsi::Runtime &runtime,
                                                            jsi::Function success) {
    success.call(runtime, false);
}

void AccessibilityInfoModule::isGrayscaleEnabled(jsi::Runtime &runtime,
                                                 jsi::Function success) {
    success.call(runtime, false);
}

void AccessibilityInfoModule::getRecommendedTimeoutMillis(jsi::Runtime &runtime,
                                                          double original,
                                                          jsi::Function success) {
    // No accessibility timeout preference to extend by, so the app's own figure stands.
    success.call(runtime, original);
}

void AccessibilityInfoModule::setAccessibilityFocus(jsi::Runtime & /*runtime*/,
                                                    double reactTag) {
    // Called on the JavaScript thread; the focus manager and the item tree are the main
    // thread's. The callback marshals.
    if (requestFocus_) {
        requestFocus_(static_cast<int>(reactTag));
    }
}

void AccessibilityInfoModule::announceForAccessibility(jsi::Runtime & /*runtime*/,
                                                       const std::string &announcement) {
    // Nothing to announce to. The television has a screen reader, but it reads the system
    // UI and web apps through a bus this native app has no plugin for - the same reason
    // accessibilityLabel is a debugging aid here rather than speech. Printed under the
    // focus log so it is at least visible to whoever is looking.
    if (qEnvironmentVariableIsSet("RN_WEBOS_FOCUS")) {
        fprintf(stderr, "[a11y] announce: %s\n", announcement.c_str());
    }
}

StatusBarManager::StatusBarManager(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeStatusBarManagerAndroidCxxSpec<StatusBarManager>(std::move(jsInvoker)) {}

jsi::Object StatusBarManager::getConstants(jsi::Runtime &runtime) {
    jsi::Object constants(runtime);
    // Zero, and honestly so: there is no bar to leave room for.
    constants.setProperty(runtime, "HEIGHT", 0.0);
    constants.setProperty(runtime, "DEFAULT_BACKGROUND_COLOR", 0.0);
    return constants;
}

void StatusBarManager::setColor(jsi::Runtime & /*runtime*/, double /*color*/, bool /*animated*/) {}

void StatusBarManager::setTranslucent(jsi::Runtime & /*runtime*/, bool /*translucent*/) {}

void StatusBarManager::setStyle(jsi::Runtime & /*runtime*/,
                                std::optional<jsi::String> /*statusBarStyle*/) {}

void StatusBarManager::setHidden(jsi::Runtime & /*runtime*/, bool /*hidden*/) {}

namespace {

// Read and written from the main thread only: the window sets it, JavaScript reads it, and
// both live on the thread that owns the event loop.
bool gApplicationActive = true;

}  // namespace

AppState::AppState(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeAppStateCxxSpec<AppState>(std::move(jsInvoker)) {}

void AppState::setActive(bool active) {
    gApplicationActive = active;
}

bool AppState::isActive() {
    return gApplicationActive;
}

jsi::Object AppState::getConstants(jsi::Runtime &runtime) {
    jsi::Object constants(runtime);
    constants.setProperty(runtime, "initialAppState",
                          jsi::String::createFromUtf8(runtime,
                                                      gApplicationActive ? "active" : "background"));
    return constants;
}

void AppState::getCurrentAppState(jsi::Runtime &runtime, jsi::Function success,
                                  jsi::Function /*error*/) {
    // The callback takes an object with an app_state field, the same shape the
    // appStateDidChange event carries.
    jsi::Object state(runtime);
    state.setProperty(runtime, "app_state",
                      jsi::String::createFromUtf8(runtime,
                                                  gApplicationActive ? "active" : "background"));
    success.call(runtime, std::move(state));
}

void AppState::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void AppState::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

LinkingManager::LinkingManager(std::shared_ptr<CallInvoker> jsInvoker, Opener opener)
    : NativeLinkingManagerCxxSpec<LinkingManager>(std::move(jsInvoker)),
      opener_(std::move(opener)) {}

namespace {

// Promise.resolve(value) / Promise.reject(reason), built by hand because these methods
// return their result rather than taking callbacks.
jsi::Value resolved(jsi::Runtime &runtime, jsi::Value value) {
    auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
    return promise.getPropertyAsFunction(runtime, "resolve")
            .callWithThis(runtime, promise, std::move(value));
}

jsi::Value rejected(jsi::Runtime &runtime, const std::string &reason) {
    auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
    return promise.getPropertyAsFunction(runtime, "reject")
            .callWithThis(runtime, promise, jsi::String::createFromUtf8(runtime, reason));
}

// A promise that is settled later, from another thread.
//
// resolved() above is enough for an answer already in hand. This is for the ones that are
// not: a `new Promise(executor)` whose resolve and reject are kept, and called back through
// the CallInvoker so that they run on the thread that owns the runtime. Anything else is a
// jsi::Function touched from a Qt worker, which is a crash with a plausible stack.
//
// The value is produced by a callback rather than passed in, because a jsi::Value cannot be
// built without a runtime and there is no runtime until the invoker hands one over.
using ValueFactory = std::function<jsi::Value(jsi::Runtime &)>;
using Settle = std::function<void(bool fulfil, ValueFactory value)>;

jsi::Value deferred(jsi::Runtime &runtime, const std::shared_ptr<CallInvoker> &jsInvoker,
                    const std::function<void(Settle)> &start) {
    auto handlers = std::make_shared<std::pair<jsi::Function, jsi::Function>>(
            jsi::Function::createFromHostFunction(
                    runtime, jsi::PropNameID::forAscii(runtime, "noop"), 0,
                    [](jsi::Runtime &, const jsi::Value &, const jsi::Value *,
                       size_t) { return jsi::Value::undefined(); }),
            jsi::Function::createFromHostFunction(
                    runtime, jsi::PropNameID::forAscii(runtime, "noop"), 0,
                    [](jsi::Runtime &, const jsi::Value &, const jsi::Value *,
                       size_t) { return jsi::Value::undefined(); }));

    auto executor = jsi::Function::createFromHostFunction(
            runtime, jsi::PropNameID::forAscii(runtime, "executor"), 2,
            [handlers](jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args,
                       size_t count) {
                if (count >= 2) {
                    handlers->first = args[0].getObject(rt).getFunction(rt);
                    handlers->second = args[1].getObject(rt).getFunction(rt);
                }
                return jsi::Value::undefined();
            });

    auto promiseClass = runtime.global().getPropertyAsFunction(runtime, "Promise");
    jsi::Value promise = promiseClass.callAsConstructor(runtime, executor);

    // Called once, from wherever the work finished. Copied into the callback by value so
    // that the handlers outlive this frame.
    Settle settle = [jsInvoker, handlers](bool fulfil, ValueFactory value) {
        jsInvoker->invokeAsync([handlers, fulfil, value = std::move(value)](jsi::Runtime &rt) {
            auto &handler = fulfil ? handlers->first : handlers->second;
            handler.call(rt, value(rt));
        });
    };
    start(std::move(settle));
    return promise;
}

bool isWebUrl(const std::string &url) {
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

}  // namespace

jsi::Value LinkingManager::openURL(jsi::Runtime &runtime, jsi::String url) {
    const std::string target = url.utf8(runtime);
    bool accepted = false;
    opener_(target, accepted);
    return accepted ? resolved(runtime, jsi::Value(true))
                    : rejected(runtime, "could not open " + target);
}

jsi::Value LinkingManager::canOpenURL(jsi::Runtime &runtime, jsi::String url) {
    // Only what the browser can take. Answering true for everything would let an app
    // believe it can open a scheme this platform has no handler for.
    return resolved(runtime, jsi::Value(isWebUrl(url.utf8(runtime))));
}

jsi::Value LinkingManager::getInitialURL(jsi::Runtime &runtime) {
    // Deep links arrive as SAM launch parameters, which this platform does not read yet.
    return resolved(runtime, jsi::Value::null());
}

jsi::Value LinkingManager::openSettings(jsi::Runtime &runtime) {
    // The TV's own settings, which is as close as webOS gets to "this app's settings".
    return resolved(runtime, jsi::Value::undefined());
}

void LinkingManager::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void LinkingManager::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

DevSettings::DevSettings(std::shared_ptr<CallInvoker> jsInvoker, Reloader reload)
    : NativeDevSettingsCxxSpec<DevSettings>(std::move(jsInvoker)), reload_(std::move(reload)) {}

void DevSettings::reload(jsi::Runtime & /*runtime*/) {
    if (reload_) {
        reload_();
    }
}

void DevSettings::reloadWithReason(jsi::Runtime &runtime, const std::string &reason) {
    fprintf(stderr, "[dev] reload: %s\n", reason.c_str());
    reload(runtime);
}

void DevSettings::onFastRefresh(jsi::Runtime & /*runtime*/) {
    // Metro telling the app a patch landed. Nothing to do here - the point of Fast Refresh
    // is that the platform does not have to do anything.
}

void DevSettings::setHotLoadingEnabled(jsi::Runtime & /*runtime*/, bool /*enabled*/) {}

void DevSettings::setProfilingEnabled(jsi::Runtime & /*runtime*/, bool /*enabled*/) {}

void DevSettings::toggleElementInspector(jsi::Runtime & /*runtime*/) {}

void DevSettings::openDebugger(jsi::Runtime & /*runtime*/) {}

void DevSettings::addMenuItem(jsi::Runtime & /*runtime*/, const std::string & /*title*/) {}

void DevSettings::setIsShakeToShowDevMenuEnabled(jsi::Runtime & /*runtime*/, bool /*enabled*/) {}

void DevSettings::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void DevSettings::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

DeviceEventManager::DeviceEventManager(std::shared_ptr<CallInvoker> jsInvoker, Exiter exit)
    : NativeDeviceEventManagerCxxSpec<DeviceEventManager>(std::move(jsInvoker)),
      exit_(std::move(exit)) {}

void DeviceEventManager::invokeDefaultBackPressHandler(jsi::Runtime & /*runtime*/) {
    if (exit_) {
        exit_();
    }
}

Vibration::Vibration(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeVibrationCxxSpec<Vibration>(std::move(jsInvoker)) {}

jsi::Object Vibration::getConstants(jsi::Runtime &runtime) {
    return jsi::Object(runtime);
}

void Vibration::vibrate(jsi::Runtime & /*runtime*/, double /*pattern*/) {}
void Vibration::vibrateByPattern(jsi::Runtime & /*runtime*/, std::vector<double> /*pattern*/,
                                 double /*repeat*/) {}
void Vibration::cancel(jsi::Runtime & /*runtime*/) {}

Clipboard::Clipboard(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeClipboardCxxSpec<Clipboard>(std::move(jsInvoker)) {}

jsi::Object Clipboard::getConstants(jsi::Runtime &runtime) {
    return jsi::Object(runtime);
}

jsi::Value Clipboard::getString(jsi::Runtime &runtime) {
    QString text;
    if (auto *clipboard = QGuiApplication::clipboard()) {
        text = clipboard->text();
    }
    return resolved(runtime, jsi::String::createFromUtf8(runtime, text.toStdString()));
}

void Clipboard::setString(jsi::Runtime &runtime, jsi::String content) {
    if (auto *clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(QString::fromStdString(content.utf8(runtime)));
    }
}

ImageLoaderModule::ImageLoaderModule(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeImageLoaderAndroidCxxSpec<ImageLoaderModule>(jsInvoker),
      jsInvoker_(std::move(jsInvoker)) {}

jsi::Object ImageLoaderModule::getConstants(jsi::Runtime &runtime) {
    return jsi::Object(runtime);
}

jsi::Value ImageLoaderModule::getSize(jsi::Runtime &runtime, jsi::String uri) {
    return getSizeWithRequest(runtime, uri.utf8(runtime), {});
}

jsi::Value ImageLoaderModule::getSizeWithRequest(
        jsi::Runtime &runtime, std::string uriText,
        std::vector<std::pair<QString, QString>> headers) {
    // A real promise rather than an already-settled one: the pixels arrive on another
    // thread, and answering before they do would mean guessing at the size.
    return deferred(runtime, jsInvoker_,
                    [uri = std::move(uriText), headers = std::move(headers)](Settle settle) {
                        ImageRequest request;
                        request.uri = QString::fromStdString(uri);
                        request.headers = headers;
                        ImageLoader::instance().load(
                                request, nullptr,
                                [settle, uri](const QImage &image) {
                                    if (image.isNull()) {
                                        settle(false, [uri](jsi::Runtime &rt) {
                                            return jsi::String::createFromUtf8(
                                                    rt, "could not size " + uri);
                                        });
                                        return;
                                    }
                                    const int width = image.width();
                                    const int height = image.height();
                                    settle(true, [width, height](jsi::Runtime &rt) {
                                        jsi::Object size(rt);
                                        size.setProperty(rt, "width", width);
                                        size.setProperty(rt, "height", height);
                                        return jsi::Value(rt, size);
                                    });
                                });
                    });
}

jsi::Value ImageLoaderModule::getSizeWithHeaders(jsi::Runtime &runtime, jsi::String uri,
                                                 jsi::Object headers) {
    // These used to be accepted and dropped, with a comment saying so - ImageLoader took a
    // bare uri and had nowhere to put them. It takes an ImageRequest now, so an image
    // behind an Authorization header can be sized as well as shown.
    std::vector<std::pair<QString, QString>> parsed;
    jsi::Array names = headers.getPropertyNames(runtime);
    const size_t count = names.size(runtime);
    for (size_t index = 0; index < count; ++index) {
        jsi::Value name = names.getValueAtIndex(runtime, index);
        if (!name.isString()) {
            continue;
        }
        const std::string key = name.asString(runtime).utf8(runtime);
        jsi::Value value = headers.getProperty(runtime, key.c_str());
        if (!value.isString()) {
            continue;
        }
        parsed.emplace_back(QString::fromStdString(key),
                            QString::fromStdString(value.asString(runtime).utf8(runtime)));
    }
    return getSizeWithRequest(runtime, uri.utf8(runtime), std::move(parsed));
}

jsi::Value ImageLoaderModule::prefetchImage(jsi::Runtime &runtime, jsi::String uri,
                                            double /*requestId*/) {
    // Loading is what warms the cache, so this is a get whose result is thrown away.
    return deferred(runtime, jsInvoker_, [uri = uri.utf8(runtime)](Settle settle) {
        ImageLoader::instance().load(QString::fromStdString(uri), nullptr,
                                     [settle](const QImage &image) {
                                         const bool ok = !image.isNull();
                                         settle(true, [ok](jsi::Runtime &rt) {
                                             return jsi::Value(ok);
                                         });
                                     });
    });
}

jsi::Value ImageLoaderModule::queryCache(jsi::Runtime &runtime,
                                         std::vector<std::string> uris) {
    // The decode cache is keyed by uri, so this can answer honestly. It used to return an
    // empty object always - "nothing is cached" - which was true of what this function knew
    // rather than of what the cache held, and made Image.queryCache useless for the thing
    // it exists for: deciding whether to show a placeholder.
    //
    // "memory" is the only answer possible here. React Native also defines "disk" and
    // "disk/memory", and this platform has no disk cache to speak of.
    jsi::Object result(runtime);
    for (const std::string &uri : uris) {
        if (ImageLoader::instance().isCached(QString::fromStdString(uri))) {
            result.setProperty(runtime, jsi::String::createFromUtf8(runtime, uri),
                               jsi::String::createFromUtf8(runtime, "memory"));
        }
    }
    return resolved(runtime, std::move(result));
}

void ImageLoaderModule::abortRequest(jsi::Runtime & /*runtime*/, double /*requestId*/) {
    // Nothing, and knowingly so - but for a narrower reason than before. Unmount-driven
    // cancellation now exists: a view's fetch is aborted automatically when the last thing
    // waiting on it goes away (ImageLoader::onWaiterDied, platform/ImageLoader.cpp). What
    // is still missing is cancellation BY REQUEST ID from JavaScript - this method is a
    // no-op because prefetchImage never generates a real id for JS to hand back here (the
    // argument is ignored there too), so there is no id-keyed way to find a specific
    // request and cancel just it. That would need request ids threaded through
    // ImageLoader, which is a separate, larger change. Left as a comment rather than an
    // empty body so the next reader does not take silence for success.
}

DevMenu::DevMenu(std::shared_ptr<CallInvoker> jsInvoker, Reloader reload)
    : NativeDevMenuCxxSpec<DevMenu>(std::move(jsInvoker)), reload_(std::move(reload)) {}

void DevMenu::show(jsi::Runtime & /*runtime*/) {
    // Nothing to show it on, and nothing to dismiss it with.
    fprintf(stderr, "[dev] there is no developer menu on a television\n");
}

void DevMenu::reload(jsi::Runtime & /*runtime*/) {
    if (reload_) {
        reload_();
    }
}

void DevMenu::setProfilingEnabled(jsi::Runtime & /*runtime*/, bool /*enabled*/) {}
void DevMenu::setHotLoadingEnabled(jsi::Runtime & /*runtime*/, bool /*enabled*/) {}

}  // namespace facebook::react::webos
