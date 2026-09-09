#include "ReactHost.h"
#include "ModalHostViewScreenSize.h"
#include <react/renderer/components/modal/ModalHostViewComponentDescriptor.h>

#include "CoreModules.h"
#include "DevServer.h"
#include "TextInputComponent.h"
#if RN_WEBOS_HAVE_VIDEO
#include "VideoComponent.h"
#endif
#include "ExceptionsManager.h"
#include "FontRegistry.h"
#include "HeapLog.h"
#include "JsLog.h"
#include "JSRuntimeFactory.h"
#include "KeyInput.h"
#include "LunaService.h"
#include "ModuleLoader.h"
#include "NetInfo.h"
#include "Networking.h"
#include "WebSocketModule.h"
#include "MountingManager.h"
#include "TextMeasure.h"
#include "QtEventLoop.h"
#include "Startup.h"

#include <algorithm>
#include <atomic>
#include <string_view>
#include <iomanip>
#include <utility>
#include <QtCore/QCoreApplication>
#include <QtCore/QByteArray>
#include <QtCore/QPointer>
#include <QtGui/QGuiApplication>
#include <QtGui/QInputMethod>
#include "WebOSEventBeat.h"

#include <glog/logging.h>
#include <NativeComponentRegistryBinding.h>
#include <jsi/JSIDynamic.h>
#include <cxxreact/JSBigString.h>
#include <react/nativemodule/defaults/DefaultTurboModules.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/featureflags/ReactNativeFeatureFlagsDefaults.h>
#include <react/renderer/animationbackend/AnimationChoreographer.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/components/FBReactNativeSpec/ComponentDescriptors.h>
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/image/ImageComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/text/ParagraphComponentDescriptor.h>
#include <react/renderer/components/text/RawTextComponentDescriptor.h>
#include <react/renderer/components/text/TextComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/renderer/runtimescheduler/RuntimeSchedulerCallInvoker.h>
#include <react/renderer/scheduler/SchedulerDelegate.h>
#include <react/renderer/scheduler/SchedulerToolbox.h>
#include <ReactCommon/TurboModuleBinding.h>
#include <react/renderer/uimanager/UIManagerBinding.h>

#include <folly/json.h>

#include <unistd.h>

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace facebook::react::webos {

// Every error JavaScript has reported this process. Written from the runtime's callbacks,
// which are plain function pointers with nothing to capture, so it is a namespace-scope
// counter rather than a member - and atomic because the JS thread writes it while whoever
// asks reads from Qt's.
static std::atomic<int> jsErrors{0};

int ReactHost::jsErrorCount() {
    return jsErrors.load();
}

// And the warnings, beside them and for the same reason. Kept apart because they mean
// different things to a run: an error fails it, a warning is only reported - see
// rn-host's --smoke, which prints both and exits on one of them.
static std::atomic<int> jsWarnings{0};

int ReactHost::jsWarningCount() {
    return jsWarnings.load();
}

// Whether this process is an automated run. Read once, when the runtime's globals are
// installed, and handed to JavaScript as __webosIsTesting - see installBindings and the
// header for what reads it and why it is the lever that stops LogBox drawing.
static std::atomic<bool> testRun{false};

void ReactHost::setTestRun(bool value) {
    testRun.store(value);
}

// Which of React Native's staged features this platform asks for.
//
// The animated backend is off by default and DefaultTurboModules will not hand out
// AnimatedModule without both of these, so `useNativeDriver: true` fails with "Native
// animated module is not available" - not a graceful degradation, an Invariant Violation
// that takes the tree with it. The module itself is cross-platform C++ and needs nothing
// from webOS, so there is no reason for this platform to be without it.
class WebOSFeatureFlags : public ReactNativeFeatureFlagsDefaults {
public:
    bool cxxNativeAnimatedEnabled() override { return true; }
    bool useSharedAnimatedBackend() override { return true; }
};

// Where the native animation driver gets its frames.
//
// The choreographer is the animation half of what EventBeat is for events: React Native
// supplies the interface, the platform supplies the clock. Nothing drives it on its own,
// and leaving the toolbox field null is not benign - Scheduler's constructor calls
// setAnimationBackend on it the moment the shared animated backend is enabled, and a
// television shows a crash dialog rather than an app.
//
// resume and pause are advisory: nothing is scheduled here beyond a flag, because the
// frame this rides on - ReactHost::tick - is already running for React's own sake.
class WebOSAnimationChoreographer : public AnimationChoreographer {
public:
    void resume() override { running_ = true; }
    void pause() override { running_ = false; }
    bool running() const { return running_; }

private:
    // Atomic because the two sides are different threads: AnimationBackend::start and
    // ::stop resume and pause this from whichever thread began the animation, while
    // ReactHost::tick reads it on the message queue thread sixty times a second. As a
    // plain bool that is a data race, and the read is exactly the shape an optimiser is
    // free to hoist out of the loop it sits in.
    std::atomic<bool> running_{false};
};

// SIGTERM, which on webOS 3 is the ONLY notice an app gets that it is being closed.
//
// SAM's `close` lifecycle event does not reach a native app on that firmware. The
// LSMessage* it stores from registerNativeApp has exactly one consumer in the whole
// binary - NativeAppLifeHandler::relaunch - and close() never looks the subscription up.
// It is a relaunch-only channel. Read out of /usr/sbin/sam on a uh6100 and confirmed by
// closing the app five times: no [lifecycle] close line was ever printed.
//
// What SAM does instead, in NativeAppLifeHandler::close:
//
//   g_timeout_add(1000, start_force_close, ...)         <- the budget, compiled in
//   run_close_system_command(pids, "SIGTERM")           <- /bin/kill -s SIGTERM <pids>
//
// so the app is signalled and has one second before start_force_close sends SIGKILL.
// Measured at 1324 ms and 1321 ms on that set, the extra ~320 ms being SAM's own
// popen("pstree -p ...") - hardware slowness, not budget, and deliberately not banked.
//
// Set from a signal handler, so nothing here may allocate, lock or call into JavaScript:
// a flag is set and ReactHost::tick, already running every 16 ms, picks it up. Sixteen
// milliseconds of latency against a thousand-millisecond budget is not worth a self-pipe
// and a QSocketNotifier.
static volatile std::sig_atomic_t g_terminationRequested = 0;

extern "C" void onTerminationSignal(int /*signal*/) { g_terminationRequested = 1; }

// requestAnimationFrame, paced to the frame clock.
//
// WHY THIS IS HERE AND NOT IN THE TIMER REGISTRY, because the next person to look will
// otherwise walk the same dead end: React Native's own rAF is a timer. TimerManager
// ::attachGlobals installs one that calls createTimer with a delay of 0 and a
// TimerSource::RequestAnimationFrame beside it, and that source argument is where the
// pacing was meant to come from. It never arrives anywhere it could be used.
// PlatformTimerRegistry declares only createTimer(timerID, delayMS), and TimerManager
// drops the source before calling the platform - so QtTimerRegistry cannot tell rAF from
// setTimeout(0). Both become a QTimer with an interval of 0, which in Qt means "again on
// every pass of the event loop". Measured on the desktop host that is ~220,000 callbacks
// per second, a mean gap of 0.00 ms and most of a core; an Animated.timing of 200 ms on
// the JavaScript driver produced 398 value updates, each one a shadow tree update and a
// commit, where about 13 were wanted (issue #14).
//
// Threading the source through to the registry would be the tidy fix and it is not
// available: ReactCommon is compiled from the CONSUMING app's react-native install, so a
// change there is one that every app using this package would have to apply for itself.
//
// So rAF is served here instead, deliberately shadowing React Native's.
// ReactInstance::initializeRuntime calls timerManager_->attachGlobals(runtime) and then,
// on the very next line, the bindings install function - the lambda in
// ReactHost::installBindings - and attachGlobals installs with a plain writable
// setProperty. Ours therefore lands second and wins. Nothing an app can observe changes
// except the pacing: the argument checks and their messages below are React Native's own,
// word for word, and the callback still receives a DOMHighResTimeStamp.
//
// What it buys is that "next frame" comes to mean to JavaScript exactly what it already
// means to the native driver - the 16 ms clock ReactHost::tick runs on, the same one
// WebOSAnimationChoreographer steps `useNativeDriver: true` from. The two drivers now
// advance on one clock rather than one of them free-running.
//
// Single-threaded on purpose, and therefore lock-free: JavaScript runs on the Qt main
// thread in this port (see platform/QtEventLoop.h), so the two host functions below and
// the dispatch out of tick() are all that thread. If a JS thread is ever introduced this
// needs a lock, and QtEventLoop.h is the file that would change.
class AnimationFrameQueue {
public:
    // Registration order is the contract - the web runs a frame's callbacks in the order
    // they were asked for - so this is a vector and not a map. The list is short: an app
    // with more than a handful of requests outstanding on one frame is doing something
    // unusual, and a linear cancel over that is cheaper than the hashing would be.
    uint32_t request(jsi::Runtime &runtime, const jsi::Value &callback) {
        // Skipping 0 on the wrap keeps the sentinel below meaning only what it says. Two
        // and a bit years of unbroken 60 Hz to get here, so this is insurance rather than
        // a case anyone will meet - but a wrapped handle would be silently cancelled at
        // birth, which is the kind of bug that is never found.
        if (nextHandle_ == 0) {
            nextHandle_ = 1;
        }
        const uint32_t handle = nextHandle_++;
        pending_.push_back(
                Request{handle, callback.getObject(runtime).getFunction(runtime)});
        return handle;
    }

    // Cancelling has to reach both lists. One that has not been dispatched is simply
    // dropped; one in the batch being run right now is MARKED rather than erased, because
    // the loop in dispatch() is walking that very vector. Cancelling from inside an
    // earlier callback of the same frame is specified behaviour, and apps lean on it to
    // stop an animation without letting one more frame of it through.
    void cancel(uint32_t handle) {
        if (handle == 0) {
            return;
        }
        for (auto request = pending_.begin(); request != pending_.end(); ++request) {
            if (request->handle == handle) {
                pending_.erase(request);
                return;
            }
        }
        for (auto &request : dispatching_) {
            if (request.handle == handle) {
                request.handle = 0;
            }
        }
    }

    // One frame's worth. Returns immediately when nothing asked for a frame, so an idle
    // app pays nothing for this - not even the performance.now() lookup below.
    void dispatch(jsi::Runtime &runtime) {
        if (pending_.empty()) {
            return;
        }

        // THE SWAP IS THE FIX. A callback that asks for another frame - which is how rAF
        // is normally used, and precisely what Animated's JavaScript driver does - must
        // land in the NEW pending list and run on the NEXT frame. Dispatching out of the
        // live list instead would let a self-rescheduling loop feed itself for as long as
        // the loop kept going, and the spin would merely have moved from the timer
        // registry to here.
        dispatching_.clear();
        dispatching_.swap(pending_);

        // One frame presents one timestamp, so performance.now() is read once for the
        // whole batch rather than per callback - which is both cheaper and the more
        // correct of the two. See RN$rafFn in TimerManager.cpp for the value's shape.
        const jsi::Value timestamp(frameTimestamp(runtime));

        for (auto &request : dispatching_) {
            // Cancelled by an earlier callback in this same batch.
            if (request.handle == 0) {
                continue;
            }
            try {
                request.callback.call(runtime, &timestamp, static_cast<size_t>(1));
            } catch (const jsi::JSError &error) {
                // One bad callback must not take the rest of the frame with it. Reported
                // the way every other unhandled JavaScript error in this file is - counted
                // so --smoke fails on it, and printed so it is visible as it happens.
                ++jsErrors;
                LOG(ERROR) << "[js] unhandled in requestAnimationFrame: "
                           << error.getMessage();
            } catch (const std::exception &failure) {
                ++jsErrors;
                LOG(ERROR) << "[js] unhandled in requestAnimationFrame: "
                           << failure.what();
            }
        }
        // Released here rather than at the top of the next frame: these hold jsi::Function
        // references, and holding them a frame longer than they are needed keeps whatever
        // they close over alive for that long too.
        dispatching_.clear();
    }

private:
    struct Request {
        // Zero means cancelled while this batch was being dispatched; handles handed out
        // to JavaScript start at 1 so the value can never collide with a live one.
        uint32_t handle;
        jsi::Function callback;
    };

    // performance.now(), defensively. It is installed by React Native's own polyfills
    // during InitializeCore, so it is there in practice - but a frame is not the place to
    // find out otherwise. A bundle that has not got that far yet, or a runtime where the
    // lookup throws, gets a timestamp of 0 rather than a dropped frame.
    static double frameTimestamp(jsi::Runtime &runtime) {
        try {
            auto performance = runtime.global().getProperty(runtime, "performance");
            if (!performance.isObject()) {
                return 0;
            }
            auto performanceObject = performance.getObject(runtime);
            auto now = performanceObject.getProperty(runtime, "now");
            if (!now.isObject() || !now.getObject(runtime).isFunction(runtime)) {
                return 0;
            }
            auto value = now.getObject(runtime).getFunction(runtime).callWithThis(
                    runtime, performanceObject);
            return value.isNumber() ? value.getNumber() : 0;
        } catch (const std::exception &) {
            return 0;
        }
    }

    std::vector<Request> pending_;
    std::vector<Request> dispatching_;
    // Positive and monotonic, as the web requires of a handle.
    uint32_t nextHandle_{1};
};

// The delegate is how Fabric reaches a platform. Every finished transaction arrives here
// and goes straight to the item tree - on this thread, because JavaScript runs on it too.
class MountingSchedulerDelegate : public SchedulerDelegate {
public:
    explicit MountingSchedulerDelegate(MountingManager &mountingManager)
        : mountingManager_(mountingManager) {}

    void schedulerDidFinishTransaction(
            const std::shared_ptr<const MountingCoordinator> &mountingCoordinator) override {
        if (auto transaction = mountingCoordinator->pullTransaction()) {
            mountingManager_.performTransaction(*transaction);
        }
    }

    // Called when the platform, rather than React, decides it is time to draw. Same work.
    void schedulerShouldRenderTransactions(
            const std::shared_ptr<const MountingCoordinator> &mountingCoordinator) override {
        schedulerDidFinishTransaction(mountingCoordinator);
    }

    void schedulerShouldMergeReactRevision(SurfaceId /*surfaceId*/) override {}
    void schedulerDidRequestPreliminaryViewAllocation(const ShadowNode & /*shadowNode*/) override {}
    void schedulerDidDispatchCommand(const ShadowView &shadowView, const std::string &name,
                                     const folly::dynamic &args) override {
        mountingManager_.dispatchCommand(shadowView.tag, name, args);
    }
    void schedulerDidSendAccessibilityEvent(const ShadowView & /*shadowView*/,
                                            const std::string & /*eventType*/) override {}
    void schedulerDidSetIsJSResponder(const ShadowView & /*shadowView*/, bool /*isJSResponder*/,
                                      bool /*blockNativeResponder*/) override {}
    // One frame of a native-driven animation. This was an empty override, which is why
    // `useNativeDriver: true` appeared to do nothing: the driver ran, produced a value per
    // frame, handed it here and had it dropped - so the view only moved when JavaScript
    // committed the end value, and the animation looked like a jump.
    void schedulerShouldSynchronouslyUpdateViewOnUIThread(
            Tag tag, const folly::dynamic &props) override {
        mountingManager_.synchronouslyUpdateProps(tag, props);
    }
    void schedulerDidUpdateShadowTree(
            const std::unordered_map<Tag, folly::dynamic> & /*tagToProps*/) override {}
    void schedulerDidCaptureViewSnapshot(Tag /*tag*/, SurfaceId /*surfaceId*/) override {}
    void schedulerDidSetViewSnapshot(Tag /*sourceTag*/, Tag /*targetTag*/,
                                     SurfaceId /*surfaceId*/) override {}
    void schedulerDidClearPendingSnapshots() override {}

private:
    MountingManager &mountingManager_;
};

ReactHost::ReactHost(QQuickItem *rootItem)
    : messageQueueThread_(std::make_shared<QtMessageQueueThread>()),
      mountingManager_(std::make_unique<MountingManager>(rootItem)) {
    // FIRST, because it decides whether anything below it is audible. Every [heap] line in
    // this port is VLOG(1) and glog drops those unless FLAGS_v >= 1, so the environment
    // variables that arm the heap instrument raise the verbosity too - see
    // platform/HeapLog.h. Here rather than in startHeapDiagnostics() because the earliest
    // [heap] line of a run is the config line JSRuntimeFactory writes while makeJSRuntime()
    // is building the runtime, which is several statements below this one.
    heapLogArmVerbosity();

    // Text measurement, which React reaches through a pointer rather than by linking - the
    // one call that runs from the neutral side into Qt, and so the one thing a compat
    // build's two halves cannot share. Installed here rather than in main() because it has
    // to be true for every entry point there is: the app, the desktop host, and the tests.
    // platform/TextMeasure.h has the reasoning.
    installQtTextMeasurement();

    // And the fonts that measurement will be asked for. Here for installQtTextMeasurement's
    // reason and one of its own: QFontDatabase needs a QGuiApplication, which every
    // entry point has built by the time it constructs a host and none of them has before.
    // Nothing has measured a glyph yet at this point, which is what lets the table it
    // builds be read afterwards without a lock. See platform/FontRegistry.h.
    fonts::registerApplicationFonts();

    // Before anything reads a flag: the values are cached on first use, and overriding
    // after that is refused.
    static bool flagsSet = false;
    if (!flagsSet) {
        flagsSet = true;
        ReactNativeFeatureFlags::override(std::make_unique<WebOSFeatureFlags>());
    }

    auto timerRegistry = std::make_unique<QtTimerRegistry>();
    timerRegistry_ = timerRegistry.get();
    timerManager_ = std::make_shared<TimerManager>(std::move(timerRegistry));

    // BEFORE makeJSRuntime(), which is where the heap ceiling is computed and cached, and
    // that ordering is the whole reason this is a blocking call rather than a subscription.
    // See probeMemoryStatus for what it asks and what it costs.
    probeMemoryStatus();

    instance_ = std::make_unique<ReactInstance>(
            makeJSRuntime(), messageQueueThread_, timerManager_,
            [](jsi::Runtime & /*runtime*/, const JsErrorHandler::ProcessedError &error) {
                ++jsErrors;
                LOG(ERROR) << "[js] unhandled: " << error.message;
            });
    timerManager_->setRuntimeExecutor(instance_->getBufferedRuntimeExecutor());

    // TimerManager owns the registry but not the firing: the registry only knows Qt timers
    // went off, and this is what turns that back into a JavaScript callback.
    timerRegistry_->setCallback([this](uint32_t timerID) { timerManager_->callTimer(timerID); });

    runtimeScheduler_ = instance_->getRuntimeScheduler();
    runtimeExecutor_ = instance_->getUnbufferedRuntimeExecutor();

    contextContainer_ = std::make_shared<const ContextContainer>();
    mountingManager_->setContextContainer(contextContainer_);
    // Scheduler's constructor looks the RuntimeScheduler up here by key rather than taking
    // it as an argument. Leave it out and the assertion that would say so is compiled out
    // of a release build; what happens instead is std::bad_optional_access from inside a
    // constructor. Weak, because the ReactInstance owns it.
    contextContainer_->insert(RuntimeSchedulerKey,
                              std::weak_ptr<RuntimeScheduler>(runtimeScheduler_));

    schedulerDelegate_ = std::make_unique<MountingSchedulerDelegate>(*mountingManager_);

    SchedulerToolbox toolbox{};
    toolbox.contextContainer = contextContainer_;
    toolbox.runtimeExecutor = runtimeExecutor_;
    toolbox.bridgelessBindingsExecutor = std::nullopt;
    animationChoreographer_ = std::make_shared<WebOSAnimationChoreographer>();
    toolbox.animationChoreographer = animationChoreographer_;
    toolbox.componentRegistryFactory =
            [this](const EventDispatcher::Weak &eventDispatcher,
                   const std::shared_ptr<const ContextContainer> &contextContainer)
            -> SharedComponentDescriptorRegistry {
        // What this platform can mount. Images and the rest join this list as the
        // components behind them are implemented.
        //
        // Text is three descriptors, not one: <Text> becomes a Paragraph, nested <Text>
        // becomes Text, and the string inside becomes RawText. Registering only Paragraph
        // gets an empty paragraph, because its children have nowhere to go.
        //
        // Kept on the host rather than in this scope: the registry it returns holds a bare
        // reference back to it, and asks it for any component that is not in the list
        // below. A local would be destroyed here, and the first such component - LogBox's,
        // in a dev bundle - would call through the wreckage.
        componentProviders_ = std::make_shared<ComponentDescriptorProviderRegistry>();
        auto &providerRegistry = componentProviders_;
        providerRegistry->add(concreteComponentDescriptorProvider<RootComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ParagraphComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<TextComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<RawTextComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ImageComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ScrollViewComponentDescriptor>());
        providerRegistry->add(
                concreteComponentDescriptorProvider<WebOSTextInputComponentDescriptor>());
#if RN_WEBOS_HAVE_VIDEO
        providerRegistry->add(
                concreteComponentDescriptorProvider<WebOSVideoComponentDescriptor>());
#endif
        // <Modal>. Without this the component has no descriptor, mounts as a plain view
        // laid out inline, and everything behind it stays visible through it.
        providerRegistry->add(
                concreteComponentDescriptorProvider<ModalHostViewComponentDescriptor>());
        // Dev-only, and mounted by AppContainer in every development bundle whether an app
        // asks for it or not - so leaving it out is not a choice about debugging tools, it
        // is a choice about whether a dev bundle renders at all.
        providerRegistry->add(
                concreteComponentDescriptorProvider<DebuggingOverlayComponentDescriptor>());
        // Fabric asks here before giving up on a component, so this is where a missing one
        // can be named. Nothing is registered in response - the point is that the name
        // reaches the log, because the alternative is a silent fallback and a screen with
        // a hole in it that nothing explains.
        providerRegistry->setComponentDescriptorProviderRequest([](ComponentName name) {
            LOG(WARNING) << "[fabric] no component descriptor for <" << name << ">";
        });

        auto registry = providerRegistry->createComponentDescriptorRegistry(
                {eventDispatcher, contextContainer, nullptr});

        // What to do about a component this platform does not have. Without a fallback the
        // registry throws, and one unknown component takes down the whole tree - which in a
        // dev bundle means LogBox's internals decide whether the app renders at all. An
        // UnimplementedView lays out as an empty box instead, so the rest of the screen
        // survives and the gap is visible where it belongs.
        return registry;
    };
    // Fabric batches events and flushes them on a beat, and the beat is the platform's to
    // give: request() only raises a flag, and induce() - which ReactHost::tick calls once a
    // frame - is what delivers. The base class would compile and never deliver an event.
    eventBeats_ = std::make_shared<std::vector<WebOSEventBeat *>>();
    toolbox.eventBeatFactory =
            [runtimeScheduler = runtimeScheduler_, beats = eventBeats_](
                    std::shared_ptr<EventBeat::OwnerBox> ownerBox) -> std::unique_ptr<EventBeat> {
        auto beat = std::make_unique<WebOSEventBeat>(std::move(ownerBox), *runtimeScheduler);
        beats->push_back(beat.get());
        return beat;
    };

    scheduler_ = std::make_shared<Scheduler>(toolbox, nullptr, schedulerDelegate_.get());

    // Named DO_NOT_USE_THIS_IS_BROKEN upstream because a handle is only unambiguous within
    // one surface, and the registry it consults is global. This app has one surface, and
    // the alternative - reading the animated payload by hand, property by property - is
    // worse: it would silently stop working the moment the native driver is allowed to
    // animate something new. Revisit if this ever runs more than one surface.
    mountingManager_->setDescriptorLookup([this](ComponentHandle handle) {
        return scheduler_->findComponentDescriptorByHandle_DO_NOT_USE_THIS_IS_BROKEN(handle);
    });

    // A platform has to drive React: expired scheduler tasks, then the microtask
    // checkpoint React 19 renders inside. Neither happens on its own, and one pass is not
    // enough - a render commits, the commit schedules an effect, the effect sets state.
    // Once per frame is the rate everything else here already runs at.
    auto *frameTimer = new QTimer(messageQueueThread_.get());
    frameTimer->setInterval(16);
    QObject::connect(frameTimer, &QTimer::timeout, messageQueueThread_.get(), [this]() { tick(); });
    frameTimer->start();

    // Who this app is. SAM puts it in the environment of every app it launches, which is
    // the only source that is right for whichever binary happens to be running - a
    // hard-coded id means one app asking webOS about another, and getting another app's
    // lifecycle interface back.
    const QByteArray launchedAppId = qgetenv("APPID");
    if (!launchedAppId.isEmpty()) {
        appId_ = launchedAppId.toStdString();
    }

    installBindings();
    watchApplicationState();
    watchKeyboard();
    watchMemoryPressure();
    registerWithLifeCycle();
    startHeapDiagnostics();

    // SIGTERM is how a close actually arrives on webOS 3, so it is caught here rather than
    // left to the default disposition, which kills the process before JavaScript hears
    // anything. SA_RESTART so that a syscall interrupted by it is resumed rather than
    // failing with EINTR - the handler only sets a flag and everything real happens on the
    // next tick, so there is nothing that wants an interrupted syscall to stay interrupted.
    //
    // Deliberately not SIGINT: on the host target Ctrl-C should still kill a run outright
    // rather than spending three quarters of a second on listeners nobody is waiting for.
    struct sigaction termAction {};
    termAction.sa_handler = &onTerminationSignal;
    sigemptyset(&termAction.sa_mask);
    termAction.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &termAction, nullptr);
}

