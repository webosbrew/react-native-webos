/*
 * A React Native instance, wired to a Qt window.
 *
 * This is the piece a webOS app actually uses: give it an item to mount into, hand it a
 * bundle, start a surface. Everything React Native requires of a platform and does not
 * document - the RuntimeScheduler in the ContextContainer, a non-null EventBeat factory,
 * a SurfaceHandler rather than a direct AppRegistry call, an ExceptionsManager so that
 * errors are visible - is assembled here, in one place, so that an app never sees it.
 */
#pragma once

#include <react/renderer/scheduler/Scheduler.h>
#include <react/renderer/scheduler/SurfaceHandler.h>
#include <react/runtime/ReactInstance.h>
#include <react/runtime/TimerManager.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/utils/ContextContainer.h>

#include <folly/dynamic.h>

#include <functional>

#include <QtCore/QRect>
#include <QtCore/QSize>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class QObject;
class QQuickItem;
class QQuickWindow;

namespace facebook::react {
class CallInvoker;
// Declared rather than included. ReactCommon/TurboModule.h drags in
// react/bridging/EventEmitter.h, whose member is called `emit` - which Qt has as a macro,
// so the desktop build stops on a header this one only needs a pointer to. A
// std::unordered_map of std::shared_ptr never needs the pointee complete.
class TurboModule;
}  // namespace facebook::react

namespace facebook::react::webos {

// WHERE LG'S ON-SCREEN KEYBOARD IS, FOR THE NATIVE VIEWS THAT HAVE TO GET OUT FROM UNDER IT.
//
// ReactHost::watchKeyboard() turns Qt's two input-method signals into React Native's
// keyboardDidShow and keyboardDidHide (#28), and on the way it settles the one thing LG does
// not report: where the TOP of the panel is. A set publishes `1920x324 at 0,0` for a panel
// plainly drawn across the bottom of a 1080-tall screen, so the top edge has to be computed
// from the bottom of the surface - the measurement, and the screenshot that forced it, are
// written up in ReactHost.cpp.
//
// This is that same corrected rectangle, in WINDOW coordinates, for the C++ side of the
// renderer. <ScrollView automaticallyAdjustKeyboardInsets> is a NATIVE behaviour with no
// JavaScript behind it - React Native implements it in RCTScrollView and ScrollView.js only
// forwards the prop - so WebOSScrollView needs the geometry itself and cannot pick it up
// from the event that goes to the app.
//
// Empty while no panel is up, which is exactly what "nothing is covered" means to every
// caller, so a hidden keyboard needs no special case at the far end.
//
// NOT QInputMethod::keyboardRectangle() read again at the point of use, deliberately. That
// rectangle is the raw one with the origin nobody filled in, and a second reader applying
// the same correction is a second place to be wrong on the day a firmware starts filling it
// in. One place decides what the panel's rectangle is; everything else asks it.
QRectF keyboardPanelRect();

// Called whenever that rectangle changes, until `owner` is destroyed.
//
// A plain callback rather than a Qt signal because there is not a Q_OBJECT anywhere in
// platform/ - moc is not run at all, and qt5/CMakeLists.txt says why - so `owner` carries
// the lifetime instead, watched through a QPointer exactly as SingleShot in QtEventLoop.h
// watches its context. A registration made by a view that is later unmounted is dropped the
// next time the keyboard moves rather than called into a destroyed object.
//
// One thread, and no lock: JavaScript runs on the Qt main thread (see QtEventLoop.h), Qt's
// input method belongs to that thread, and mounted views live on it.
void observeKeyboardPanel(QObject *owner, std::function<void()> onChange);

class MountingManager;
class MountingSchedulerDelegate;
class QtMessageQueueThread;
class QtTimerRegistry;
class KeyInput;
class WebOSEventBeat;
class WebOSAnimationChoreographer;
class AnimationFrameQueue;
class ModuleLoader;

class ReactHost {
public:
    // rootItem is what mounted views are parented to - normally the window's contentItem.
    explicit ReactHost(QQuickItem *rootItem);
    ~ReactHost();

    ReactHost(const ReactHost &) = delete;
    ReactHost &operator=(const ReactHost &) = delete;

