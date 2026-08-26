/*
 * The native modules React Native's own JavaScript reaches for before an app does anything.
 *
 * `useWindowDimensions` and `useColorScheme` are ordinary React Native hooks, and both go
 * straight to a native module - so a platform without them cannot run even the template
 * app that `react-native init` generates. Neither has anything to do with a television in
 * particular; they are the floor.
 */
#pragma once

#include <FBReactNativeSpecJSI.h>

#include <QtCore/QSize>

#include <memory>
#include <string>

namespace facebook::react::webos {

// Dimensions, which on a TV do not change: one window, always the whole screen.
class DeviceInfo : public NativeDeviceInfoCxxSpec<DeviceInfo> {
public:
    DeviceInfo(std::shared_ptr<CallInvoker> jsInvoker, QSize screenSize);

    jsi::Object getConstants(jsi::Runtime &runtime);

private:
    QSize screenSize_;
};

// Light or dark. webOS has no system-wide setting an app can read, and a television is a
// bright object in a dark room, so this answers dark - which is what a TV UI wants and
// what every LG app does.
class Appearance : public NativeAppearanceCxxSpec<Appearance> {
public:
    // Written out rather than inherited with `using`: the generated spec's constructor is
    // protected, so a using-declaration leaves it inaccessible to make_shared.
    explicit Appearance(std::shared_ptr<CallInvoker> jsInvoker);

    std::optional<jsi::String> getColorScheme(jsi::Runtime &runtime);
    void setColorScheme(jsi::Runtime &runtime, const jsi::String &colorScheme);
    void addListener(jsi::Runtime &runtime, const jsi::String &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);
};

// Where the bundle came from. resolveAssetSource needs it: `require('./logo.png')` is
// resolved relative to the bundle's own URL, so without this module every static image in
// every app fails - and the failure is an Invariant Violation from getEnforcing, thrown
// while a module is being evaluated, which React reports as the app not registering.
class SourceCode : public NativeSourceCodeCxxSpec<SourceCode> {
public:
    SourceCode(std::shared_ptr<CallInvoker> jsInvoker, std::string bundlePath);

    jsi::Object getConstants(jsi::Runtime &runtime);

private:
    std::string bundlePath_;
};

// A television has no status bar. The module still has to exist: <StatusBar> is in the
// app template React Native generates, and TurboModuleRegistry.getEnforcing throws when a
// module is missing - so its absence is not a missing feature, it is a dead app.
class StatusBarManager : public NativeStatusBarManagerAndroidCxxSpec<StatusBarManager> {
public:
    explicit StatusBarManager(std::shared_ptr<CallInvoker> jsInvoker);

    jsi::Object getConstants(jsi::Runtime &runtime);
    void setColor(jsi::Runtime &runtime, double color, bool animated);
    void setTranslucent(jsi::Runtime &runtime, bool translucent);
    void setStyle(jsi::Runtime &runtime, std::optional<jsi::String> statusBarStyle);
    void setHidden(jsi::Runtime &runtime, bool hidden);
};

}  // namespace facebook::react::webos