ReactHost::~ReactHost() {
    stopSurface();
    // Before the members are destroyed, which is the point of it being here rather than in
    // ~ModuleLoader: `the runtime is going away` and `this object is being freed` are two
    // different moments, and a module that owns a thread or a luna subscription needs the
    // first one while the runtime it may still call into is intact. See RNRegistrar's
    // onRuntimeTeardown.
    if (nativeModules_ != nullptr) {
        nativeModules_->runTeardown();
    }
}

// Whether this runtime answers to `name` itself.
//
// Asked only of a plugin, and only at the moment it registers, so that a module calling
// itself NetInfo is REFUSED with an explanation rather than accepted into a map nothing
// will ever consult. The provider below already makes shadowing impossible by consulting
// plugins last; this is what makes it legible.
//
// The two halves of the answer are deliberately different in kind. This port's own modules
// are listed by their kModuleName CONSTANTS, not by string literals - the same symbols the
// provider tests against, so a module renamed in CoreModules.h cannot drift out of this
// list without the compiler saying so. React Native's own are answered by asking
// DefaultTurboModules, because that list is upstream's and changes without us: three of its
// entries are behind feature flags, so no literal here could be right on every build. It
// costs one throwaway module per plugin registration, all of them plain constructors that
// subscribe to nothing - which is precisely why the same trick is NOT used for the list
// above, where constructing a NetInfo to find out that it exists would open a luna
// subscription to answer a question about a name.
bool ReactHost::servesModuleName(const std::string &name,
                                 const std::shared_ptr<CallInvoker> &callInvoker) {
    static const std::string_view ours[] = {
            ExceptionsManager::kModuleName,  DeviceInfo::kModuleName,
            Appearance::kModuleName,         LunaService::kModuleName,
            NetInfo::kModuleName,            Networking::kModuleName,
            BlobModule::kModuleName,         FileReaderModule::kModuleName,
            WebSocketModule::kModuleName,    SourceCode::kModuleName,
            DevSettings::kModuleName,        AppState::kModuleName,
            AccessibilityInfoModule::kModuleName,
            Vibration::kModuleName,          Clipboard::kModuleName,
            ImageLoaderModule::kModuleName,  DevMenu::kModuleName,
            DeviceEventManager::kModuleName,
            LinkingManager::kModuleName,     StatusBarManager::kModuleName,
    };
    for (const std::string_view mine : ours) {
        if (name == mine) {
            return true;
        }
    }
    return DefaultTurboModules::getTurboModule(name, callInvoker) != nullptr;
}

// Where an app's own .so modules are, and the one call that opens them.
//
//   <appdir>/lib/modules   what an ipk carries. lib/ is already on the loader's path
//                          through the executable's $ORIGIN/lib RPATH, so a module that
//                          links libjsi or the shipped libstdc++ finds them where it sits.
//   $RN_WEBOS_MODULES      an override, which is how `rn-host --modules <dir>` reaches this
//                          without the desktop host needing an application directory laid
//                          out like an ipk. Additive, exactly as RN_WEBOS_FONTS is, and for
//                          the same reason: a run that adds one module under test must
//                          still get the ones the app ships.
void ReactHost::loadNativeModules(const std::shared_ptr<CallInvoker> &callInvoker,
                                  uint32_t qrealWidth) {
    const std::string appDir = QCoreApplication::applicationDirPath().toStdString();
    nativeModules_ = std::make_unique<ModuleLoader>(
            callInvoker, appDir, qrealWidth,
            [callInvoker](const std::string &name) {
                return servesModuleName(name, callInvoker);
            });
    nativeModules_->loadFrom(appDir + "/lib/modules");
    const QByteArray override = qgetenv("RN_WEBOS_MODULES");
    if (!override.isEmpty()) {
        nativeModules_->loadFrom(override.toStdString());
    }
}

