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
#include <QtCore/QString>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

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
// what every LG app does. An app can still override it for itself with
// Appearance.setColorScheme, which is what that API means everywhere; there is no
// system-wide setting on webOS to follow or to change.
class Appearance : public NativeAppearanceCxxSpec<Appearance> {
public:
    // Written out rather than inherited with `using`: the generated spec's constructor is
    // protected, so a using-declaration leaves it inaccessible to make_shared.
    using EventEmitter = std::function<void(const std::string &, folly::dynamic)>;

    Appearance(std::shared_ptr<CallInvoker> jsInvoker, EventEmitter emitEvent);

    std::optional<jsi::String> getColorScheme(jsi::Runtime &runtime);
    // BY VALUE, not by const reference, and that is not a style choice - see
    // ExceptionsManager.h, which carries the same note for the same reason. ReactCommon's
    // bridging layer builds each argument inside callFromJs and hands it over as
    // `static_cast<ReturnT>(...)`; when ReturnT is a reference, the temporary it refers to
    // is destroyed at the end of that full expression, so the callee reads a jsi::String
    // whose pointer is already dangling. It compiles, it links, and it segfaults inside
    // HermesRuntimeImpl::utf8 on the first use - which is exactly what
    // Appearance.setColorScheme('light') did: a theme toggle killed the process with no
    // JavaScript error and no redbox.
    void setColorScheme(jsi::Runtime &runtime, jsi::String colorScheme);
    // Latent rather than harmless: this one only survived by ignoring its argument.
    void addListener(jsi::Runtime &runtime, jsi::String eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

private:
    EventEmitter emitEvent_;
    // What the app asked for, if it asked. Empty means the television's own answer.
    std::string override_;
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

// Whether the app has the screen. On a television this is nearly binary - an app is
// foreground or it is not - and it is what an app uses to stop doing work it cannot show:
// pause a video, stop polling, drop a decoder.
class AppState : public NativeAppStateCxxSpec<AppState> {
public:
    explicit AppState(std::shared_ptr<CallInvoker> jsInvoker);

    jsi::Object getConstants(jsi::Runtime &runtime);
    void getCurrentAppState(jsi::Runtime &runtime, jsi::Function success, jsi::Function error);
    void addListener(jsi::Runtime &runtime, const std::string &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

    // Set by the window, which is the only thing that knows.
    static void setActive(bool active);
    static bool isActive();
};

// Moving focus from JavaScript.
//
// A television has no pointer, so "focus" here is not a screen-reader concept sitting
// alongside a cursor - it IS the cursor, and FocusManager owns it. React Native already has
// a name for "put focus on this view", AccessibilityInfo.setAccessibilityFocus(reactTag),
// and on this platform that is exactly the right meaning rather than a near one.
//
// Implemented through React Native's own spec rather than a module of this port's
// invention, which is what keeps it callable from an unmodified app: an app asks for focus
// the same way it would on any platform, and hasTVPreferredFocus can be built on top in
// JavaScript instead of needing a prop that ReactCommon's ViewProps has no field for.
//
// The rest of the spec answers honestly for a television: there is no screen reader to
// announce to and no touch exploration, so those report false rather than pretending.
class AccessibilityInfoModule : public NativeAccessibilityInfoCxxSpec<AccessibilityInfoModule> {
public:
    using FocusRequest = std::function<void(int)>;

    AccessibilityInfoModule(std::shared_ptr<CallInvoker> jsInvoker, FocusRequest requestFocus);

    // The whole spec has to be answered even where a television has no such setting, and
    // false is the honest answer rather than a stub: an app that dims its animations for
    // reduce-motion would be dimming them for a preference nobody can express here.
    void isReduceMotionEnabled(jsi::Runtime &runtime, jsi::Function success);
    void isTouchExplorationEnabled(jsi::Runtime &runtime, jsi::Function success);
    void isInvertColorsEnabled(jsi::Runtime &runtime, jsi::Function success);
    void isHighTextContrastEnabled(jsi::Runtime &runtime, jsi::Function success);
    void isAccessibilityServiceEnabled(jsi::Runtime &runtime, jsi::Function success);
    void isGrayscaleEnabled(jsi::Runtime &runtime, jsi::Function success);
    void getRecommendedTimeoutMillis(jsi::Runtime &runtime, double original,
                                     jsi::Function success);
    void setAccessibilityFocus(jsi::Runtime &runtime, double reactTag);
    void announceForAccessibility(jsi::Runtime &runtime, const std::string &announcement);

private:
    FocusRequest requestFocus_;
};

// Opening a URL. webOS has no `xdg-open`: a television opens things by asking the
// application manager to launch an app with parameters, which for a web address means the
// browser. Reached through the luna module rather than duplicating its plumbing.
class LinkingManager : public NativeLinkingManagerCxxSpec<LinkingManager> {
public:
    using Opener = std::function<void(const std::string &url, bool &accepted)>;

    LinkingManager(std::shared_ptr<CallInvoker> jsInvoker, Opener opener);

    // These return promises, not callbacks: the generated spec hands back whatever the
    // method returns as the call's jsi::Value, so a resolved Promise is built here.
    jsi::Value openURL(jsi::Runtime &runtime, jsi::String url);
    jsi::Value canOpenURL(jsi::Runtime &runtime, jsi::String url);
    jsi::Value getInitialURL(jsi::Runtime &runtime);
    jsi::Value openSettings(jsi::Runtime &runtime);

    void addListener(jsi::Runtime &runtime, const std::string &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

private:
    Opener opener_;
};

// The developer menu's native half, and the reason a dev bundle needs it: React Native
// asks for this module unconditionally under __DEV__, so without it the app loads a bundle
// from Metro and then dies on getEnforcing before rendering anything.
//
// `reload` is the one that matters. Fast Refresh patches modules in place, but a change
// Fast Refresh cannot apply - a new native module, an edited entry point - falls back to
// asking for a reload, and a platform that ignores it leaves a developer staring at stale
// code wondering why their edit did nothing.
class DevSettings : public NativeDevSettingsCxxSpec<DevSettings> {
public:
    using Reloader = std::function<void()>;

    DevSettings(std::shared_ptr<CallInvoker> jsInvoker, Reloader reload);

    void reload(jsi::Runtime &runtime);
    void reloadWithReason(jsi::Runtime &runtime, const std::string &reason);
    void onFastRefresh(jsi::Runtime &runtime);

    // The rest of the developer menu. A television has no menu to put them in, and each
    // one needs a piece this platform has not built - a remote debugger connection, an
    // element inspector overlay, a sampling profiler - so they are honest no-ops rather
    // than absent, which would take the app down at startup.
    void setHotLoadingEnabled(jsi::Runtime &runtime, bool enabled);
    void setProfilingEnabled(jsi::Runtime &runtime, bool enabled);
    void toggleElementInspector(jsi::Runtime &runtime);
    void openDebugger(jsi::Runtime &runtime);
    void addMenuItem(jsi::Runtime &runtime, const std::string &title);
    // A television cannot be shaken.
    void setIsShakeToShowDevMenuEnabled(jsi::Runtime &runtime, bool enabled);

    void addListener(jsi::Runtime &runtime, const std::string &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

private:
    Reloader reload_;
};

// A television does not vibrate.
//
// Registered anyway, and not as a courtesy: NativeVibration is fetched with
// TurboModuleRegistry.getEnforcing, so `import {Vibration} from 'react-native'` throws
// where it is absent - and destructuring the package's exports evaluates every getter, so
// one missing enforced module takes down an app that never meant to use it.
//
// The methods do nothing, which is the honest behaviour rather than a stub: there is no
// motor, and an app asking for haptic feedback on a TV should carry on without it.
class Vibration : public NativeVibrationCxxSpec<Vibration> {
public:
    explicit Vibration(std::shared_ptr<CallInvoker> jsInvoker);

    // Nothing to report, but the spec asks and getEnforcing checks.
    jsi::Object getConstants(jsi::Runtime &runtime);
    void vibrate(jsi::Runtime &runtime, double pattern);
    void vibrateByPattern(jsi::Runtime &runtime, std::vector<double> pattern, double repeat);
    void cancel(jsi::Runtime &runtime);
};

// The system clipboard, which a television does have - LSM runs a Wayland compositor and
// Qt talks to its data device like any other client. Used by anything that offers to copy
// a code or a link, which on a TV is usually how an app gets a long string to a phone.
class Clipboard : public NativeClipboardCxxSpec<Clipboard> {
public:
    explicit Clipboard(std::shared_ptr<CallInvoker> jsInvoker);

    // Nothing to report, but the spec asks and getEnforcing checks.
    jsi::Object getConstants(jsi::Runtime &runtime);
    jsi::Value getString(jsi::Runtime &runtime);
    void setString(jsi::Runtime &runtime, jsi::String content);
};

// Image.getSize, Image.prefetch and Image.queryCache - the parts of <Image> that are a
// module rather than a component. Enforced, like Vibration, so its absence is fatal to an
// app that only imported Image.
//
// The spec is named NativeImageLoaderAndroid because Apple's differs; the module name both
// sides answer to is "ImageLoader", and this platform's decoding already lives in
// platform/ImageLoader.cpp, off the thread that draws.
class ImageLoaderModule : public NativeImageLoaderAndroidCxxSpec<ImageLoaderModule> {
public:
    explicit ImageLoaderModule(std::shared_ptr<CallInvoker> jsInvoker);

    // Nothing to report, but the spec asks and getEnforcing checks.
    jsi::Object getConstants(jsi::Runtime &runtime);
    jsi::Value getSize(jsi::Runtime &runtime, jsi::String uri);
    jsi::Value getSizeWithHeaders(jsi::Runtime &runtime, jsi::String uri, jsi::Object headers);
    jsi::Value prefetchImage(jsi::Runtime &runtime, jsi::String uri, double requestId);
    jsi::Value queryCache(jsi::Runtime &runtime, std::vector<std::string> uris);
    void abortRequest(jsi::Runtime &runtime, double requestId);

private:
    // getSize and getSizeWithHeaders differ only in whether there are headers, so they
    // share one body. QString rather than std::string because that is what ImageRequest
    // holds and what QNetworkRequest wants.
    jsi::Value getSizeWithRequest(jsi::Runtime &runtime, std::string uri,
                                  std::vector<std::pair<QString, QString>> headers);

    std::shared_ptr<CallInvoker> jsInvoker_;
};

// The developer menu, which a television has no way to summon - there is no shake, and the
// remote's keys belong to the app. Present because React Native asks for it under __DEV__,
// with the one method that means something here wired to the same reload DevSettings uses.
class DevMenu : public NativeDevMenuCxxSpec<DevMenu> {
public:
    using Reloader = std::function<void()>;

    DevMenu(std::shared_ptr<CallInvoker> jsInvoker, Reloader reload);

    void show(jsi::Runtime &runtime);
    void reload(jsi::Runtime &runtime);
    void setProfilingEnabled(jsi::Runtime &runtime, bool enabled);
    void setHotLoadingEnabled(jsi::Runtime &runtime, bool enabled);

private:
    Reloader reload_;
};

// Where an unhandled Back press ends up.
//
// BackHandler is almost entirely JavaScript: it keeps its own list of subscriptions, calls
// them in reverse order when `hardwareBackPress` arrives, and stops at the first one that
// returns true. This module is the other half - what happens when none of them does, which
// on a television means leaving the app.
//
// Asking SAM to close us rather than quitting outright: SAM is what launched the app and
// what tells the rest of the system it is gone, and it answers by sending the `close`
// lifecycle event this platform already handles. Quitting behind its back leaves its
// bookkeeping wrong, and the next launch inherits the mess.
class DeviceEventManager : public NativeDeviceEventManagerCxxSpec<DeviceEventManager> {
public:
    using Exiter = std::function<void()>;

    DeviceEventManager(std::shared_ptr<CallInvoker> jsInvoker, Exiter exit);

    void invokeDefaultBackPressHandler(jsi::Runtime &runtime);

private:
    Exiter exit_;
};

}  // namespace facebook::react::webos