    // How many times JavaScript has reported an error - an unhandled exception, or a
    // console.error, which is what React itself uses to report a failed render.
    //
    // Process-wide rather than per-instance, because that is the shape of what it counts:
    // both sources are stateless callbacks handed to the runtime, and there is one runtime
    // in a process. It exists so that a run can be judged without reading its log - see
    // rn-host's --smoke, which is what CI uses to find out whether the app it just built
    // can start at all.
    static int jsErrorCount();

    // How many times JavaScript has reported a warning - a console.warn, which is what
    // React Native itself uses for a deprecation, a missing key, and every other thing
    // that is wrong but not fatal.
    //
    // Counted for the same reason the errors are, and reported by rn-host's --smoke
    // beside them: a warning that nothing counts is a warning nobody notices, because the
    // place it used to appear was a strip drawn over the app - see setTestRun below for
    // why that strip is now suppressed under --grab and --smoke. A count in the smoke line
    // is what makes a NEW warning visible on the day it appears rather than months later.
    // Warnings never fail a run; that remains the errors' job.
    static int jsWarningCount();

    // Tell the bundle that this process is an automated run rather than someone watching
    // the screen. Static, and set BEFORE a host is constructed, because it has to be in
    // the runtime's global object before the bundle is evaluated - see installBindings.
    //
    // What it buys: React Native's LogBox installs itself during InitializeCore in every
    // development bundle, patches console.warn, and mounts a notification strip over the
    // app for every warning and every error. That strip is not the app. It lands in the
    // grabbed frame that was meant to measure the app; it mounts QQuickItems that --smoke
    // counts as if the app had rendered them; and because React Native flattens the views
    // it marks collapsable, it arrives as a SIBLING of the root rather than inside it, so
    // FocusManager sees it as reading-order content and focus can land in it - see
    // platform/FocusManager.cpp:291. All three corrupt the measurement they appear in.
    //
    // The lever is Platform.isTesting, which LogBox.install() reads to call
    // LogBoxData.setDisabled(true) (node_modules/react-native/Libraries/LogBox/LogBox.js
    // :119) - and js/Platform.webos.js is this platform's own module, redirected into
    // every webos bundle by metro-config.js, so the suppression reaches an app that never
    // asked for it and never edited a line. LogBox.ignoreAllLogs() would do the same thing
    // one call later, but there is nowhere to make that call from: install() runs inside
    // InitializeCore before any app module exists, and the one file of ours that is loaded
    // earlier - Platform.webos.js - cannot require LogBox, which imports Platform.
    //
    // Nothing is silenced by this. LogBox's console.warn wrapper passes every warning to
    // the original before it files it (LogBox.js:245), so console.warn and console.error
    // still reach nativeLoggingHook and still print to stderr as [js warn] / [js error];
    // what stops is the drawing.
    static void setTestRun(bool testRun);

    // Reads and evaluates a Metro bundle from a file. Returns false if it cannot be read.
    bool loadBundle(const std::string &path);

    // The same, from a dev server. The URL becomes SourceCode's scriptURL, which is how
    // React Native decides Fast Refresh and remote assets are available.
    bool loadBundleFromServer(const std::string &url);

    // Whatever SAM passed at launch, for deciding where the bundle comes from. Also what
    // the root component is given as props and what JavaScript reads as
    // __webosLaunchParameters; a relaunch that carries parameters replaces it.
    const folly::dynamic &launchParameters() const { return launchParameters_; }

    // The size every app sees through useWindowDimensions. Set before the bundle loads.
    void setScreenSize(QSize size) { screenSize_ = size; }

    // What luna registers this app as, which is what the bus checks calls against.
    //
    // READ-ONLY, and there is no setter on purpose. An app's id does not change while it
    // runs and must not: the constructor reads APPID once and bakes it into standing luna
    // subscriptions - registerWithLifeCycle and the foreground subscription both
    // interpolate it into their payloads at subscribe time - so anything assigned later
    // changed this string and nothing else, leaving the app subscribed under the old id and
    // answering for another app entirely. That is the confusion app/main.cpp already
    // describes having had once. Set APPID in the environment before constructing a
    // ReactHost; that is the single source of truth, and the one SAM itself uses.
    const std::string &appId() const { return appId_; }