void ReactHost::installBindings() {
    animationFrames_ = std::make_unique<AnimationFrameQueue>();
    instance_->initializeRuntime({}, [this](jsi::Runtime &runtime) {
        UIManagerBinding::createAndInstallIfNeeded(runtime, scheduler_->getUIManager());

        // Every host component React resolves passes through here. Answering true for
        // everything is honest only while the component registry above is the whole story.
        //
        // It is not quite, on one set: webOS 1 ships no Qt Multimedia, so <Video> is
        // compiled out. Answering from the registry instead is the obvious fix and the
        // wrong one - React asks by the name in the VIEW CONFIG, "RCTView" where the
        // descriptor is called "View", so a registry lookup would deny the components that
        // do exist. The one component that is genuinely optional says so below.
        bindHasComponentProvider(runtime, [](const std::string & /*name*/) { return true; });

        // What this build actually has, for the JavaScript that has to render something
        // else when it does not. A bundle is built once and runs on every set, so this
        // cannot be a build-time question on the JavaScript side; js/Video.webos.js reads
        // it and draws an empty box with an onError rather than leaving a hole nothing
        // explains.
        //
        // RN_WEBOS_NO_VIDEO makes a build that HAS video answer as one that does not, which
        // is the only way to see what a webOS 1 viewer sees without owning a 2014 set.
        const bool haveVideo =
                RN_WEBOS_HAVE_VIDEO != 0 && !qEnvironmentVariableIsSet("RN_WEBOS_NO_VIDEO");
        jsi::Object capabilities(runtime);
        capabilities.setProperty(runtime, "video", jsi::Value(haveVideo));
        runtime.global().setProperty(runtime, "__webosCapabilities", capabilities);

        // Whether anyone is watching this screen.
        //
        // Read by js/Platform.webos.js, which answers Platform.isTesting with it - which
        // is in turn what React Native's LogBox reads when it installs itself, to decide
        // whether to draw its notification strip over the app. See ReactHost::setTestRun
        // for the whole of that chain and why the lever is here rather than in an app's
        // JavaScript; see rn-host's --dev-overlay for what turns it on.
        //
        // Set here, in the same breath as the capabilities, because both have to exist
        // before the bundle is evaluated: LogBox installs during InitializeCore, which is
        // the first thing a bundle runs, and a global that arrives afterwards is a global
        // that arrives too late.
        runtime.global().setProperty(runtime, "__webosIsTesting", jsi::Value(testRun.load()));

        // Whatever the launch carried, for the app that does not read its root component's
        // props.
        //
        // The props are the shape every React Native platform already has - Android's
        // getLaunchOptions, Apple's initialProperties - and startSurface hands
        // launchParameters_ to setProps for exactly that reason. But a root component is
        // free to ignore the props it is given, and most are written that way: an entry
        // point of `AppRegistry.registerComponent('App', () => App)` around a component
        // that takes no arguments leaves a deep link nowhere to land. This is the other
        // half, readable from anywhere in the bundle without threading a prop through
        // every screen - and js/LaunchParameters.webos.js is what an app is meant to
        // import, rather than reading a double-underscored global itself.
        //
        // Installed here, with the two above, because it has to exist before the bundle is
        // evaluated: an app that decides at module scope which screen to register reads
        // this during that first evaluation and not a moment later. Whatever it holds now
        // is only the beginning - see publishLaunchParameters, which sets it again when
        // the arguments are parsed and every time a relaunch brings new ones.
        runtime.global().setProperty(runtime, "__webosLaunchParameters",
                                     jsi::valueFromDynamic(runtime, launchParameters_));

        // console, in the native log.
        //
        // React Native's console polyfill installs itself over the runtime's console when
        // and only when this exists - see @react-native/js-polyfills/console.js, which
        // checks for it at bundle startup, which is why it has to be installed before the
        // bundle is evaluated rather than alongside the other modules.
        //
        // Without it a console.error goes to LogBox and nowhere else, and LogBox is drawn
        // by the very tree that just failed to render: the app is blank, the log is empty,
        // and the message explaining why is inside the thing that cannot draw it.
        runtime.global().setProperty(
                runtime, "nativeLoggingHook",
                jsi::Function::createFromHostFunction(
                        runtime, jsi::PropNameID::forAscii(runtime, "nativeLoggingHook"), 2,
                        [](jsi::Runtime &rt, const jsi::Value & /*thisVal*/,
                           const jsi::Value *args, size_t count) -> jsi::Value {
                            if (count < 1 || !args[0].isString()) {
                                return jsi::Value::undefined();
                            }
                            // 0 trace, 1 info, 2 warn, 3 error - the polyfill's own scale.
                            const double level =
                                    (count > 1 && args[1].isNumber()) ? args[1].getNumber() : 1;
                            static const char *const kNames[] = {"trace", "info", "warn",
                                                                 "error"};
                            const int index = (level >= 0 && level <= 3)
                                                      ? static_cast<int>(level) : 1;
                            // Counted, not only printed. React reports a render that threw
                            // through console.error and nothing else - "View config getter
                            // callback for component `RCTText` must be a function" arrives
                            // here, the screen stays black, and the process exits 0.
                            if (index == 3) {
                                ++jsErrors;
                            }
                            // Warnings counted too, since nothing else counts them any
                            // more: they used to announce themselves by drawing a strip
                            // over the app, and that strip is now suppressed under --grab
                            // and --smoke - see ReactHost::setTestRun. --smoke prints this
                            // count so a warning is still noticed the day it appears.
                            if (index == 2) {
                                ++jsWarnings;
                            }
                            const std::string text = args[0].getString(rt).utf8(rt);
                            // Through glog, at the severity the JavaScript asked for -
                            // console.error is an error in /var/log/messages and a warning
                            // is a warning, so PmLogCtl and a level filter select the same
                            // set a reader would. LOG_AT_LEVEL rather than four branches
                            // because the severity is a value here and LOG()'s is a token.
                            //
                            // Still unconditional and still on stderr: FLAGS_logtostderr
                            // means glog writes there too, and whoever is running rn-host
                            // reads that stream as it happens.
                            static const google::LogSeverity kSeverities[] = {
                                    google::GLOG_INFO, google::GLOG_INFO, google::GLOG_WARNING,
                                    google::GLOG_ERROR};
                            LOG_AT_LEVEL(kSeverities[index])
                                    << "[js " << kNames[index] << "] " << text;
                            // And into --log-file, for the television, where stderr goes
                            // nowhere at all - see platform/JsLog.h.
                            writeJsLog(kNames[index], text);
                            return jsi::Value::undefined();
                        }));

        // requestAnimationFrame, ours rather than React Native's.
        //
        // This runs immediately after TimerManager::attachGlobals installed React
        // Native's, on the next line of ReactInstance::initializeRuntime, and that one was
        // set with a plain writable setProperty - so these two overwrite it. The class
        // comment on AnimationFrameQueue has the whole of why, including why the tidy fix
        // in the timer registry is not available to this port.
        //
        // The argument checks and their messages are React Native's own, copied word for
        // word, so an app that feeds rAF something that is not a function still gets
        // exactly the error it would get anywhere else.
        runtime.global().setProperty(
                runtime, "requestAnimationFrame",
                jsi::Function::createFromHostFunction(
                        runtime, jsi::PropNameID::forAscii(runtime, "requestAnimationFrame"),
                        1,  // callback
                        [this](jsi::Runtime &rt, const jsi::Value & /*thisVal*/,
                               const jsi::Value *args, size_t count) -> jsi::Value {
                            if (count == 0) {
                                throw jsi::JSError(
                                        rt,
                                        "requestAnimationFrame must be called with at least "
                                        "one argument (i.e: a callback)");
                            }
                            if (!args[0].isObject() || !args[0].asObject(rt).isFunction(rt)) {
                                throw jsi::JSError(
                                        rt,
                                        "The first argument to requestAnimationFrame must be "
                                        "a function.");
                            }
                            return jsi::Value(static_cast<double>(
                                    animationFrames_->request(rt, args[0])));
                        }));

        runtime.global().setProperty(
                runtime, "cancelAnimationFrame",
                jsi::Function::createFromHostFunction(
                        runtime, jsi::PropNameID::forAscii(runtime, "cancelAnimationFrame"),
                        1,  // handle
                        [this](jsi::Runtime & /*rt*/, const jsi::Value & /*thisVal*/,
                               const jsi::Value *args, size_t count) -> jsi::Value {
                            // Anything that is not a handle we handed out is ignored rather
                            // than reported, which is what the web does with it.
                            if (count > 0 && args[0].isNumber()) {
                                const double handle = args[0].getNumber();
                                if (handle >= 1 && handle <= UINT32_MAX) {
                                    animationFrames_->cancel(static_cast<uint32_t>(handle));
                                }
                            }
                            return jsi::Value::undefined();
                        }));

        // Fast Refresh hands each changed module to this, and it exists nowhere else in a
        // bridgeless app: JSIExecutor installs it, and JSIExecutor is the legacy bridge.
        // metro-runtime falls back to a bare eval() when it is absent, which in Hermes
        // evaluates in global scope - so a module factory cannot see the bindings it
        // closes over, the injection fails, and metro asks for a full reload instead. The
        // symptom is that editing a file restarts the app rather than patching it.
        runtime.global().setProperty(
                runtime, "globalEvalWithSourceUrl",
                jsi::Function::createFromHostFunction(
                        runtime, jsi::PropNameID::forAscii(runtime, "globalEvalWithSourceUrl"),
                        2,
                        [](jsi::Runtime &rt, const jsi::Value & /*thisVal*/,
                           const jsi::Value *args, size_t count) -> jsi::Value {
                            if (count < 1 || !args[0].isString()) {
                                throw jsi::JSError(rt, "globalEvalWithSourceUrl: no source");
                            }
                            auto code = std::make_shared<const jsi::StringBuffer>(
                                    args[0].getString(rt).utf8(rt));
                            // The URL is what a stack trace names, so an error in a
                            // refreshed module points at the file just edited.
                            std::string url = (count > 1 && args[1].isString())
                                                      ? args[1].getString(rt).utf8(rt)
                                                      : "hmr";
                            return rt.evaluateJavaScript(code, url);
                        }));

        auto callInvoker =
                std::make_shared<RuntimeSchedulerCallInvoker>(instance_->getRuntimeScheduler());
        const QSize screenSize = screenSize_;
        auto bundlePath = bundlePath_;

        // The native modules an app ships as shared objects, opened HERE - after the
        // runtime and its invoker exist, and before TurboModuleBinding::install below, so
        // that the first thing JavaScript asks for can already be a plugin's. See
        // platform/ModuleLoader.h for the order the checks happen in and why that order is
        // the whole design.
        //
        // sizeof(qreal) rather than a word about it: this file is inside the Qt layer, so
        // in a compat build it is compiled once per ABI and each copy knows its own answer.
        // That is the same question app/abiguard.cpp asks the television, arriving here
        // already settled.
        loadNativeModules(callInvoker, static_cast<uint32_t>(sizeof(qreal)));
        // Making a module is one thing; keeping it alive is another, and turboModules_ is
        // what does the second - see its declaration in the header for what went wrong
        // without it.
        auto makeTurboModule = [this, callInvoker, screenSize, bundlePath](
                                       jsi::Runtime & /*runtime*/,
                                       const std::string &name) -> std::shared_ptr<TurboModule> {
                            // Without ExceptionsManager, getEnforcing throws while
                            // reporting some other error, and the error that mattered is
                            // never printed.
                            if (name == ExceptionsManager::kModuleName) {
                                return std::make_shared<ExceptionsManager>(callInvoker);
                            }
                            if (name == DeviceInfo::kModuleName) {
                                return std::make_shared<DeviceInfo>(callInvoker, screenSize);
                            }
                            if (name == Appearance::kModuleName) {
                                return std::make_shared<Appearance>(
                                        callInvoker,
                                        [this](const std::string &event, folly::dynamic payload) {
                                            emitDeviceEvent(event, std::move(payload));
                                        });
                            }
                            if (name == LunaService::kModuleName) {
                                return std::make_shared<LunaService>(callInvoker,
                                                                     lifeCycleVersion_);
                            }
                            // Whether the set is online, and being told when that changes.
                            // An app reaches it by importing
                            // @react-native-community/netinfo, which metro-config.js
                            // redirects to js/netinfo.webos.js; this is what that shim
                            // talks to.
                            if (name == NetInfo::kModuleName) {
                                return std::make_shared<NetInfo>(
                                        callInvoker,
                                        [this](const std::string &event, folly::dynamic payload) {
                                            emitDeviceEvent(event, std::move(payload));
                                        });
                            }
                            if (name == Networking::kModuleName) {
                                return std::make_shared<Networking>(
                                        callInvoker,
                                        [this](const std::string &event, folly::dynamic payload) {
                                            emitDeviceEvent(event, std::move(payload));
                                        });
                            }
                            // Blob and FileReader, which are networking modules in
                            // everything but name. React Native's fetch IS whatwg-fetch,
                            // and whatwg-fetch feature-detects Blob by calling `new
                            // Blob()`: without BlobModule that throws, fetch falls back to
                            // an arraybuffer response, and its text decoder is one byte to
                            // one code point - so every UTF-8 body came back as Latin-1
                            // mojibake (issue #13). Registering them is what puts fetch on
                            // the blob path it was written for, and it is also what makes
                            // Blob, File and FileReader exist at all for the libraries
                            // that feature-detect them (issue #15).
                            if (name == BlobModule::kModuleName) {
                                return std::make_shared<BlobModule>(callInvoker);
                            }
                            if (name == FileReaderModule::kModuleName) {
                                return std::make_shared<FileReaderModule>(callInvoker);
                            }
                            if (name == WebSocketModule::kModuleName) {
                                return std::make_shared<WebSocketModule>(
                                        callInvoker,
                                        [this](const std::string &event, folly::dynamic payload) {
                                            emitDeviceEvent(event, std::move(payload));
                                        });
                            }
                            if (name == SourceCode::kModuleName) {
                                return std::make_shared<SourceCode>(callInvoker, *bundlePath);
                            }
                            if (name == DevSettings::kModuleName) {
                                return std::make_shared<DevSettings>(callInvoker,
                                                                     [this]() { reload(); });
                            }
                            if (name == AppState::kModuleName) {
                                return std::make_shared<AppState>(callInvoker);
                            }
                            // setAccessibilityFocus is how an app moves the highlight from
                            // JavaScript. Posted to the main thread rather than called
                            // here: this runs on the JavaScript thread, and the focus
                            // manager reads the item tree.
                            if (name == AccessibilityInfoModule::kModuleName) {
                                return std::make_shared<AccessibilityInfoModule>(
                                        callInvoker, [this](int tag) {
                                            messageQueueThread_->runOnQueue([this, tag]() {
                                                mountingManager_->focusManager().requestFocus(
                                                        static_cast<Tag>(tag));
                                            });
                                        });
                            }
                            // Enforced modules an app reaches by importing rather
                            // than by using: getEnforcing throws where one is absent, and
                            // destructuring the react-native package evaluates every
                            // getter - so a missing Vibration takes down an app that never
                            // meant to vibrate anything.
                            if (name == Vibration::kModuleName) {
                                return std::make_shared<Vibration>(callInvoker);
                            }
                            if (name == Clipboard::kModuleName) {
                                return std::make_shared<Clipboard>(callInvoker);
                            }
                            if (name == ImageLoaderModule::kModuleName) {
                                return std::make_shared<ImageLoaderModule>(callInvoker);
                            }
                            if (name == DevMenu::kModuleName) {
                                return std::make_shared<DevMenu>(callInvoker,
                                                                 [this]() { reload(); });
                            }
                            if (name == DeviceEventManager::kModuleName) {
                                return std::make_shared<DeviceEventManager>(
                                        callInvoker, [this]() { exitApp(); });
                            }
                            if (name == LinkingManager::kModuleName) {
                                return std::make_shared<LinkingManager>(
                                        callInvoker,
                                        [this](const std::string &url, bool &accepted) {
                                            accepted = openUrl(url);
                                        });
                            }
                            if (name == StatusBarManager::kModuleName) {
                                return std::make_shared<StatusBarManager>(callInvoker);
                            }
                            if (auto core =
                                        DefaultTurboModules::getTurboModule(name, callInvoker)) {
                                return core;
                            }
                            // LAST, and that position is a guarantee rather than a
                            // preference: everything above is a module this runtime serves
                            // itself, so a plugin claiming one of those names can never be
                            // reached from here no matter what it registered. ModuleLoader
                            // refuses such a name outright as well, so the case is
                            // diagnosed rather than merely harmless - but the ordering is
                            // what makes it harmless even if that check is ever wrong.
                            return nativeModules_ != nullptr ? nativeModules_->find(name)
                                                             : nullptr;
        };

        TurboModuleBinding::install(
                runtime,
                TurboModuleProviderFunctionTypeWithRuntime(
                        [this, makeTurboModule](jsi::Runtime &rt, const std::string &name)
                                -> std::shared_ptr<TurboModule> {
                            const auto found = turboModules_.find(name);
                            if (found != turboModules_.end()) {
                                return found->second;
                            }
                            auto module = makeTurboModule(rt, name);
                            if (module != nullptr) {
                                turboModules_.emplace(name, module);
                            }
                            return module;
                        }));
    });
}

