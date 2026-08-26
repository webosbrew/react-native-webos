#include "ReactHost.h"

#include "CoreModules.h"
#include "TextInputComponent.h"
#include "ExceptionsManager.h"
#include "JSRuntimeFactory.h"
#include "KeyInput.h"
#include "LunaService.h"
#include "Networking.h"
#include "WebSocketModule.h"
#include "MountingManager.h"
#include "QtEventLoop.h"

#include <QtCore/QCoreApplication>
#include "WebOSEventBeat.h"

#include <NativeComponentRegistryBinding.h>
#include <cxxreact/JSBigString.h>
#include <react/nativemodule/defaults/DefaultTurboModules.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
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

#include <cstdio>
#include <fstream>
#include <sstream>

namespace facebook::react::webos {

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
    void schedulerDidDispatchCommand(const ShadowView & /*shadowView*/, const std::string & /*name*/,
                                     const folly::dynamic & /*args*/) override {}
    void schedulerDidSendAccessibilityEvent(const ShadowView & /*shadowView*/,
                                            const std::string & /*eventType*/) override {}
    void schedulerDidSetIsJSResponder(const ShadowView & /*shadowView*/, bool /*isJSResponder*/,
                                      bool /*blockNativeResponder*/) override {}
    void schedulerShouldSynchronouslyUpdateViewOnUIThread(
            Tag /*tag*/, const folly::dynamic & /*props*/) override {}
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
    auto timerRegistry = std::make_unique<QtTimerRegistry>();
    timerRegistry_ = timerRegistry.get();
    timerManager_ = std::make_shared<TimerManager>(std::move(timerRegistry));

    instance_ = std::make_unique<ReactInstance>(
            makeJSRuntime(), messageQueueThread_, timerManager_,
            [](jsi::Runtime & /*runtime*/, const JsErrorHandler::ProcessedError &error) {
                fprintf(stderr, "[js] unhandled: %s\n", error.message.c_str());
            });
    timerManager_->setRuntimeExecutor(instance_->getBufferedRuntimeExecutor());

    // TimerManager owns the registry but not the firing: the registry only knows Qt timers
    // went off, and this is what turns that back into a JavaScript callback.
    timerRegistry_->setCallback([this](uint32_t timerID) { timerManager_->callTimer(timerID); });

    runtimeScheduler_ = instance_->getRuntimeScheduler();
    runtimeExecutor_ = instance_->getUnbufferedRuntimeExecutor();