    // Which lifecycle interface this app declared - 1 or 2. Apps differ, and some must
    // use 1, so the platform reads it rather than deciding it.
    int lifeCycleInterfaceVersion() const;

    // SAM hands a native app its launch arguments as argv[1], a JSON object carrying the
    // lifecycle interface to register with and whatever parameters the launch came with -
    // a deep link, most usefully. Set this before loading a bundle.
    void setLaunchArguments(const std::string &json);

    // The window tells the host when it gains or loses the screen; the host tells
    // JavaScript, which is what an app listens to before pausing a video or a poll.
    void setApplicationActive(bool active);

    // Called when SAM tells the app to come forward again. Under lifecycle version 2 the
    // app is not restarted, so nothing shows the window unless it does so itself.
    void setRelaunchHandler(std::function<void()> handler) { onRelaunch_ = std::move(handler); }

    // Sends the window's remote-control keys to JavaScript, where an app listens with
    // DeviceEventEmitter.addListener('webosKey', ...).
    void attachKeyInput(QQuickWindow *window);

    // Starts rendering `moduleName` - whatever AppRegistry.registerComponent was called
    // with - at the given size.
    void startSurface(const std::string &moduleName, double width, double height);
    void stopSurface();

    // Connects Fast Refresh, once there is a surface for it to refresh. Does nothing when
    // the bundle came from a file.
    void enableFastRefresh();