// The one shutdown path, whichever way the news arrived.
//
// THE BUDGET IS SAM'S, NOT A GUESS. NativeAppLifeHandler::close arms
// g_timeout_add(1000, start_force_close, ...) and then sends SIGTERM, so there is exactly
// one second before SIGKILL. 750 ms of that is given to JavaScript and the rest to getting
// out; if teardown overruns and SIGKILL lands during it, that is acceptable and expected -
// the event has already been delivered and the process is going away regardless. What must
// not overrun is the window the listener runs in.
//
// A window rather than a drain, because the listener is JavaScript and the interesting half
// of what it does is a microtask behind it. The loop keeps turning, so tick() goes on doing
// its usual callExpiredTasks and drainMicrotasks and the listener gets ordinary frames.
//
// The quit is unconditional. A listener that throws, hangs or never returns cannot hold the
// process open past the deadline - and holding it open would not help anyway, since SAM is
// counting to a thousand either way.
void ReactHost::beginShutdown(const char *reason) {
    if (shuttingDown_) {
        return;
    }
    shuttingDown_ = true;

    // 750 of SAM's 1000. The ~320 ms of extra life measured on a uh6100 is its own
    // popen("pstree -p ...") being slow and belongs to no contract; a faster set would not
    // grant it, so it is not spent.
    static constexpr int kShutdownBudgetMs = 750;
    LOG(INFO) << "[lifecycle] " << reason << ": closing, " << kShutdownBudgetMs
              << " ms for webosClose listeners";
    emitDeviceEvent("webosClose", folly::dynamic::object());
    SingleShot::call(kShutdownBudgetMs, messageQueueThread_.get(),
                     [] { QCoreApplication::quit(); });
}

void ReactHost::startHeapDiagnostics() {
    // NOTHING HAPPENS HERE UNLESS ASKED. Two getenv calls and two integer comparisons at
    // startup, and then this function returns: no timer is created, no callback is
    // connected, no vector is filled, and nothing is ever sampled. That matters more than
    // it usually does, because the one thing this instrument must not do is change the
    // number it exists to measure - an app carrying a heap sampler it is not using would
    // make every measurement of the ordinary case a measurement of the sampler.
    // The watcher is NOT one of the things that has to be asked for - it is on unless it is
    // turned off - so its line comes before the early return, and it is one line either way.
    // A run whose log does not say what the watcher was doing is a run whose memory figures
    // cannot be compared with any other run's.
    logHeapWatchConfiguration();

    const int intervalMs = heapLogIntervalMs();
    const std::vector<double> &snapshotTimes = heapSnapshotTimesMs();
    if (intervalMs <= 0 && snapshotTimes.empty()) {
        return;
    }

    if (intervalMs > 0) {
        VLOG(1) << "[heap] sampling every " << intervalMs << " ms, "
                << (heapLogCollectsFirst() ? "after a forced collection each time"
                                           : "WITHOUT a forced collection - policy, not "
                                             "retention; see platform/HeapLog.h");
        // Parented to the message queue thread object, like the frame timer above: it is
        // the QObject that lives exactly as long as this host does, and a timer parented to
        // it dies with it.
        auto *sampler = new QTimer(messageQueueThread_.get());
        sampler->setInterval(intervalMs);
        QObject::connect(sampler, &QTimer::timeout, messageQueueThread_.get(), [this]() {
            // Through the runtime executor rather than straight at a jsi::Runtime, because
            // there is no other legal way to touch one: the runtime belongs to the
            // JavaScript queue, and a collection started from outside it while a render is
            // half way through would be a data race on the heap being measured. The
            // executor runs this after whatever JavaScript work is already queued, so a
            // sample is taken between tasks and never inside one.
            runtimeExecutor_([](jsi::Runtime &runtime) { sampleHeap(runtime, "heapLog"); });
        });
        sampler->start();
    }

    for (const double atMs : snapshotTimes) {
        // Measured from process start, not from here, so that `heapSnapshot=2000,180000`
        // means the same thing on a television that takes 900 ms to reach this line as it
        // does on a desktop that takes 200 - and the same thing as the ms= column in the
        // sample lines, which is what a before/after pair has to be lined up against.
        const double delayMs = atMs - millisecondsSinceStart();
        SingleShot::call(delayMs > 0 ? static_cast<int>(delayMs) : 0,
                         messageQueueThread_.get(), [this, atMs]() {
                             runtimeExecutor_([atMs](jsi::Runtime &runtime) {
                                 writeHeapSnapshot(runtime, atMs);
                             });
                         });
    }
}

void ReactHost::tick() {
    // Events first: anything the remote produced since the last frame is flushed into
    // JavaScript, so the state it sets is rendered by the work below rather than a frame
    // later.
    for (auto *beat : *eventBeats_) {
        beat->beat();
    }

    // Then the animation frame, if the backend asked to be running. This is what advances
    // every animation with useNativeDriver: true - the values are stepped here in C++ and
    // committed straight to the shadow tree, without a round trip through JavaScript.
    if (animationChoreographer_ && animationChoreographer_->running()) {
        animationChoreographer_->onAnimationFrame(animationChoreographer_->now());
    }

    // SIGTERM, noticed at most one frame after it arrived. See the note beside
    // onTerminationSignal for why this is a flag rather than anything cleverer.
    if (g_terminationRequested != 0 && !shuttingDown_) {
        beginShutdown("SIGTERM");
    }

    runtimeExecutor_([this](jsi::Runtime &runtime) {
        // rAF callbacks first, for the same reason the event beats went first above: the
        // web runs a frame's animation callbacks before style and paint, so whatever state
        // one of them sets is rendered by the commit this frame rather than the next one.
        // Running them after callExpiredTasks would cost every rAF-driven animation a
        // frame of latency. See AnimationFrameQueue for why JavaScript's rAF is this
        // platform's to drive at all.
        if (animationFrames_) {
            animationFrames_->dispatch(runtime);
        }
        runtimeScheduler_->callExpiredTasks(runtime);
        runtime.drainMicrotasks();

        // Last, after the frame's JavaScript is finished and its microtasks are drained,
        // which is the only point in a frame where the garbage this frame made is actually
        // garbage. Returns after one clock comparison on all but one frame in three hundred;
        // see platform/HeapLog.h for what it does on the others and why it is a feature
        // rather than an instrument.
        watchHeap(runtime);
    });
}

void ReactHost::emitDeviceEvent(const std::string &name, folly::dynamic payload) {
    // RCTDeviceEventEmitter is React Native's own channel from native to JavaScript, and
    // callFunctionOnModule is how a platform reaches it. The networking module's progress
    // events travel this way, which is also how they do on Android and Apple.
    instance_->callFunctionOnModule("RCTDeviceEventEmitter", "emit",
                                    folly::dynamic::array(name, std::move(payload)));
}

void ReactHost::reload() {
    // Restarting the process is the honest way to reload here. Rebuilding a ReactInstance
    // in place means tearing down a Hermes runtime that the scheduler, the mounting layer
    // and every mounted view still reference - the same teardown that crashes on exit -
    // and a developer pressing reload does not care which of the two happened, only that
    // the next frame shows their edit.
    //
    // SAM relaunches the app; this process leaves without unwinding, as on close.
    //
    // Say so before going. A silent _exit is indistinguishable from a crash in the log,
    // and Fast Refresh reaches here whenever it cannot patch a module - so an unannounced
    // relaunch loop reads as "the app renders nothing" rather than as what it is.
    LOG(INFO) << "[dev] reloading: restarting the process";
    LunaService::callWithoutRuntime("luna://com.webos.applicationManager/launch",
                                    R"({"id":")" + appId_ + R"("})");
    std::fflush(nullptr);
    _exit(0);
}

void ReactHost::exitApp() {
    // What BackHandler falls back to when no subscription claimed the press, and the only
    // thing on a television that Back can mean once there is nothing left to pop.
    //
    // SAM is asked to close the app rather than the app closing itself: SAM launched it,
    // SAM tells the rest of the system it is gone, and it answers by sending the `close`
    // lifecycle event that registerWithLifeCycle already handles - so the shutdown path is
    // the same one a viewer pressing Home takes, not a second one that only Back can reach.
    LOG(INFO) << "[lifecycle] back with nothing to pop: asking SAM to close";
    LunaService::callWithoutRuntime("luna://com.webos.applicationManager/closeByAppId",
                                    R"({"id":")" + appId_ + R"("})");
}

// The parameters a launch or a relaunch carried, in whichever shape they arrived in.
//
// TWO SHAPES, and for a long time only one of them was read. Newer SAM nests them under
// "parameters"; webOS 3.4.0's does not - measured on a uh6100, from the argv of a running
// app launched with two parameters:
//
//   {"devServer":"127.0.0.1:8099","@system_native_app":true,
//    "nid":"org.webosbrew.rn.example","launchHidden":false,"componentLog":"1"}
//
// There is no wrapper there: the parameters ARE the payload, sitting beside SAM's own
// fields. So every launch parameter was dropped on that generation of firmware - a deep
// link, and `-p devServer=` with it, which is why pointing a webOS 3 set at Metro appeared
// to do nothing at all and said nothing about why.
//
// That was 77567f0, and it fixed the LAUNCH path only. The relaunch handler in
// registerWithLifeCycle went on reading `reply["parameters"]` and nothing else, so on the
// same sets a deep link arriving while the app was already running was dropped in exactly
// the same silence - the identical bug, one function further down. Hence one function,
// called from both places, so that a shape learned on a television is learned once.
//
// The nested form is still preferred where it exists, so nothing changes on the sets this
// already worked on; the flat form is read only when there is no "parameters" key. SAM's
// own fields are dropped from it by name rather than passed on: an app reading launch
// parameters is owed what the launch carried, not the launcher's bookkeeping. Anything
// @-prefixed goes too - that is SAM's namespace for them, and it is one it has added to
// over the years.
//
// `fromLunaReply` because the two sources carry DIFFERENT bookkeeping, and the difference
// is not cosmetic. A launch arrives as argv and carries SAM's five names; a relaunch
// arrives as a luna subscription reply, which adds `subscribed` from the bus and `message`
// or `event` - the two lifecycle interface versions' names for what happened, which
// registerWithLifeCycle reads itself. Stripping the reply's three from a LAUNCH as well
// would be tidier by one argument and would quietly drop `-p message=...`, which an app is
// perfectly entitled to send. Silently dropping a parameter somebody meant is the entire
// thing this function exists to stop doing, so it is not worth a shorter signature.
//
// Returns an empty object when the payload carried nothing that survives that. Every
// caller reads that as "this launch said nothing", which is not the same as "this launch
// said to forget what the last one said" - see setLaunchArguments and the relaunch
// handler, which both leave the previous parameters alone rather than clearing them.
static folly::dynamic launchParametersFrom(const folly::dynamic &payload, bool fromLunaReply) {
    if (!payload.isObject()) {
        return folly::dynamic::object();
    }
    static const char *const kSamOwnKeys[] = {"nid", "launchHidden", "interfaceMethod",
                                              "appId", "returnValue"};
    static const char *const kReplyOwnKeys[] = {"message", "event", "subscribed"};

    // THE FILTER RUNS ON BOTH SHAPES, and the nested one needs it every bit as much as the
    // flat one - which was learned the hard way, on a uh6100. The nested branch used to
    // return `*parameters` whole, on the reasonable-sounding grounds that a payload which
    // went to the trouble of wrapping the app's parameters would have kept its own fields
    // outside the wrapper. webOS 3.4.0's relaunch reply does not:
    //
    //   {"message":"relaunch","returnValue":true,
    //    "parameters":{"@system_native_app":true,"contentId":"77","launchHidden":false,
    //                  "nid":"org.webosbrew.rn.example"}}
    //
    // The bookkeeping is INSIDE the wrapper, beside the deep link. Returning that whole
    // handed an app `nid` and `launchHidden` as though it had asked for them - and did
    // something worse than untidy: a relaunch carrying no parameters at all still came back
    // non-empty, so it passed the "did this say anything?" test at both call sites and
    // overwrote the parameters the app was actually launched with. Being brought to the
    // foreground erased the deep link that started the app.
    const folly::dynamic *source = &payload;
    if (const auto *parameters = payload.get_ptr("parameters");
        parameters != nullptr && parameters->isObject()) {
        source = parameters;
    }

    folly::dynamic filtered = folly::dynamic::object;
    for (const auto &entry : source->items()) {
        if (!entry.first.isString()) {
            continue;
        }
        const std::string key = entry.first.getString();
        if (!key.empty() && key.front() == '@') {
            continue;
        }
        bool reserved = false;
        for (const char *own : kSamOwnKeys) {
            reserved = reserved || key == own;
        }
        if (fromLunaReply) {
            for (const char *own : kReplyOwnKeys) {
                reserved = reserved || key == own;
            }
        }
        if (!reserved) {
            filtered[key] = entry.second;
        }
    }
    return filtered;
}