    contextContainer_ = std::make_shared<const ContextContainer>();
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
    toolbox.componentRegistryFactory =
            [](const EventDispatcher::Weak &eventDispatcher,
               const std::shared_ptr<const ContextContainer> &contextContainer)
            -> SharedComponentDescriptorRegistry {
        // What this platform can mount. Images and the rest join this list as the
        // components behind them are implemented.
        //
        // Text is three descriptors, not one: <Text> becomes a Paragraph, nested <Text>
        // becomes Text, and the string inside becomes RawText. Registering only Paragraph
        // gets an empty paragraph, because its children have nowhere to go.
        auto providerRegistry = std::make_shared<ComponentDescriptorProviderRegistry>();
        providerRegistry->add(concreteComponentDescriptorProvider<RootComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ParagraphComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<TextComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<RawTextComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ImageComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ScrollViewComponentDescriptor>());
        providerRegistry->add(
                concreteComponentDescriptorProvider<WebOSTextInputComponentDescriptor>());
        return providerRegistry->createComponentDescriptorRegistry(
                {eventDispatcher, contextContainer, nullptr});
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

    // A platform has to drive React: expired scheduler tasks, then the microtask
    // checkpoint React 19 renders inside. Neither happens on its own, and one pass is not
    // enough - a render commits, the commit schedules an effect, the effect sets state.
    // Once per frame is the rate everything else here already runs at.
    auto *frameTimer = new QTimer(messageQueueThread_.get());
    frameTimer->setInterval(16);
    QObject::connect(frameTimer, &QTimer::timeout, messageQueueThread_.get(), [this]() { tick(); });
    frameTimer->start();

    installBindings();
    watchApplicationState();
    registerWithLifeCycle();
}

ReactHost::~ReactHost() {
    stopSurface();
}

void ReactHost::installBindings() {
    instance_->initializeRuntime({}, [this](jsi::Runtime &runtime) {
        UIManagerBinding::createAndInstallIfNeeded(runtime, scheduler_->getUIManager());

        // Every host component React resolves passes through here. Answering true for
        // everything is honest only while the component registry above is the whole story.
        bindHasComponentProvider(runtime, [](const std::string & /*name*/) { return true; });

        auto callInvoker =
                std::make_shared<RuntimeSchedulerCallInvoker>(instance_->getRuntimeScheduler());
        const QSize screenSize = screenSize_;
        auto bundlePath = bundlePath_;
        TurboModuleBinding::install(
                runtime,
                TurboModuleProviderFunctionTypeWithRuntime(
                        [this, callInvoker, screenSize, bundlePath](jsi::Runtime & /*runtime*/,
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
                                return std::make_shared<Appearance>(callInvoker);
                            }
                            if (name == LunaService::kModuleName) {
                                return std::make_shared<LunaService>(callInvoker);
                            }
                            if (name == Networking::kModuleName) {
                                return std::make_shared<Networking>(
                                        callInvoker,
                                        [this](const std::string &event, folly::dynamic payload) {
                                            emitDeviceEvent(event, std::move(payload));
                                        });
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
                            if (name == AppState::kModuleName) {
                                return std::make_shared<AppState>(callInvoker);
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
                            return DefaultTurboModules::getTurboModule(name, callInvoker);
                        }));
    });
}

void ReactHost::tick() {
    // Events first: anything the remote produced since the last frame is flushed into
    // JavaScript, so the state it sets is rendered by the work below rather than a frame
    // later.
    for (auto *beat : *eventBeats_) {
        beat->beat();
    }

    runtimeExecutor_([this](jsi::Runtime &runtime) {
        runtimeScheduler_->callExpiredTasks(runtime);
        runtime.drainMicrotasks();
    });
}

void ReactHost::emitDeviceEvent(const std::string &name, folly::dynamic payload) {
    // RCTDeviceEventEmitter is React Native's own channel from native to JavaScript, and
    // callFunctionOnModule is how a platform reaches it. The networking module's progress
    // events travel this way, which is also how they do on Android and Apple.
    instance_->callFunctionOnModule("RCTDeviceEventEmitter", "emit",
                                    folly::dynamic::array(name, std::move(payload)));
}

void ReactHost::setLaunchArguments(const std::string &json) {
    if (json.empty()) {
        return;
    }
    try {
        const auto arguments = folly::parseJson(json);
        if (const auto *method = arguments.get_ptr("interfaceMethod");
            method != nullptr && method->isString()) {
            lifeCycleMethod_ = method->getString();
        }
        if (const auto *parameters = arguments.get_ptr("parameters");
            parameters != nullptr && parameters->isObject()) {
            launchParameters_ = *parameters;
        }
    } catch (const std::exception &failure) {
        fprintf(stderr, "[lifecycle] launch arguments not understood: %s\n", failure.what());
    }
}

void ReactHost::registerWithLifeCycle() {
    // SAM's native lifecycle, version 2. Without this an app is *killed and restarted*
    // every time the viewer comes back to it: SAM's version 1 policy has no way to tell a
    // running native app to come forward, so it launches a fresh process. With it, SAM
    // sends events to the running app instead - which is the difference between returning
    // to an app in a few milliseconds and paying the whole startup cost again, React
    // Native's bundle evaluation included.
    //
    // The other half is `"nativeLifeCycleInterfaceVersion": 2` in appinfo.json; SAM refuses
    // the registration if the two disagree.
    // The method depends on the interface version, and SAM says which one it expects in
    // the launch arguments rather than leaving it to be guessed: version 2 is `registerApp`
    // and version 1 is `registerNativeApp`. Registering with the wrong one is refused with
    // "wrong_version_interface_on_register", after which the app is simply never told
    // anything and is killed and restarted on every return.
    LunaService::subscribe(
            "luna://com.webos.applicationManager/" + lifeCycleMethod_, R"({"subscribe":true})",
            messageQueueThread_.get(), [this](const std::string &json) {
                try {
                    const auto reply = folly::parseJson(json);
                    const auto *event = reply.get_ptr("event");
                    if (event == nullptr || !event->isString()) {
                        return;
                    }
                    const std::string name = event->getString();
                    // Kept: these four events are the whole of an app's life on webOS, and
                    // the log is the only place they are visible.
                    fprintf(stderr, "[lifecycle] %s\n", name.c_str());
                    if (name == "relaunch") {
                        // The viewer came back. Under this interface the app was paused
                        // rather than killed, so nothing raises the window but the app.
                        if (onRelaunch_) {
                            onRelaunch_();
                        }
                        // Parameters ride along, which is how a deep link reaches an app
                        // that was already running.
                        setApplicationActive(true);
                        if (const auto *parameters = reply.get_ptr("parameters")) {
                            emitDeviceEvent("webosRelaunch", *parameters);
                        }
                    } else if (name == "pause") {
                        setApplicationActive(false);
                    } else if (name == "close") {
                        // SAM is asking, not telling; an app that ignores this is killed
                        // shortly afterwards anyway.
                        emitDeviceEvent("webosClose", folly::dynamic::object());
                        QCoreApplication::quit();
                    }
                } catch (const std::exception &failure) {
                    fprintf(stderr, "[lifecycle] reply not understood: %s\n", failure.what());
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
                    fprintf(stderr, "[luna] foreground reply not understood: %s\n",
                            failure.what());
                }
            });
}

void ReactHost::setApplicationActive(bool active) {
    if (AppState::isActive() == active) {
        return;
    }
    AppState::setActive(active);
    fprintf(stderr, "[appstate] %s\n", active ? "active" : "background");
    emitDeviceEvent("appStateDidChange",
                    folly::dynamic::object("app_state", active ? "active" : "background"));
    emitDeviceEvent("appStateFocusChange", folly::dynamic(active));
}

bool ReactHost::openUrl(const std::string &url) {
    // A television opens a link by asking the application manager to launch the browser
    // with it. There is no xdg-open, and no way for an app to draw someone else's page.
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        return false;
    }
    auto luna = std::make_shared<LunaService>(nullptr);
    // Fire and forget: Linking.openURL resolves when the request was made, not when the
    // browser finished starting, which is also what the other platforms promise.
    luna->callWithoutRuntime("luna://com.webos.applicationManager/launch",
                             "{\"id\":\"com.webos.app.browser\",\"params\":{\"target\":\"" +
                                     url + "\"}}");
    return true;
}

void ReactHost::attachKeyInput(QQuickWindow *window) {
    keyInput_ = std::make_unique<KeyInput>(window, [this](const std::string &key, bool pressed) {
        // Focus first: a directional key that moves the highlight is handled here and the
        // app never hears about it, which is what makes an ordinary React Native app -
        // <Pressable> and onFocus, nothing webOS-specific - navigable by remote.
        if (pressed && mountingManager_->focusManager().handleKey(key)) {
            return;
        }

        // RCTDeviceEventEmitter is React Native's own general-purpose channel from native
        // to JavaScript, and callFunctionOnModule is how a platform reaches it without
        // inventing a TurboModule for one event.
        emitDeviceEvent("webosKey", folly::dynamic::object("key", key)("pressed", pressed));
    });
}

bool ReactHost::loadBundle(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    std::ostringstream contents;
    contents << file.rdbuf();

    *bundlePath_ = path;
    instance_->loadScript(std::make_unique<JSBigStdString>(contents.str()), path);
    return true;
}

void ReactHost::startSurface(const std::string &moduleName, double width, double height) {
    // Starting a surface is what calls AppRegistry.runApplication on the JavaScript side,
    // with a shadow tree behind it for the commit to land in. Calling runApplication
    // directly instead renders into a root the C++ side never registered, and no mutation
    // ever arrives.
    surfaceHandler_ = std::make_unique<SurfaceHandler>(moduleName, 1);
    surfaceHandler_->setProps(folly::dynamic::object());

    auto layoutConstraints = LayoutConstraints{};
    layoutConstraints.minimumSize = layoutConstraints.maximumSize = {
            static_cast<Float>(width), static_cast<Float>(height)};
    surfaceHandler_->constraintLayout(layoutConstraints, LayoutContext{});

    scheduler_->registerSurface(*surfaceHandler_);
    surfaceHandler_->start();
    surfaceRunning_ = true;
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