    size_t mountedViewCount() const;

private:
    void installBindings();
    // Opens the .so modules an app ships and registers what they hand back. Called from
    // installBindings once the runtime's CallInvoker exists and before TurboModuleBinding
    // is installed - see platform/ModuleLoader.h for why the order of the checks inside
    // matters more than the order of anything out here.
    void loadNativeModules(const std::shared_ptr<CallInvoker> &callInvoker,
                           uint32_t qrealWidth);
    // Whether this runtime answers to `name` itself, so that a plugin claiming it can be
    // refused rather than silently ignored. Static because it is a fact about the platform
    // rather than about one host.
    static bool servesModuleName(const std::string &name,
                                 const std::shared_ptr<CallInvoker> &callInvoker);
    // Sets __webosLaunchParameters in the runtime from launchParameters_. Called whenever
    // those change - the arguments being parsed, and every relaunch that carries any -
    // because installBindings only gets to install the global once.
    void publishLaunchParameters();
    // Sends one event to JavaScript through RCTDeviceEventEmitter.
    void emitDeviceEvent(const std::string &name, folly::dynamic payload);
    // Asks the application manager to open a web address in the TV's browser.
    static bool openUrl(const std::string &url);
    // Subscribes to webOS' own notion of which app is in front.
    void watchApplicationState();
    // Turns Qt's view of LG's on-screen keyboard into React Native's keyboardDidShow and
    // keyboardDidHide, which nothing on this platform emitted before (#28). See
    // ReactHost.cpp for which signals carry it, why no native module was needed, and why
    // there is deliberately no keyboardWillShow/keyboardWillHide pair.
    void watchKeyboard();
    // One reported state of that keyboard, from whichever source. Separate from the
    // connections above so that there is ONE implementation of "what does this rectangle
    // mean" - the origin correction, the change guard, the native insets and the device
    // event - and so that the line below can drive it on a machine with no panel.
    void applyKeyboardGeometry(const QRectF &rect, bool visible);
    // RN_WEBOS_KEYBOARD_PANEL, which raises a panel that does not exist so that what a
    // scroll view does about one can be seen on a desktop. Does nothing, and starts no
    // timer, when the variable is unset - the same discipline watchSyntheticMemoryLevel
    // follows, and for the same reason.
    void watchSyntheticKeyboard();
    // Asks a memory manager, before the runtime is built, what this machine has and what
    // level it is already at. Synchronous and bounded; see ReactHost.cpp for which services
    // are tried, in which order, and why the answer cannot simply be waited for later.
    void probeMemoryStatus();
    // Watches for pressure, through the documented API where it exists and through the
    // starfish signal where it does not. See the comment in ReactHost.cpp.
    void watchMemoryPressure();
    // The signal half of the above, kept separate so the documented API's own refusal can
    // fall back to it - the same shape as subscribeToLifeCycle's registerApp fallback.
    void watchMemoryPressureSignal();
    // One reported level, from whichever source. Collects on a transition into pressure.
    void onMemoryLevel(const std::string &level, const char *source);
    // RN_WEBOS_MEMORY_LEVEL, which pushes one synthetic level through the line above so
    // that the collection it triggers can be seen on a machine that is not a television.
    // Does nothing, and starts no timer, when the variable is unset.
    void watchSyntheticMemoryLevel();
    // The last level anything reported, so a repeated delivery - the same transition
    // arriving on both buses on a unified hub - collects once rather than twice. Seeded at
    // startup by probeMemoryStatus where a manager will say, which is what closes the gap
    // bccd5a5 left open: an edge-triggered signal tells a process that starts during
    // pressure nothing at all until the next transition.
    std::string memoryPressureLevel_{"normal"};
    // Whether luna://com.webos.service.memorymanager answered getMemoryStatus at startup.
    // False on every set this port has run on; see ReactHost.cpp.
    bool memoryStatusApi_{false};
    // Registers for SAM's native lifecycle, so returning to the app reuses this process.
    void registerWithLifeCycle();
    // One attempt at the lifecycle subscription, called again with false when the version 2
    // interface turns out not to exist on this firmware. See the note in ReactHost.cpp for
    // why that cannot be decided before asking the bus.
    void subscribeToLifeCycle(bool version2);
    // Emits webosClose and quits after a bounded window. Called from tick() when SIGTERM
    // has been seen - the only close notice webOS 3 gives - and from the lifecycle close
    // event on firmware that sends one. `reason` names which, for the log.
    void beginShutdown(const char *reason);
    // What DevSettings.reload() does: relaunch through SAM and leave.
    void reload();
    // Leave the app: what BackHandler falls back to when nothing claimed the press.
    void exitApp();
    // One frame of React's work: tasks that came due, then the microtasks their
    // continuations queue. Driven by a timer; see the constructor.
    void tick();
    // Starts the heap sampler and schedules any heap snapshots, IF either was asked for -
    // `-p heapLog=1000`, `-p heapSnapshot=2000,180000`, or the RN_WEBOS_HEAP environment
    // variables behind them. Returns immediately having done nothing when neither was, so
    // that an ordinary run carries no timer and no sampling; see platform/HeapLog.h for
    // why the instrument exists and why it forces a collection before every reading.
    void startHeapDiagnostics();

    RuntimeExecutor runtimeExecutor_;
    std::shared_ptr<RuntimeScheduler> runtimeScheduler_;