void ReactHost::setLaunchArguments(const std::string &json) {
    if (json.empty()) {
        return;
    }
    try {
        // The launch parameters, which is where a deep link arrives - and which reach
        // JavaScript three ways from here: as the root component's props (startSurface),
        // as the __webosLaunchParameters global (publishLaunchParameters), and, for the
        // three development-only keys, as the answer to where the bundle comes from
        // (platform/DevServer.cpp).
        folly::dynamic parameters =
                launchParametersFrom(folly::parseJson(json), /* fromLunaReply */ false);
        if (!parameters.empty()) {
            launchParameters_ = std::move(parameters);
            publishLaunchParameters();
        }
    } catch (const std::exception &failure) {
        LOG(WARNING) << "[lifecycle] launch arguments not understood: " << failure.what();
    }
}

void ReactHost::publishLaunchParameters() {
    // __webosLaunchParameters, kept current.
    //
    // installBindings sets it once, before the bundle is evaluated, which is where it has
    // to be for an app that reads it while its modules load. This is the other end: a
    // television keeps an app alive for days and relaunches it repeatedly, so the global
    // has to be able to change after the bundle has run, and the runtime executor is the
    // only way to touch a jsi::Runtime from a luna reply's callback.
    //
    // Ordering, for the launch case: this is scheduled onto the same queue that carries
    // installBindings' work and the bundle's evaluation, and that queue is first-in
    // first-out. app/main.cpp calls setLaunchArguments after constructing the host and
    // before loading the bundle, so the sequence is bindings, then this, then the bundle -
    // and an app reading the global at module scope reads the real parameters, not the
    // empty object the bindings installed.
    if (!runtimeExecutor_) {
        return;
    }
    runtimeExecutor_([parameters = launchParameters_](jsi::Runtime &runtime) {
        runtime.global().setProperty(runtime, "__webosLaunchParameters",
                                     jsi::valueFromDynamic(runtime, parameters));
    });
}

int ReactHost::lifeCycleInterfaceVersion() const {
    return lifeCycleVersion_;
}

void ReactHost::registerWithLifeCycle() {
    // Ask webOS what this app declared, rather than assuming. SAM does name the method in
    // the launch arguments, but only when SAM is what started the app - and an app run any
    // other way would then register with the wrong interface and hear nothing for the rest
    // of its life. The app's own manifest is the authority, and asking for it is one call.
    //
    // This follows SDL-webOS, which solved the same problem first.
    const std::string appInfo = LunaService::callSync(
            "luna://com.webos.applicationManager/getAppInfo", R"({"id":")" + appId_ + R"("})");
    lifeCycleVersion_ = 1;
    try {
        if (!appInfo.empty()) {
            const auto reply = folly::parseJson(appInfo);
            if (const auto *info = reply.get_ptr("appInfo")) {
                if (const auto *version = info->get_ptr("nativeLifeCycleInterfaceVersion");
                    version != nullptr && version->isInt()) {
                    lifeCycleVersion_ = static_cast<int>(version->getInt());
                }
            }
        }
    } catch (const std::exception &failure) {
        LOG(WARNING) << "[lifecycle] getAppInfo not understood: " << failure.what();
    }

    // Absent means 1. An app that says nothing gets the old behaviour, which is the one
    // thing that must not change under it.
    subscribeToLifeCycle(lifeCycleVersion_ == 2);
}

// One registration attempt, and the reason it can be a second one.
//
// WHAT getAppInfo CAN AND CANNOT TELL US. The version above comes from the app's own
// appinfo.json, handed back by getAppInfo - which means the question "which interface does
// this app declare?" is answered authoritatively and the question anybody actually has,
// "which interface does this FIRMWARE implement?", is not answered at all. The two were
// treated as one, and on webOS 3.4.0 they are not: cmake/WebOSPackage.cmake declares
// version 2 by default, getAppInfo repeats 2 back, and that SAM has no `registerApp` at
// all. Measured on a uh6100:
//
//   user.err  sam LS_NO_METH {"METHOD":"registerApp"} Couldn't find method: registerApp
//   user.info sam SAM APP_LAUNCH {"status":"running","action":"close_and_launch"}
//
// SAM then treats the app as unregistered and does close-and-launch, so relaunch, pause
// and close were ALL dead on that generation and every deep link killed and re-execed the
// app under the viewer. In perfect silence, which is the part that let it survive: the
// rejection reply carries no `event` or `message` field, so the callback below used to
// return without a word and the app looked successfully registered forever.
//
// SDL-webOS, which this dispatch was ported from, never meets this: it writes no
// nativeLifeCycleInterfaceVersion into its appinfo at all, so it always resolves to 1 and
// always calls registerNativeApp. Declaring nothing is a real answer, and not the one for
// this port - version 2 is worth having where it exists, because version 1 has no pause
// and the app is killed instead. So the manifest goes on declaring what the app SUPPORTS
// and the bus is asked what the firmware PROVIDES, which is a question only the reply can
// answer.
void ReactHost::subscribeToLifeCycle(bool version2) {
    const std::string uri = version2
                            ? "luna://com.webos.applicationManager/registerApp"
                            : "luna://com.webos.applicationManager/registerNativeApp";
    lifeCycleVersion_ = version2 ? 2 : 1;
    LOG(INFO) << "[lifecycle] interface version " << lifeCycleVersion_
              << ", registering with " << (version2 ? "registerApp" : "registerNativeApp");

    LunaService::subscribe(
            uri, R"({"id":")" + appId_ + R"("})", messageQueueThread_.get(),
            [this, version2](const std::string &json) {
                try {
                    const auto reply = folly::parseJson(json);

                    // A rejected subscription, said out loud at last.
                    //
                    // The one recovery worth having is version 2 to version 1: a firmware
                    // that lacks registerApp has registerNativeApp, and that is the whole
                    // of the webOS 3 case. The reverse is not attempted - a set that
                    // refuses registerNativeApp is not one this port knows anything about,
                    // and retrying in a circle would be worse than stopping.
                    if (const auto *ok = reply.get_ptr("returnValue");
                        ok != nullptr && ok->isBool() && !ok->getBool()) {
                        const auto *text = reply.get_ptr("errorText");
                        LOG(WARNING)
                                << "[lifecycle] "
                                << (version2 ? "registerApp" : "registerNativeApp")
                                << " was refused: "
                                << (text != nullptr && text->isString() ? text->getString()
                                                                        : json);
                        if (version2) {
                            // The refused subscription is left in place rather than
                            // cancelled. LunaService::cancel exists now - NetInfo needed
                            // it - but there is nothing here for it to take off the bus:
                            // the hub rejected this call, so what is left behind is a
                            // local callback that can never be invoked again, and its
                            // owner is the message queue thread, which outlives the
                            // process anyway.
                            LOG(WARNING) << "[lifecycle] falling back to "
                                            "registerNativeApp; this firmware has no "
                                            "version 2 interface";
                            subscribeToLifeCycle(false);
                        } else {
                            LOG(ERROR) << "[lifecycle] no lifecycle events will arrive: "
                                          "relaunch, pause and close are all unavailable";
                        }
                        return;
                    }
                    // The two interfaces do not even name the field the same way: version 1
                    // reports `message`, version 2 reports `event`. Reading only one of
                    // them is a platform that silently ignores half the world's apps.
                    const auto *field = reply.get_ptr(version2 ? "event" : "message");
                    if (field == nullptr || !field->isString()) {
                        return;
                    }
                    const std::string name = field->getString();
                    LOG(INFO) << "[lifecycle] " << name;

                    if (name == "relaunch") {
                        // Under either version the app must raise its own window; under
                        // version 1 it was restarted, under version 2 merely paused.
                        if (onRelaunch_) {
                            onRelaunch_();
                        }
                        setApplicationActive(true);
                        // The same two shapes a launch has, normalised the same way -
                        // see launchParametersFrom, which this used to be half of. Reading
                        // only reply["parameters"] meant that on the firmware that sends
                        // the flat form, a deep link arriving at a running app was dropped
                        // exactly as a launch parameter used to be: no error, no log line,
                        // an app that simply never learned it had been asked for anything.
                        //
                        // Emitted whether or not anything came with it, because
                        // `webosRelaunch` is also how an app learns it was brought forward
                        // at all; a listener that only wants a deep link sees an empty
                        // object and does nothing. What an empty relaunch does NOT do is
                        // overwrite the parameters the app was launched with - "nothing was
                        // said" is not "forget what was said", which is the rule
                        // setLaunchArguments follows too.
                        folly::dynamic parameters = launchParametersFrom(reply, /* fromLunaReply */ true);
                        if (!parameters.empty()) {
                            launchParameters_ = parameters;
                            publishLaunchParameters();
                        }
                        emitDeviceEvent("webosRelaunch", std::move(parameters));
                    } else if (name == "pause") {
                        // Version 2 only. Version 1 has no pause: the app is killed.
                        setApplicationActive(false);
                    } else if (name == "close") {
                        // NEVER SEEN ON webOS 3.4.0, and kept for the firmware that does
                        // implement it. That SAM sends no lifecycle payload to a version 1
                        // app at all - confirmed twice over, in webOS OSE's
                        // NativeAppLifeCycleInterfaceVer1::CloseAsPolicy, which sends SIGTERM
                        // and arms the kill timer with no SendEvent anywhere in it, and in a
                        // 3.4.3 starfish binary whose .rodata holds no "message", "relaunch"
                        // or "close" event literal to build one from. Shutdown there arrives
                        // as SIGTERM and is handled in tick().
                        //
                        // Version 2 is where this branch lives, and its budget is NOT the
                        // same second. OSE's NativeAppLifeCycleInterfaceVer2::CloseAsPolicy
                        // sends {"event":"close","reason":...} and then arms 1000 ms when
                        // item->IsMemoryReclaim() and 10000 ms otherwise, with no SIGTERM at
                        // any point. So an ordinary version 2 close allows ten times what is
                        // spent here.
                        //
                        // The smaller budget is used anyway, deliberately: which of the two
                        // applies depends on a `reason` string this port has never seen, and
                        // being killed mid-write is worse than exiting with time to spare.
                        // Untested either way - no set this port runs on implements
                        // registerApp - so it stays conservative until one can be measured.
                        beginShutdown("lifecycle close");
                    }
                } catch (const std::exception &failure) {
                    LOG(WARNING) << "[lifecycle] reply not understood: " << failure.what();
                }
            });
}

void ReactHost::watchApplicationState() {
    // webOS reports this and Qt does not: pressing Home hands the surface to another app
    // without the compositor telling the window it stopped being active, so an app that
    // trusted QWindow::activeChanged would keep playing video nobody can see.
    LunaService::subscribe(
            "luna://com.webos.applicationManager/getForegroundAppInfo",
            R"({"subscribe":true})", messageQueueThread_.get(), [this](const std::string &json) {
                try {
                    const auto reply = folly::parseJson(json);
                    const auto *appId = reply.get_ptr("appId");
                    setApplicationActive(appId != nullptr && appId->isString() &&
                                         appId->getString() == appId_);
                } catch (const std::exception &failure) {
                    LOG(WARNING) << "[luna] foreground reply not understood: "
                                 << failure.what();
                }
            });
}

namespace {

// The panel, and everyone who asked to be told when it moves.
//
// One keyboard in a process, so one of these, and it deliberately does not hang off
// ReactHost: the views that read it are mounted by the same host but are created and
// destroyed on their own schedule, and a file-scope answer means neither end has to hold a
// pointer to the other. It costs nothing when nobody registers, which is every app that
// sets neither ScrollView prop.
struct KeyboardPanel {
    QRectF rect;
    std::vector<std::pair<QPointer<QObject>, std::function<void()>>> observers;
};

KeyboardPanel &keyboardPanel() {
    static KeyboardPanel panel;
    return panel;
}

// Publishes a new rectangle and tells everything still alive to look at it again.
void setKeyboardPanelRect(const QRectF &rect) {
    KeyboardPanel &panel = keyboardPanel();
    if (rect == panel.rect) {
        return;
    }
    panel.rect = rect;

    // The dead are dropped on the way through, and the survivors are copied before any of
    // them is called. An observer here does what WebOSScrollView does - it scrolls, which
    // emits onScroll, which is JavaScript - and an app that answers that by unmounting a
    // list would otherwise be destroying entries in the vector this loop is walking.
    auto &observers = panel.observers;
    observers.erase(std::remove_if(observers.begin(), observers.end(),
                                   [](const std::pair<QPointer<QObject>,
                                                      std::function<void()>> &entry) {
                                       return entry.first.isNull();
                                   }),
                    observers.end());
    const auto alive = observers;
    for (const auto &entry : alive) {
        // Checked again: an earlier observer may have caused this one to be unmounted.
        if (!entry.first.isNull()) {
            entry.second();
        }
    }
}

}  // namespace

QRectF keyboardPanelRect() {
    return keyboardPanel().rect;
}

void observeKeyboardPanel(QObject *owner, std::function<void()> onChange) {
    if (owner == nullptr || !onChange) {
        return;
    }
    keyboardPanel().observers.emplace_back(QPointer<QObject>(owner), std::move(onChange));
}

// RN_WEBOS_KEYBOARD_PANEL, which raises a keyboard that does not exist.
//
// The same instrument as RN_WEBOS_MEMORY_LEVEL and for the same reason: the thing being
// tested happens on a television and nowhere else, so without this the only way to see
// whether a <ScrollView automaticallyAdjustKeyboardInsets> insets correctly is to install
// on a set and look. A desktop host has an input context that never raises a panel, so
// every number in the chain stays zero and a bug in it cannot fail a build.
//
// `RN_WEBOS_KEYBOARD_PANEL=324` puts a panel 324 points tall - the height measured on
// uh6100 - across the bottom of the surface two seconds in, and takes it away six seconds
// after that. `324@1500,4000` names those two moments instead. It is fed through
// applyKeyboardGeometry with an origin of 0,0, which is what LG sends, so the correction
// that turns that into a real top edge is exercised rather than bypassed.
//
// Does nothing at all when the variable is unset: no timer, no allocation, and an ordinary
// run - including every run in CI - behaves as though this function were not here.
void ReactHost::watchSyntheticKeyboard() {
    const char *const requested = std::getenv("RN_WEBOS_KEYBOARD_PANEL");
    if (requested == nullptr || *requested == '\0') {
        return;
    }
    const std::string spec = requested;
    const size_t at = spec.find('@');
    const double panelHeight = std::atof(spec.substr(0, at).c_str());
    int showMs = 2000;
    int hideMs = 8000;
    if (at != std::string::npos) {
        const std::string when = spec.substr(at + 1);
        const size_t comma = when.find(',');
        showMs = std::atoi(when.substr(0, comma).c_str());
        hideMs = comma == std::string::npos ? showMs + 6000
                                            : std::atoi(when.substr(comma + 1).c_str());
    }
    if (panelHeight <= 0) {
        LOG(WARNING) << "[keyboard] RN_WEBOS_KEYBOARD_PANEL=" << spec << " has no height";
        return;
    }
    LOG(INFO) << "[keyboard] SYNTHETIC panel " << panelHeight << " tall at " << showMs
              << " ms, gone at " << hideMs << " ms";

    // An origin of 0,0 and a full-width rectangle, because that is what a television sends:
    // `1920x324 at 0,0` for a panel drawn across the bottom of the screen.
    const QRectF panel(0, 0, screenSize_.width(), panelHeight);
    auto schedule = [this](int delayMs, const QRectF &rect, bool visible) {
        auto *timer = new QTimer(messageQueueThread_.get());
        timer->setSingleShot(true);
        timer->setInterval(delayMs);
        QObject::connect(timer, &QTimer::timeout, messageQueueThread_.get(),
                         [this, rect, visible]() { applyKeyboardGeometry(rect, visible); });
        timer->start();
    };
    schedule(showMs, panel, true);
    // The empty rectangle LG publishes as its notice of a dismissal, so the hide path gets
    // the same input from here as it gets from a set.
    schedule(hideMs, QRectF(), false);
}

