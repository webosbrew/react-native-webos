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

#include <QtCore/QSize>

#include <memory>
#include <string>
#include <vector>

class QQuickItem;
class QQuickWindow;

namespace facebook::react::webos {

class MountingManager;
class MountingSchedulerDelegate;
class QtMessageQueueThread;
class QtTimerRegistry;
class KeyInput;
class WebOSEventBeat;
class WebOSAnimationChoreographer;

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

    // Reads and evaluates a Metro bundle from a file. Returns false if it cannot be read.
    bool loadBundle(const std::string &path);

    // The same, from a dev server. The URL becomes SourceCode's scriptURL, which is how
    // React Native decides Fast Refresh and remote assets are available.
    bool loadBundleFromServer(const std::string &url);

    // Whatever SAM passed at launch, for deciding where the bundle comes from.
    const folly::dynamic &launchParameters() const { return launchParameters_; }

    // The size every app sees through useWindowDimensions. Set before the bundle loads.
    void setScreenSize(QSize size) { screenSize_ = size; }

    // What luna registers this app as, which is what the bus checks calls against.
    void setAppId(std::string appId) { appId_ = std::move(appId); }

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
    // Sends one event to JavaScript through RCTDeviceEventEmitter.
    void emitDeviceEvent(const std::string &name, folly::dynamic payload);
    // Asks the application manager to open a web address in the TV's browser.
    static bool openUrl(const std::string &url);
    // Subscribes to webOS' own notion of which app is in front.
    void watchApplicationState();
    // Registers for SAM's native lifecycle, so returning to the app reuses this process.
    void registerWithLifeCycle();
    // What DevSettings.reload() does: relaunch through SAM and leave.
    void reload();
    // Leave the app: what BackHandler falls back to when nothing claimed the press.
    void exitApp();
    // One frame of React's work: tasks that came due, then the microtasks their
    // continuations queue. Driven by a timer; see the constructor.
    void tick();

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
    std::shared_ptr<Scheduler> scheduler_;
    std::unique_ptr<SurfaceHandler> surfaceHandler_;
    std::unique_ptr<KeyInput> keyInput_;
    std::function<void()> onRelaunch_;
    // Not owning: the event queues Fabric built from the factory own these, and they live
    // as long as the Scheduler does, which is as long as this object does.
    std::shared_ptr<std::vector<WebOSEventBeat *>> eventBeats_;
    bool surfaceRunning_{false};
    QSize screenSize_{1920, 1080};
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
};

}  // namespace facebook::react::webos