    std::shared_ptr<QtMessageQueueThread> messageQueueThread_;
    QtTimerRegistry *timerRegistry_{nullptr};  // owned by timerManager_
    std::shared_ptr<TimerManager> timerManager_;
    std::unique_ptr<ReactInstance> instance_;
    std::shared_ptr<const ContextContainer> contextContainer_;
    std::unique_ptr<MountingManager> mountingManager_;
    std::unique_ptr<MountingSchedulerDelegate> schedulerDelegate_;
    // Held for its lifetime, not for its use: ComponentDescriptorRegistry keeps a bare
    // reference to the provider registry that made it, and consults it whenever it is
    // asked for a component it does not have. Letting this one die at the end of the
    // factory leaves that reference dangling, and the first unregistered component calls
    // through a destroyed std::function.
    std::shared_ptr<ComponentDescriptorProviderRegistry> componentProviders_;
    // The animation clock, ticked from tick(). Shared because the Scheduler keeps it.
    std::shared_ptr<WebOSAnimationChoreographer> animationChoreographer_;
    // JavaScript's half of that same clock: this platform's own requestAnimationFrame,
    // which shadows React Native's and is drained from tick() beside the choreographer.
    // See platform/ReactHost.cpp for why rAF is served here rather than by the timer
    // registry. Incomplete on purpose - it holds jsi types, which do not belong in a
    // header this widely included, and the out-of-line destructor makes that legal.
    // Declared after instance_ so that it is destroyed BEFORE the runtime whose functions
    // it holds.
    std::unique_ptr<AnimationFrameQueue> animationFrames_;
    std::shared_ptr<Scheduler> scheduler_;
    std::unique_ptr<SurfaceHandler> surfaceHandler_;
    std::unique_ptr<KeyInput> keyInput_;
    std::function<void()> onRelaunch_;
    // Not owning: the event queues Fabric built from the factory own these, and they live
    // as long as the Scheduler does, which is as long as this object does.
    std::shared_ptr<std::vector<WebOSEventBeat *>> eventBeats_;
    bool surfaceRunning_{false};
    // Set once beginShutdown has started, so a lifecycle close arriving alongside a SIGTERM
    // cannot start a second one and shorten the first one's window.
    bool shuttingDown_{false};
    QSize screenSize_{1920, 1080};
    // What JavaScript was last told about the on-screen keyboard, so that one transition is
    // reported once. Both signals watchKeyboard() connects fire for a single show, and
    // keyboardRectangleChanged fires again afterwards carrying a rectangle that has not
    // changed. The rectangle is only consulted while the keyboard is shown - every hide
    // reports the same synthesized frame, so the flag alone settles those.
    //
    // A QRectF member is safe in a header this widely included even though sizeof(QRectF)
    // differs between the two Qt ABIs a compat build carries - qreal is float on webOS 1's
    // Qt 5.0.0 and double on everything since - because every translation unit that sees
    // this header is itself compiled once per ABI. platform/ReactHost.cpp is inside the Qt
    // layer, which cmake/platform.cmake compiles twice; app/main.cpp is compiled twice for
    // exactly this reason too, and cmake/seal.cmake says so where it does it.
    bool keyboardShown_{false};
    QRectF keyboardRect_;
    std::string appId_{"org.webosbrew.rn.example"};
    std::string devServerHost_;
    int devServerPort_{8081};
    // Which method SAM expects for registration. It says so itself in the launch
    // arguments, and guessing costs an app the ability to be relaunched at all.
    int lifeCycleVersion_{1};
    folly::dynamic launchParameters_ = folly::dynamic::object();
    // Shared rather than held by value: the TurboModule provider is installed before any
    // bundle is loaded, and SourceCode is asked for the path long afterwards.
    std::shared_ptr<std::string> bundlePath_{std::make_shared<std::string>()};

    // Every TurboModule this host has handed to JavaScript, by name, and the only strong
    // reference to any of them.
    //
    // React Native caches TurboModules by name in its TurboModuleManagers - see
    // TurboModuleBinding::getModule, which says so - and this platform had no equivalent:
    // the provider made a fresh module per lookup and let go of it, so the C++ object's
    // life was the life of the JavaScript object wrapping it. That is fine for a module
    // that is only a bag of methods, and it is fatal for one holding platform state. It
    // was measured on a uh6100: NetInfo subscribed to connectionmanager, connman replied,
    // and 67 ms later Hermes collected the last JavaScript reference to the module, ran
    // ~NetInfo, and cancelled the subscription - taking the queued first status with it.
    // The app then reported `unknown` for ever.
    //
    // The modules an app shipped as .so files, and the dlopen handles behind them.
    //
    // SECOND-TO-LAST, for the same reason the map below is last: a plugin's TurboModule
    // holds jsi objects exactly as a built-in one does, so it has to be released before
    // instance_ and before everything else its destructor might reach for. The map below
    // caches the same shared_ptr under the same name once JavaScript has asked for it, so
    // the two drop their references one after the other and neither ordering surprises the
    // other. c153bb3 is what happens when a module outlives - or predeceases - what it
    // holds.
    std::unique_ptr<ModuleLoader> nativeModules_;

    // LAST MEMBER, deliberately: members are destroyed in reverse declaration order, so
    // this one goes first - before the runtime, whose jsi objects the modules hold, and
    // before everything else a module's destructor might reach for.
    std::unordered_map<std::string, std::shared_ptr<TurboModule>> turboModules_;
};

}  // namespace facebook::react::webos