// One reported state of LG's on-screen keyboard, whatever reported it.
//
// `rect` is the raw rectangle - the one with the origin nobody filled in - and `visible` is
// what the input context says about itself. Everything that has to be decided about a
// keyboard transition is decided here, once: whether it is a transition at all, where the
// panel's top edge really is, what the app is told, and what the renderer is told.
void ReactHost::applyKeyboardGeometry(const QRectF &rect, bool visible) {
    // Visible WITH a panel to show for it. Neither half is sufficient alone: LG
    // publishes an empty rectangle as its notice of a dismissal, and a rectangle can
    // change while isVisible() stays true.
    const bool shown = visible && !rect.isEmpty();

    // The same change guard setApplicationActive uses, for the same reason: both of the
    // signals watchKeyboard connects fire for one transition, and keyboardRectangleChanged
    // fires repeatedly with a rectangle that has not moved. The rectangle only enters
    // the comparison while the keyboard is shown - a hide always reports the same
    // synthesized frame, so the flag alone settles those, and it is what keeps the
    // empty rectangle LG publishes at startup from being announced as a dismissal of a
    // keyboard that was never up.
    if (shown == keyboardShown_ && (!shown || rect == keyboardRect_)) {
        return;
    }
    keyboardShown_ = shown;
    keyboardRect_ = rect;

    // React Native's ANDROID event shape, which is the one this platform can be honest
    // about. startCoordinates and isEventFromThisApp belong to IOSKeyboardEvent
    // (Keyboard.js:43-52) and are deliberately absent rather than invented: there is no
    // "before" rectangle here to put in one, and an app that branched on their presence
    // would be told this platform is something it is not.
    //
    // duration: 0 is load-bearing and not a placeholder. KeyboardAvoidingView guards
    // its LayoutAnimation.configureNext with `if (enabled && duration && easing)`
    // (KeyboardAvoidingView.js:170-171), so a falsy duration is what makes it move the
    // view straight to its new inset. This port implements no LayoutAnimation at all,
    // so any non-zero value would be asking for an animation nothing here performs -
    // and the visible result would be the form sitting still for that many milliseconds
    // and then jumping, which is worse than not animating.
    //
    // No coordinate conversion, on purpose. keyboardRectangle() is in WINDOW
    // coordinates, and a television is 1:1 - one device-independent pixel is one
    // physical pixel, at 1920x1080, which is kScale in platform/CoreModules.cpp and the
    // same scale DeviceInfo reports to JavaScript - so window coordinates ARE the dp
    // screen coordinates React Native means by screenX and screenY. screenSize_ rather
    // than a literal 1080 because that is where the surface's real size already lives,
    // and a set that is not 1080p would otherwise be wrong here and nowhere else.
    folly::dynamic endCoordinates = folly::dynamic::object();
    // The same panel the app is about to be told about, for the views that have to move
    // out from under it themselves. NULL rather than a zero-height rectangle at the
    // bottom of the screen when the keyboard has gone: JavaScript needs an origin there
    // (see the branch below), but every C++ reader is asking "what is covered", and an
    // empty rectangle is the answer to that without a special case.
    QRectF panel;
    if (shown) {
        // LG REPORTS THE SIZE AND NOT THE POSITION. Measured on uh6100 (webOS 3.4.0):
        // the panel comes through as `1920x324 at 0,0` while it is plainly drawn across
        // the BOTTOM of a 1080-tall screen - 1080 - 324 = 756, which is exactly where
        // its top edge is in a screenshot. The origin is not the panel's; it is a zero
        // nobody filled in.
        //
        // Passing that through is not a cosmetic inaccuracy, it is the whole feature
        // backwards. KeyboardAvoidingView insets by `frame.y + frame.height -
        // keyboardFrame.screenY`, so screenY = 0 says the keyboard's top edge is the top
        // of the screen - a panel covering everything - and the first thing this port
        // did with a working keyboard event was throw the form off the top of the
        // display. The screenshot of that is what sent me looking here.
        //
        // So the top edge is computed from the bottom of the screen when the origin is
        // absent, and only then: a firmware that does fill it in keeps its own answer.
        // The size is trustworthy on both counts - it is what the panel measures.
        const bool originAbsent = rect.y() <= 0;
        const double top = originAbsent
                                   ? static_cast<double>(screenSize_.height()) - rect.height()
                                   : rect.y();
        // Built once, as a rectangle, and then said twice: once to JavaScript as
        // endCoordinates and once to the renderer through keyboardPanelRect(). The
        // correction above is the whole reason this is not two pieces of arithmetic in
        // two files - see the note on keyboardPanelRect() in ReactHost.h.
        panel = QRectF(rect.x(), std::max(0.0, top), rect.width(), rect.height());
        endCoordinates["screenX"] = panel.x();
        endCoordinates["screenY"] = panel.y();
        endCoordinates["width"] = panel.width();
        endCoordinates["height"] = panel.height();
    } else {
        // THE ORIGIN OF A DISMISSED KEYBOARD IS THE BOTTOM OF THE SCREEN, NOT ZERO.
        // LG publishes QRectF(0,0 0x0), and passing that through verbatim would be a
        // lie with a visible consequence rather than a harmless one:
        // KeyboardAvoidingView computes the inset it applies as `frame.y + frame.height
        // - keyboardFrame.screenY` (KeyboardAvoidingView.js:98-110), so a screenY of 0
        // reads as a keyboard whose top edge is the top of the screen - a panel
        // covering everything - and the form is pushed off the top of the display at
        // the moment the keyboard goes AWAY. A zero width and height are right: there
        // is no panel. Only the origin has to be told where a panel of no height sits.
        endCoordinates["screenX"] = 0.0;
        endCoordinates["screenY"] = static_cast<double>(screenSize_.height());
        endCoordinates["width"] = 0.0;
        endCoordinates["height"] = 0.0;
    }

    // Through glog like every other diagnostic here, NOT fprintf: stderr goes nowhere
    // under SAM, so a bare fprintf is a line that exists only when somebody is already
    // watching by hand - which is never the case when this is the thing being debugged.
    LOG(INFO) << "[keyboard] " << (shown ? "shown" : "hidden") << " "
              << endCoordinates["width"].asDouble() << "x"
              << endCoordinates["height"].asDouble() << " at "
              << endCoordinates["screenX"].asDouble() << ","
              << endCoordinates["screenY"].asDouble();

    // BEFORE the event, not after. Both run on this thread and both run before the next
    // frame either way, but the order decides what an app sees if it measures anything
    // from its own keyboardDidShow handler: with the native insets already applied, a
    // ScrollView it asks about has the geometry the viewer is about to see rather than
    // the one from before the panel appeared.
    setKeyboardPanelRect(panel);

    emitDeviceEvent(shown ? "keyboardDidShow" : "keyboardDidHide",
                    folly::dynamic::object("duration", 0)("easing", "keyboard")(
                            "endCoordinates", std::move(endCoordinates)));
}

void ReactHost::watchKeyboard() {
    // WHAT THE VIEWER CANNOT SEE WHILE THEY ARE TYPING INTO IT.
    //
    // LG's on-screen keyboard is a panel the system draws across the bottom of the screen,
    // over this app's window and without asking it anything. A field low on a form is
    // therefore hidden underneath the keyboard the moment it is focused, and the viewer is
    // typing into something they cannot see. <KeyboardAvoidingView> is React Native's
    // answer to exactly that, and it is inert unless keyboardDidShow and keyboardDidHide
    // arrive - which on this platform they never did (#28).
    //
    // NOTHING NATIVE HAD TO BE WRITTEN TO PRODUCE THEM. The geometry has been on the wire
    // the whole time: LG's platform input context calls
    // QPlatformInputContext::emitKeyboardRectChanged(), which is stock Qt rather than LG
    // code and is exported on all fourteen firmware dumps, and its whole job is to raise
    // QInputMethod::keyboardRectangleChanged(). The `emitKeyboardRectChanged QRectF(0,0
    // 0x0)` line in a device log is that panel announcing its own dismissal. The signal
    // fires today, on a set with none of this code on it. Nothing was connected to it.
    //
    // AND NOTHING HAD TO BE WRITTEN ON THE JAVASCRIPT SIDE EITHER, which is why there is no
    // js/Keyboard.webos.js beside the other shims and no TurboModule behind this. Keyboard
    // builds its emitter as `new NativeEventEmitter(Platform.OS !== 'ios' ? null :
    // NativeKeyboardObserver)` (Libraries/Components/Keyboard/Keyboard.js:107-112), and
    // NativeEventEmitter's constructor puts its non-null invariant behind `Platform.OS ===
    // 'ios'` (NativeEventEmitter.js:56-57) before addListener falls straight through to
    // RCTDeviceEventEmitter (:86-97). A plain device event emitted from here arrives at
    // Keyboard.addListener verbatim, under the name it was emitted with.
    //
    // TAKING THE ADDRESS OF THESE SIGNALS WAS CHECKED AGAINST THE DUMPS, NOT ASSUMED.
    // A pointer-to-member function in a connect() is a DATA relocation, resolved at load
    // rather than lazily bound at the call - so a signal missing from some set's Qt would
    // not fail at this line, it would stop the app starting at all, on that set, with
    // nothing in the log tying it to a keyboard. platform/QtOldSymbols.cpp records that
    // precise failure happening once, on _ZTI9QRunnable, and is the reason it is worth
    // saying out loud where the next person will read it. So: QGuiApplication::inputMethod,
    // QInputMethod::keyboardRectangleChanged and QInputMethod::visibleChanged are present
    // on ALL fourteen dumps, including both of the Qt 5.0.0 webOS 1 sets, together with
    // keyboardRectangle(), isVisible() and isAnimating(). QInputMethod::inputItemRectangle()
    // is NOT - it is absent on exactly those two - which is why nothing here uses it, and
    // why nothing here should start to.
    // The desktop's stand-in for a panel nobody outside a television has. Before the input
    // method is even looked at, because it is the case where there is nothing behind it.
    watchSyntheticKeyboard();

    QInputMethod *method = QGuiApplication::inputMethod();
    if (!method) {
        return;
    }

    // ONE handler, and it takes the geometry as arguments rather than reading the input
    // method itself. That is what lets RN_WEBOS_KEYBOARD_PANEL below drive the SAME code on
    // a desktop, where there is no input context and no panel at all: a synthetic rectangle
    // goes through the origin correction, the change guard, the native insets and the
    // device event exactly as LG's would, so what is exercised there is this and not a
    // parallel implementation of it.
    auto onGeometry = [this, method]() {
        applyKeyboardGeometry(method->keyboardRectangle(), method->isVisible());
    };


    // BOTH signals, one handler. visibleChanged is the transition LG's context reports when
    // it shows or hides the panel; keyboardRectangleChanged is the one that carries the
    // geometry, and it is the only one that says anything when the panel changes size
    // without disappearing. Either can arrive first, and on a given set one of them may not
    // arrive at all - the handler above reduces whatever does arrive to one state and drops
    // it when that state is already the one JavaScript holds, so subscribing to both costs
    // nothing and covers both firmwares.
    //
    // messageQueueThread_.get() as a context object is NOT optional decoration here.
    // ReactHost is not a QObject, so the three-argument connect() is the only form that
    // gives this connection a lifetime - it dies with the host rather than outliving it and
    // calling into a destroyed `this` - and it is the same context the frame timer, the
    // Luna subscriptions and the synthetic memory timer in this file already use.
    //
    // This paragraph used to say the connections were implicitly QUEUED, on the grounds
    // that QInputMethod belongs to the GUI thread and the context to a JavaScript thread.
    // There is no JavaScript thread. QtEventLoop.h is explicit about it - "JavaScript runs
    // on the Qt main thread, so mounting needs no marshalling at all", and
    // QtMessageQueueThread::runOnQueueSync is a bare call for the same reason - so this
    // context has the same affinity as the input method and both connections are DIRECT.
    // The handler above therefore runs INSIDE the signal, before the frame that raised the
    // panel is drawn. Worth correcting rather than leaving: the false version reads as a
    // guarantee that nothing here can touch a mounted view, and keyboardPanelRect() above
    // is precisely a mounted view reading this state on this thread.
    QObject::connect(method, &QInputMethod::keyboardRectangleChanged,
                     messageQueueThread_.get(), onGeometry);
    QObject::connect(method, &QInputMethod::visibleChanged, messageQueueThread_.get(),
                     onGeometry);

    // NO keyboardWillShow AND NO keyboardWillHide, deliberately, and they are not aliases
    // of the pair above. keyboardRectangleChanged fires when the rectangle has ALREADY
    // changed; there is no earlier moment on this platform to attach a "will" to. Emitting
    // the Will pair from here would mean telling an app the keyboard is about to move at
    // the instant it has finished moving, and an app animating on the strength of that
    // would animate exactly one keyboard-transition late - visibly worse than being told
    // nothing, because being told nothing is a case apps already handle.
    //
    // Nothing is lost for the case this was written for: KeyboardAvoidingView subscribes to
    // keyboardWillHide/keyboardWillShow only under `Platform.OS === 'ios'` and to
    // keyboardDidHide/keyboardDidShow on every other platform
    // (KeyboardAvoidingView.js:198-214), and this port is not iOS.
}

