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
    constants.setProperty(runtime, "scriptURL",
                          jsi::String::createFromUtf8(runtime, "file://" + bundlePath_));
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

}  // namespace facebook::react::webos
