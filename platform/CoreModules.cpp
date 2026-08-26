#include "CoreModules.h"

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

Appearance::Appearance(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeAppearanceCxxSpec<Appearance>(std::move(jsInvoker)) {}

std::optional<jsi::String> Appearance::getColorScheme(jsi::Runtime &runtime) {
    return jsi::String::createFromUtf8(runtime, "dark");
}

void Appearance::setColorScheme(jsi::Runtime & /*runtime*/, const jsi::String & /*colorScheme*/) {
    // An app may ask; there is nothing system-wide to change on webOS.
}

void Appearance::addListener(jsi::Runtime & /*runtime*/, const jsi::String & /*eventName*/) {
    // The scheme never changes, so a listener would never fire.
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

}  // namespace facebook::react::webos