namespace {

// How long the startup probe below is allowed to block. Two bus round trips at most, and
// on the only firmware this port has run on both are answered by the hub in single-digit
// milliseconds - a service that is not registered is an immediate error, not a wait. The
// timeout is here for the case that is not on record: a manager that is registered and
// wedged. Half a second, against the 2000 ms getAppInfo already spends in the same
// constructor, is the bound on how much slower this can make a launch.
constexpr int kMemoryProbeTimeoutMs = 500;

// The documented API. webOS OSE only; see probeMemoryStatus.
const char *const kMemoryStatusUri = "luna://com.webos.service.memorymanager/getMemoryStatus";
// Starfish's, found by introspecting the bus rather than by reading a document.
const char *const kCurrentMemStateUri = "luna://com.webos.memorymanager/getCurrentMemState";

// One integer out of a luna reply, or `fallback`. Written out rather than reached for with
// folly's conversions because the two implementations disagree about type as well as name:
// OSE reports pss as a STRING while everything else is a number, and a helper that throws
// on the wrong one would turn a field nobody reads into a failed probe.
long numberOr(const folly::dynamic &object, const char *key, long fallback) {
    const auto *value = object.get_ptr(key);
    if (value == nullptr) {
        return fallback;
    }
    if (value->isInt()) {
        return static_cast<long>(value->getInt());
    }
    if (value->isDouble()) {
        return static_cast<long>(value->getDouble());
    }
    return fallback;
}

// TEST HOOKS, and the reason they exist: the whole of the getMemoryStatus branch below is
// code that no machine available to this project can run. The OSE service is absent from
// webOS 1, 2 and 3, LunaService.host.cpp answers nothing on a desktop, and a set cannot be
// pushed into real memory pressure safely. Untestable code that only runs on a television
// somebody else owns is how bccd5a5 came to ship a subscription nobody had seen deliver.
//
//   RN_WEBOS_MEMORY_STATUS='{"returnValue":true,"system":{...},"threshold":{...}}'
//       stands in for the reply to getMemoryStatus, so the parse, the seed, the unit check
//       and the ceiling arithmetic all run.
//   RN_WEBOS_MEMORY_LEVEL='low@2000'
//       feeds one level through onMemoryLevel after that many milliseconds, so the
//       transition and the collection it triggers run.
//
// ENVIRONMENT ONLY, deliberately, and for the reason RN_WEBOS_GC_MEMINFO gives: there is no
// launch parameter for either, so nothing on a television can be told a made-up memory
// state by whoever can type an `ares-launch -p`. Both say so in the log when they are used,
// so a run configured this way cannot be mistaken for a measurement.
const char *syntheticMemoryStatus() {
    const char *const requested = std::getenv("RN_WEBOS_MEMORY_STATUS");
    return requested != nullptr && *requested != '\0' ? requested : nullptr;
}

}  // namespace

// WHAT THIS MACHINE HAS, AND WHETHER IT IS ALREADY SHORT, ASKED BEFORE THE HEAP IS SIZED.
//
// #73 sized the ceiling from /proc/meminfo and left two things it could not do: /proc has
// no notion of the level at which THIS PLATFORM starts killing applications, and the
// pressure signal watchMemoryPressure subscribes to is edge-triggered, so a process that
// starts while the set is already short hears nothing until the next transition. Both are
// answered by asking a memory manager directly, and asking is what this does.
//
// WHY IT BLOCKS, which is the decision this function is. The ceiling is computed inside
// makeJSRuntime(), one line into this class's constructor, and a heap ceiling cannot be
// revised after Hermes has been handed it - GCConfig is consumed at construction. So the
// choice was between blocking for an answer and not having one, NOT between blocking and
// getting it later, and the third option - build the runtime, then rebuild it - is exactly
// the "restructuring startup around it" that would be worse than the number is worth.
// Blocking is also the house pattern rather than a new one: registerWithLifeCycle already
// spends up to 2000 ms in LunaService::callSync on getAppInfo a few lines further down, for
// the same reason, and this asks for half that at most. Measured on a uh6100, where neither
// service answers, the pair of calls costs single-digit milliseconds - the hub refuses an
// absent service immediately rather than letting the timeout run.
//
// WHAT IS TRIED, IN ORDER.
//
//   1. luna://com.webos.service.memorymanager/getMemoryStatus - webOS OSE's documented
//      service, ACG memorymanager.query. Subscribable, reports system.level,
//      system.available and system.total in megabytes, and threshold.low/critical in the
//      same unit. This is the one worth having and it is the one that is not there: on a
//      uh6100 (webOS 3.4.0) `ls-monitor -i com.webos.service.memorymanager` answers
//      "Service 'com.webos.service.memorymanager' is not registered at hub".
//
//   2. luna://com.webos.memorymanager/getCurrentMemState - starfish's. Found by
//      introspecting the bus name SAM registers, which lists seven methods under "/" and
//      the signal category "/com/webos/memory" beside them. It answers
//      {"usable":467,"prevLevel:":"normal","returnValue":true,"currentLevel":"normal"} -
//      the key really is spelled `prevLevel:`, with the colon inside the name, which is why
//      nothing here reads it. PRIVATE BUS ONLY: introspection lists it as
//      {"provides":["private","all"]}, and asked over the public bus it answers
//      `Unknown method "getCurrentMemState" for category "/"`.
//
//      `usable` is read for nothing. It is the platform's optimistic accounting - 467 MB in
//      the same second /proc reported MemFree 110 436 kB - and JSRuntimeFactory.cpp explains
//      at length why a heap must not be sized from it. What this call is for is
//      `currentLevel`, which is the thing no signal can give a process that arrives late.
//
//   3. Nothing. /proc/meminfo sizes the heap, exactly as it did, and the level is assumed
//      normal until the signal says otherwise - which is the behaviour bccd5a5 shipped.
//
// A REFUSAL IS MATCHED ON THE REPLY'S SHAPE, not on its text, and the shape is
// `returnValue:false`. That is deliberate: luna-service2 answers all three failures this
// can meet - service absent, method absent, and ACG denial - through the same path
// (_LSTransportMessageTypeErrorUnknownMethod, wrapped by callmap.c into
// {"returnValue":false,"errorCode":-1,"errorText":...}), so errorCode does not discriminate
// them and errorText is the only thing that differs. It is LOGGED rather than parsed, so a
// set that denies memorymanager.query to a third-party app says so in its own log and falls
// back, which is the same discipline subscribeToLifeCycle applies to registerApp.
void ReactHost::probeMemoryStatus() {
    const auto read = [](const std::string &json, const char *what) -> folly::dynamic {
        if (json.empty()) {
            // No reply at all: the bus is not there (the desktop host, or an app started
            // outside SAM), or the call timed out.
            VLOG(1) << "[heap] " << what << ": no reply";
            return nullptr;
        }
        try {
            auto reply = folly::parseJson(json);
            if (!reply.isObject()) {
                VLOG(1) << "[heap] " << what << ": reply was not an object";
                return nullptr;
            }
            const auto *ok = reply.get_ptr("returnValue");
            if (ok == nullptr || !ok->isBool() || !ok->getBool()) {
                const auto *text = reply.get_ptr("errorText");
                VLOG(1) << "[heap] " << what << " refused: "
                        << (text != nullptr && text->isString() ? text->getString() : json);
                return nullptr;
            }
            return reply;
        } catch (const std::exception &failure) {
            VLOG(1) << "[heap] " << what << ": reply not understood: " << failure.what();
            return nullptr;
        }
    };

    const char *const synthetic = syntheticMemoryStatus();
    if (synthetic != nullptr) {
        VLOG(1) << "[heap] SYNTHETIC getMemoryStatus from RN_WEBOS_MEMORY_STATUS";
    }
    const folly::dynamic documented =
            read(synthetic != nullptr
                         ? std::string(synthetic)
                         : LunaService::callSync(kMemoryStatusUri, "{}", kMemoryProbeTimeoutMs),
                 "getMemoryStatus");
    if (documented.isObject()) {
        const auto *system = documented.get_ptr("system");
        if (system != nullptr && system->isObject()) {
            memoryStatusApi_ = true;
            PlatformMemory reported;
            reported.availableMb = numberOr(*system, "available", -1);
            reported.totalMb = numberOr(*system, "total", -1);
            const auto *threshold = documented.get_ptr("threshold");
            if (threshold != nullptr && threshold->isObject()) {
                const auto *low = threshold->get_ptr("low");
                if (low != nullptr && low->isObject()) {
                    reported.lowEnterMb = numberOr(*low, "enter", -1);
                }
            }
            const auto *level = system->get_ptr("level");
            if (level != nullptr && level->isString()) {
                memoryPressureLevel_ = level->getString();
            }
            VLOG(1) << "[heap] getMemoryStatus: level=" << memoryPressureLevel_
                    << " availableMb=" << reported.availableMb
                    << " totalMb=" << reported.totalMb
                    << " lowEnterMb=" << reported.lowEnterMb;
            seedPlatformMemory(reported);
            return;
        }
        VLOG(1) << "[heap] getMemoryStatus answered without a system object";
    }

    // Starfish. The private bus, because that is the only one it is on. `currentLevel` is
    // starfish's spelling; OSE has a method of the same name under SUPPORT_LEGACY_API but
    // it is a literal alias for getMemoryStatus and answers in that shape, which is never
    // read here because on any set that has it the branch above already returned.
    const folly::dynamic starfish =
            read(LunaService::callSync(kCurrentMemStateUri, "{}", kMemoryProbeTimeoutMs,
                                       /* publicBus */ false),
                 "getCurrentMemState");
    if (starfish.isObject()) {
        const auto *level = starfish.get_ptr("currentLevel");
        if (level != nullptr && level->isString()) {
            memoryPressureLevel_ = level->getString();
        }
        // Logged and then dropped, so that the disagreement between the two accountings is
        // on the record of every run rather than in a commit message nobody will find.
        VLOG(1) << "[heap] getCurrentMemState: level=" << memoryPressureLevel_
                << " usableMb=" << numberOr(starfish, "usable", -1)
                << " (not used to size the heap; see JSRuntimeFactory.cpp)";
        return;
    }

    VLOG(1) << "[heap] no memory manager answered; sizing from /proc/meminfo and "
               "watching the threshold signal";
}

void ReactHost::onMemoryLevel(const std::string &level, const char *source) {
    if (level == memoryPressureLevel_) {
        return;
    }
    const std::string previous = memoryPressureLevel_;
    memoryPressureLevel_ = level;
    VLOG(1) << "[heap] pressure " << previous << " -> " << level << " (" << source << ")";

    // "low" and "critical" only. "medium" is the level at which webOS starts
    // thinking about it, and collecting on every medium would mean collecting
    // during ordinary use for a set that lives near its limit anyway - a frame cost
    // paid continuously against a memory saving of a few megabytes. At "low" the
    // manager is choosing which app to kill, the frames are worth less than the
    // memory, and this app is a candidate.
    //
    // "medium" and "reboot" are starfish's alone; OSE's three levels are a subset of
    // starfish's five, so one test serves both.
    if (level == "low" || level == "critical") {
        if (runtimeExecutor_) {
            runtimeExecutor_([](jsi::Runtime &runtime) { collectOnSignal(runtime, "pressure"); });
        }
    }
}

void ReactHost::watchMemoryPressure() {
    watchSyntheticMemoryLevel();

    // THE DOCUMENTED API FIRST, where probeMemoryStatus found one. getMemoryStatus takes
    // subscribe:true and then posts the whole status again on every level change
    // (LunaConnector.cpp's postMemoryStatus), so one subscription covers what the signal
    // covers and starts from a known state rather than from an assumption.
    if (memoryStatusApi_) {
        VLOG(1) << "[heap] watching pressure through getMemoryStatus";
        LunaService::subscribe(
                kMemoryStatusUri, R"({"subscribe":true})", messageQueueThread_.get(),
                [this](const std::string &json) {
                    try {
                        const auto reply = folly::parseJson(json);
                        const auto *ok = reply.get_ptr("returnValue");
                        if (ok != nullptr && ok->isBool() && !ok->getBool()) {
                            // The probe succeeded and the subscription did not, which on
                            // this bus means the two calls were judged differently - an ACG
                            // that permits a query and not a subscription, or a manager that
                            // went away between them. Said out loud, and then the signal is
                            // tried, because a set that publishes one and not the other is
                            // better served by the one it publishes.
                            const auto *text = reply.get_ptr("errorText");
                            VLOG(1) << "[heap] getMemoryStatus subscription refused: "
                                    << (text != nullptr && text->isString()
                                                ? text->getString()
                                                : json);
                            memoryStatusApi_ = false;
                            watchMemoryPressureSignal();
                            return;
                        }
                        const auto *system = reply.get_ptr("system");
                        if (system == nullptr || !system->isObject()) {
                            return;
                        }
                        const auto *level = system->get_ptr("level");
                        if (level != nullptr && level->isString()) {
                            onMemoryLevel(level->getString(), "getMemoryStatus");
                        }
                    } catch (const std::exception &failure) {
                        LOG(WARNING) << "[luna] memory status not understood: "
                                     << failure.what();
                    }
                });
        return;
    }

    watchMemoryPressureSignal();
}

void ReactHost::watchSyntheticMemoryLevel() {
    const char *const requested = std::getenv("RN_WEBOS_MEMORY_LEVEL");
    if (requested == nullptr || *requested == '\0') {
        // An ordinary run carries no timer, which is the same discipline
        // startHeapDiagnostics follows.
        return;
    }
    const std::string spec = requested;
    const size_t at = spec.find('@');
    const std::string level = spec.substr(0, at);
    const int delayMs = at == std::string::npos ? 2000 : std::atoi(spec.c_str() + at + 1);
    VLOG(1) << "[heap] SYNTHETIC level " << level << " in " << delayMs
            << " ms from RN_WEBOS_MEMORY_LEVEL";
    auto *timer = new QTimer(messageQueueThread_.get());
    timer->setSingleShot(true);
    timer->setInterval(delayMs);
    QObject::connect(timer, &QTimer::timeout, messageQueueThread_.get(),
                     [this, level]() { onMemoryLevel(level, "synthetic"); });
    timer->start();
}

void ReactHost::watchMemoryPressureSignal() {
    // WHAT THE TELEVISION KNOWS AND THE APP DOES NOT.
    //
    // The fallback since the OSE service was preferred above, and the only path any set
    // this port runs on has ever taken.
    //
    // #73 leaves one question a heap ceiling cannot answer: the ceiling is derived from
    // memory that was free AT STARTUP, and a television's free memory is not a constant.
    // The viewer opens the browser, a recording starts, a second app is left running - and
    // the figure this process sized itself against half an hour ago is fiction. webOS knows
    // when that happens, because a memory manager inside SAM is watching it in order to
    // decide what to kill (memorymanager-conf.json's GroupKillTimeout and CriticalTimeout
    // are the deadlines it kills against). Being told is strictly better than sampling
    // /proc on a timer, which costs something forever in order to notice something rare.
    //
    // WHAT IT PUBLISHES, read out of the firmware rather than out of documentation, because
    // there is none. `/usr/sbin/sam` registers the extra bus name com.webos.memorymanager -
    // there is no separate memorymanager binary on a TV; the OSE daemon of that name is a
    // different program - and emits an LS2 SIGNAL, not a subscribable method:
    //
    //     luna://com.webos.memorymanager/com/webos/memory/thresholdChanged
    //     {"previous":"normal","current":"low","foregroundAppId":"...","remainCount":3}
    //
    // The level strings come from a five-entry table in sam's .rodata: normal, medium, low,
    // critical, reboot. The same string pair appears in this firmware's own libcbe.so and
    // libWebAppMgr.so, which is what LG's browser drives Chromium's MemoryPressureListener
    // from; the public source of that client (webosose/chromium53,
    // base/memory/memory_pressure_monitor_webos.cc) treats "low" and "critical" as
    // CRITICAL and "medium" as MODERATE, which is where the thresholds below come from
    // rather than from a guess. Verified present in webOS 1 (3.4.3's Rockhopper 1.4.0),
    // webOS 2 and webOS 3 firmware; webOS 4 and later are UNVERIFIED, and the failure mode
    // there is that this subscription is never delivered, which costs nothing.
    //
    // THAT SPELLING IS NOW CORROBORATED TWICE OVER, which it was not when it was written -
    // it was one binary's strings, read twice. On a uh6100,
    // `ls-monitor -i com.webos.memorymanager` lists the CATEGORY "/com/webos/memory"
    // alongside the seven methods under "/", so the category is observed on the running
    // hub rather than inferred. And webosose/com.webos.service.memorymanager's
    // SUPPORT_LEGACY_API block emits exactly
    // luna://com.webos.memorymanager/com/webos/memory/thresholdChanged with previous,
    // current, remainCount and foregroundAppId (LunaConnector.cpp:300-353) - the same four
    // fields, from an independent implementation. OSE's MODERN signal is deliberately not
    // subscribed to here: it is levelChanged, on service com.webos.service.memorymanager
    // under category /com/webos/service/memorymanager, so neither the service nor the
    // category matches and it is not a spelling variant of this one. Where that service
    // exists, getMemoryStatus above carries level changes already.
    //
    // A signal is subscribed to through the bus itself rather than through the service:
    static const char *const kAddMatch = "luna://com.palm.bus/signal/addmatch";
    static const char *const kMatch =
            R"({"category":"/com/webos/memory","method":"thresholdChanged","subscribe":true})";

    // BOTH BUSES, and that is deliberate rather than sloppy. SAM sends this signal down
    // LSPalmServiceGetPrivateConnection. On webOS 3 there is one unified ls-hubd and the
    // public/private split is a compatibility group, so the public subscription receives
    // it; on webOS 1 and 2 the two hubs are separate daemons with separate signal maps and
    // only the private one carries it. Neither hub charges anything for a subscription that
    // never fires, and asking both is what makes this work on all three generations without
    // a firmware test that would itself have to be right. Where both DO deliver, the level
    // check below makes the second delivery a no-op - it is the same transition.
    //
    // Permission: the public hub's client-permissions.d/webos-signals.perm.json grants "*"
    // the group signals.all.subscribe, and the private hub of the older sets has no
    // subscribe check at all (AllowNullOutboundByDefault, and no
    // LSHubIsClientAllowedToSubscribeSignal in its ls-hubd). The memory manager's METHODS -
    // getCloseAppId, listKillCandidate and the rest - are in the private API group and are
    // not reachable by an app; the signal is the only surface, and it is the one worth
    // having.
    const auto onSignal = [this](const std::string &json) {
        try {
            const auto message = folly::parseJson(json);
            const auto *current = message.get_ptr("current");
            if (current == nullptr || !current->isString()) {
                // addmatch answers the subscription request itself with a bare
                // {"returnValue":true}; that is not a threshold crossing.
                return;
            }
            onMemoryLevel(current->getString(), "thresholdChanged");
        } catch (const std::exception &failure) {
            LOG(WARNING) << "[luna] memory signal not understood: " << failure.what();
        }
    };
    VLOG(1) << "[heap] watching pressure through the thresholdChanged signal";
    LunaService::subscribe(kAddMatch, kMatch, messageQueueThread_.get(), onSignal, true);
    LunaService::subscribe(kAddMatch, kMatch, messageQueueThread_.get(), onSignal, false);
}

void ReactHost::setApplicationActive(bool active) {
    if (AppState::isActive() == active) {
        return;
    }
    AppState::setActive(active);
    LOG(INFO) << "[appstate] " << (active ? "active" : "background");
    emitDeviceEvent("appStateDidChange",
                    folly::dynamic::object("app_state", active ? "active" : "background"));
    emitDeviceEvent("appStateFocusChange", folly::dynamic(active));

    // GOING TO THE BACKGROUND IS THE ONE MOMENT A COLLECTION IS FREE.
    //
    // #73 is not a leak - measured, at length: an animated layout retaining nothing still
    // takes a set from 56 MB to 104 MB in three minutes, because Hades is concurrent and
    // sizes the heap around an allocation rate rather than around what the television has
    // left. Every other answer to that costs something. Collecting more eagerly costs
    // frames; a smaller ceiling costs headroom. This costs nothing that anyone can see,
    // because at this instant the app is not drawing, the compositor has given the screen
    // to something else, and the viewer is looking at another app - which is also, and not
    // coincidentally, the moment webOS is most likely to want the memory back, since the
    // set only starts killing background apps when the foreground one needs room.
    //
    // AFTER the events above rather than before them: appStateDidChange is what an app
    // listens to in order to drop its own caches, and collecting before it has had the
    // chance to would collect a heap that is about to become collectable. The executor
    // queues this behind the JavaScript those listeners run, so the sweep sees what they
    // dropped.
    //
    // Unconditional - no diagnostic has to be asked for. The one line collectOnSignal
    // writes is an event rather than a series, it happens when the app is backgrounded and
    // at no other time, and without it there is no way to tell a collection that recovered
    // forty megabytes from one that recovered nothing.
    if (!active && !shuttingDown_ && runtimeExecutor_) {
        runtimeExecutor_([](jsi::Runtime &runtime) {
            collectOnSignal(runtime, "background");
        });
    }
}

bool ReactHost::openUrl(const std::string &url) {
    // A television opens a link by asking the application manager to launch the browser
    // with it. There is no xdg-open, and no way for an app to draw someone else's page.
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        return false;
    }
    // Fire and forget: Linking.openURL resolves when the request was made, not when the
    // browser finished starting, which is also what the other platforms promise.
    LunaService::callWithoutRuntime("luna://com.webos.applicationManager/launch",
                             "{\"id\":\"com.webos.app.browser\",\"params\":{\"target\":\"" +
                                     url + "\"}}");
    return true;
}

void ReactHost::attachKeyInput(QQuickWindow *window) {
    keyInput_ = std::make_unique<KeyInput>(window, [this](const std::string &key, bool pressed) {
        // Focus first, but the app hears the key EITHER WAY, which is Android TV's
        // behaviour and deliberately not tvOS's.
        //
        // ReactAndroidHWInputDeviceHelper.handleKeyEvent maps a keycode and calls
        // dispatchEvent unconditionally - it never consumes - so on Android TV the native
        // focus system moves the highlight AND JavaScript is told which key did it. tvOS is
        // the other way: its focus engine takes directional presses before
        // RCTTVRemoteHandler's recognisers see them, so an app is not told about the presses
        // that moved focus. This port used to follow tvOS.
        //
        // Android's is the more useful of the two and the one TV apps are written against.
        // It is what lets an app run its own focus engine - react-tv-space-navigation and
        // everything built on it - without the platform having to guess whether to stay out
        // of the way: an app that wants the arrows always gets them, and one that does not
        // simply ignores them.
        // Both halves reach the focus manager now, because a press has a duration: OK going
        // down opens a touch on the focused view and OK coming up closes it, which is what
        // lets <Pressable> tell a tap from a hold (#19). handleKey answers false for every
        // other release, so nothing else changes about what is consumed.
        //
        // Read the focused tag BEFORE handleKey, because handleKey is what moves the
        // highlight. Sampling it afterwards names the view the arrow arrived at rather than
        // the one it left, and the two are never the same view for exactly the presses an
        // app most wants to hear about. Android samples the same instant this does:
        // ReactRootView.dispatchKeyEvent hands the key to ReactAndroidHWInputDeviceHelper
        // while the old view still holds focus, and the focus search that moves it runs
        // afterwards, on the key the hierarchy did not consume. So lastFocusedViewId there
        // is the source of the move, and this has to be as well - a handler registered on a
        // row is asking "was this key aimed at me", and the row the viewer was sitting on
        // when they pressed down is the only answer to that question.
        const int focusedTag = static_cast<int>(mountingManager_->focusManager().focusedTag());
        const bool consumedByFocus = mountingManager_->focusManager().handleKey(key, pressed);

        // RCTDeviceEventEmitter is React Native's own general-purpose channel from native
        // to JavaScript, and callFunctionOnModule is how a platform reaches it without
        // inventing a TurboModule for one event.
        //
        // `target` is the focused view's tag, as Android sends its lastFocusedViewId, so an
        // app can tell which control the key was aimed at. 0 when nothing holds focus.
        emitDeviceEvent("webosKey",
                        folly::dynamic::object("key", key)("pressed", pressed)(
                                "target", focusedTag)("consumed", consumedByFocus));

        if (consumedByFocus) {
            return true;
        }

        // Back is also React Native's own event, under the name every app already listens
        // for. BackHandler is written against `hardwareBackPress`, react-navigation is
        // written against BackHandler, and an app that wants Back to pop a screen should
        // not have to know it is running on webOS to say so.
        //
        // Consumed, so the shell does not background the app behind React's back. The
        // press is answered either way: a subscription pops a screen, or BackHandler runs
        // out of them and calls invokeDefaultBackPressHandler, which closes the app.
        if (key == "Back") {
            if (pressed) {
                emitDeviceEvent("hardwareBackPress", folly::dynamic::object());
            }
            return true;
        }
        return false;
    });
}

bool ReactHost::loadBundle(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    std::ostringstream contents;
    contents << file.rdbuf();

    *bundlePath_ = "file://" + path;
    const double readAt = millisecondsSinceStart();
    const size_t sizeKb = contents.str().size() / 1024;
    LOG(INFO) << "[startup] bundle " << sizeKb << " KB read by " << std::fixed
              << std::setprecision(0) << readAt << " ms";

    instance_->loadScript(std::make_unique<JSBigStdString>(contents.str()), path);
    // loadScript queues the evaluation rather than performing it, so timing the call
    // measures the queueing. This task runs on the same executor and therefore after the
    // bundle has been evaluated, which is the number worth having.
    runtimeExecutor_([sizeKb](jsi::Runtime & /*runtime*/) {
        LOG(INFO) << "[startup] " << sizeKb << " KB evaluated by " << std::fixed
                  << std::setprecision(0) << millisecondsSinceStart() << " ms";
    });
    return true;
}

bool ReactHost::loadBundleFromServer(const std::string &url) {
    std::string error;
    std::string source = fetchBundle(url, error);
    if (source.empty()) {
        LOG(WARNING) << "[dev] " << url << ": " << error;
        return false;
    }

    // The URL, not a path: getDevServer() matches scriptURL against ^https?:// and that one
    // test is what turns on Fast Refresh, the reload command and assets over the network.
    *bundlePath_ = url;
    LOG(INFO) << "[dev] loaded " << source.size() << " bytes from " << url;
    std::string host;
    int port = 8081;
    splitBundleUrl(url, host, port);
    devServerHost_ = host;
    devServerPort_ = port;

    instance_->loadScript(std::make_unique<JSBigStdString>(std::move(source)), url);
    return true;
}

void ReactHost::startSurface(const std::string &moduleName, double width, double height) {
    // React Native asks for this through a free function with nowhere to pass context, so
    // it has to be told before anything can lay a modal out. See
    // platform/ModalHostViewScreenSize.cpp.
    webos::setModalHostViewScreenSize(
            Size{static_cast<Float>(width), static_cast<Float>(height)});

    // Starting a surface is what calls AppRegistry.runApplication on the JavaScript side,
    // with a shadow tree behind it for the commit to land in. Calling runApplication
    // directly instead renders into a root the C++ side never registered, and no mutation
    // ever arrives.
    surfaceHandler_ = std::make_unique<SurfaceHandler>(moduleName, 1);
    // The deep link, as props. Android hands an Intent's extras to the root component as
    // getLaunchOptions and Apple hands it initialProperties; these are the same thing
    // under a third name, so an app that already reads its root props reads a webOS launch
    // without being taught anything. Empty when the launch carried nothing, which is what
    // this always was.
    //
    // Before start(), and that is not incidental: until the surface is registered and
    // started these props are simply the ones runApplication will be called with, while
    // afterwards SurfaceHandler::setProps has to go through UIManager::setSurfaceProps and
    // re-run the application. A launch is always on the right side of that line -
    // app/main.cpp reads argv[1] and calls setLaunchArguments while the window is still
    // being built, long before anything starts a surface.
    //
    // Parameters that arrive later are deliberately NOT pushed in here. Initial props are
    // initial on every other platform too, and re-running the application under a viewer
    // who pressed a button on their remote is not what "the app was relaunched" should
    // mean; an app that wants the second deep link listens for it - see
    // js/LaunchParameters.webos.js.
    surfaceHandler_->setProps(launchParameters_);

    auto layoutConstraints = LayoutConstraints{};
    layoutConstraints.minimumSize = layoutConstraints.maximumSize = {
            static_cast<Float>(width), static_cast<Float>(height)};
    // LayoutConstraints defaults this to Undefined and SurfaceHandler::start() asserts it
    // is not - so this was a contract violation that only a build with assertions on could
    // see, and the television's is Release. The host target caught it on its first run.
    // Left-to-right because nothing here reads a locale yet; when something does, this is
    // where it belongs.
    layoutConstraints.layoutDirection = LayoutDirection::LeftToRight;
    surfaceHandler_->constraintLayout(layoutConstraints, LayoutContext{});

    scheduler_->registerSurface(*surfaceHandler_);
    surfaceHandler_->start();
    surfaceRunning_ = true;
}

void ReactHost::enableFastRefresh() {
    if (devServerHost_.empty() || !fastRefreshRequested(launchParameters_)) {
        return;
    }

    // Fast Refresh does not start itself. Nothing in React Native's JavaScript calls
    // HMRClient.setup - it is registered as a callable module, and every platform is
    // expected to call it after loading a bundle from a server, which Android and Apple do
    // from their dev support classes. Without it the bundle loads, the app runs, and edits
    // do nothing: no error, no connection, no clue.
    //
    // KNOWN BROKEN, which is why it is off unless asked for. Calling setup connects - the
    // log line below is reached - and then the app renders nothing at all: no error, no JS
    // exception, an alive process and a blank screen. Moving the call after the surface
    // starts, which is where it belongs, did not change that.
    //
    // The likeliest suspect is this platform's own WebSocket, which HMR is the first
    // demanding user of: the client sends before the socket is open and expects the frames
    // to queue, and platform/WebSocketModule.cpp drops anything written before the
    // handshake completes. Loading a bundle from Metro works without this, which is most
    // of the benefit; refreshing it still costs a relaunch.
    instance_->callFunctionOnModule("HMRClient", "setup",
                                    folly::dynamic::array("webos", "index.bundle",
                                                          devServerHost_, devServerPort_, true,
                                                          "http"));
    LOG(INFO) << "[dev] Fast Refresh enabled against " << devServerHost_ << ":"
              << devServerPort_;
}

void ReactHost::stopSurface() {
    if (!surfaceRunning_) {
        return;
    }
    surfaceHandler_->stop();
    scheduler_->unregisterSurface(*surfaceHandler_);
    surfaceRunning_ = false;
}

size_t ReactHost::mountedViewCount() const {
    return mountingManager_->viewCount();
}

}  // namespace facebook::react::webos
