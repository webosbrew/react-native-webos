// P6: the two halves joined - React Native's JavaScript driving React Native's C++
// renderer, on a webOS TV.
//
// P4 and P5 drove Fabric from C++ with no JavaScript. The prelude in example/ drove
// JavaScript with no C++. This is the runtime in between: a ReactInstance holding a
// Hermes runtime, with the real bindings installed, so that a <View> in JSX becomes a
// shadow node in C++ and a commit becomes a list of mutations a platform can mount.
//
// Everything the hand-written prelude used to fake now comes from ReactCommon:
//
//   global, RN$Bridgeless, RN$registerCallableModule   ReactInstance
//   __turboModuleProxy                                 TurboModuleBinding + DefaultTurboModules
//   nativeFabricUIManager                              UIManagerBinding
//   __nativeComponentRegistry__hasComponent            NativeComponentRegistryBinding
//   setTimeout and friends                             TimerManager
//
// Single-threaded on purpose: the message queue runs work inline, so the whole thing is
// one deterministic pass with no threads to schedule around. A real platform runs the JS
// thread separately and mounts on the UI thread.
#include <ReactCommon/TurboModuleBinding.h>
#include <cxxreact/JSBigString.h>
#include <cxxreact/MessageQueueThread.h>
#include <jsi/jsi.h>
#include <react/nativemodule/defaults/DefaultTurboModules.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/componentregistry/native/NativeComponentRegistryBinding.h>
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/mounting/MountingCoordinator.h>
#include <react/renderer/scheduler/Scheduler.h>
#include <react/renderer/scheduler/SchedulerDelegate.h>
#include <react/renderer/scheduler/SchedulerToolbox.h>
#include <react/renderer/runtimescheduler/RuntimeSchedulerCallInvoker.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/runtime/PlatformTimerRegistry.h>
#include <react/runtime/ReactInstance.h>
#include <react/runtime/TimerManager.h>
#include <hermes/hermes.h>
#include <react/runtime/JSRuntimeFactory.h>
#include <react/utils/ContextContainer.h>

#include <cstdio>
#include <fstream>
#include <memory>
#include <queue>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace facebook::react;
using namespace facebook;

namespace {

// Runs everything inline. A platform would post to its JS thread here.
class InlineMessageQueueThread : public MessageQueueThread {
public:
    void runOnQueue(std::function<void()> &&runnable) override { runnable(); }
    void runOnQueueSync(std::function<void()> &&runnable) override { runnable(); }
    void quitSynchronous() override {}
};

// setTimeout, in the smallest form that lets React make progress: every timer fires once,
// in order, when the probe drains them. A platform would use its own event loop - on
// webOS, a QTimer.
class QueuedTimerRegistry : public PlatformTimerRegistry {
public:
    void createTimer(uint32_t timerID, double /*delayMS*/) override { pending_.push(timerID); }
    void createRecurringTimer(uint32_t timerID, double /*delayMS*/) override {
        pending_.push(timerID);
    }
    void deleteTimer(uint32_t /*timerID*/) override {}

    bool drainOne(uint32_t &timerID) {
        if (pending_.empty()) {
            return false;
        }
        timerID = pending_.front();
        pending_.pop();
        return true;
    }

private:
    std::queue<uint32_t> pending_;
};

// React Native's own HermesInstance::createJSRuntime asks Hermes for a 3 GB max heap
// (`withMaxHeapSize(3072 << 20)`, which overflows int on the way there). That is
// harmless on 64-bit Android and fatal here: this is a 32-bit process on a TV with a few
// hundred megabytes free, and the runtime dies before it is built. JSRuntime is a
// two-method interface, so a platform supplies its own - which is what a platform is for.
class WebOSJSRuntime : public JSRuntime {
public:
    explicit WebOSJSRuntime(std::unique_ptr<facebook::hermes::HermesRuntime> runtime)
            : runtime_(std::move(runtime)) {}

    jsi::Runtime &getRuntime() noexcept override { return *runtime_; }

private:
    std::unique_ptr<facebook::hermes::HermesRuntime> runtime_;
};

std::unique_ptr<JSRuntime> makeWebOSJSRuntime() {
    auto gcConfig = ::hermes::vm::GCConfig::Builder()
                            .withMaxHeapSize(256 << 20)  // 256 MB, not 3 GB
                            .withName("webOS")
                            .build();
    auto runtimeConfig = ::hermes::vm::RuntimeConfig::Builder()
                                 .withGCConfig(gcConfig)
                                 // Bridgeless React Native requires the microtask queue;
                                 // React 19 renders inside a microtask.
                                 .withMicrotaskQueue(true)
                                 .build();
    return std::make_unique<WebOSJSRuntime>(facebook::hermes::makeHermesRuntime(runtimeConfig));
}

const char *mutationName(ShadowViewMutation::Type type) {
    switch (type) {
        case ShadowViewMutation::Create: return "Create";
        case ShadowViewMutation::Delete: return "Delete";
        case ShadowViewMutation::Insert: return "Insert";
        case ShadowViewMutation::Remove: return "Remove";
        case ShadowViewMutation::Update: return "Update";
    }
    return "?";
}

// Where a platform layer would begin: this is handed every transaction Fabric produces.
class LoggingSchedulerDelegate : public SchedulerDelegate {
public:
    void schedulerDidFinishTransaction(
            const std::shared_ptr<const MountingCoordinator> &mountingCoordinator) override {
        auto transaction = mountingCoordinator->pullTransaction();
        if (!transaction.has_value()) {
            return;
        }
        printf("[scheduler] transaction %d\n", transaction->getNumber());
        for (const auto &mutation : transaction->getMutations()) {
            const auto &view = (mutation.type == ShadowViewMutation::Delete ||
                                mutation.type == ShadowViewMutation::Remove)
                               ? mutation.oldChildShadowView
                               : mutation.newChildShadowView;
            const auto &frame = view.layoutMetrics.frame;
            printf("  %-6s %-8s tag %-4d  %g,%g %gx%g\n", mutationName(mutation.type),
                   view.componentName != nullptr ? view.componentName : "", view.tag,
                   frame.origin.x, frame.origin.y, frame.size.width, frame.size.height);
            mutations_++;
        }
    }

    void schedulerShouldRenderTransactions(
            const std::shared_ptr<const MountingCoordinator> &mountingCoordinator) override {
        schedulerDidFinishTransaction(mountingCoordinator);
    }

    void schedulerShouldMergeReactRevision(SurfaceId /*surfaceId*/) override {}
    void schedulerDidRequestPreliminaryViewAllocation(const ShadowNode & /*shadowNode*/) override {}
    void schedulerDidDispatchCommand(const ShadowView & /*shadowView*/,
                                     const std::string & /*commandName*/,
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

    int mutations() const { return mutations_; }

private:
    int mutations_ = 0;
};

std::string readFile(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream contents;
    contents << file.rdbuf();
    return contents.str();
}

}  // namespace

int main(int argc, char *argv[]) {
    // Unbuffered: when this crashes, the last line printed is the diagnosis.
    setvbuf(stdout, nullptr, _IONBF, 0);

    const std::string bundlePath = argc > 1 ? argv[1] : "bundle.webos.js";
    const std::string source = readFile(bundlePath);
    if (source.empty()) {
        printf("cannot read %s\n", bundlePath.c_str());
        return 1;
    }
    printf("[p6] bundle: %s (%zu bytes)\n", bundlePath.c_str(), source.size());

    auto messageQueueThread = std::make_shared<InlineMessageQueueThread>();
    auto timerRegistry = std::make_unique<QueuedTimerRegistry>();
    auto *timerRegistryPtr = timerRegistry.get();
    auto timerManager = std::make_shared<TimerManager>(std::move(timerRegistry));

    auto jsRuntime = makeWebOSJSRuntime();
    printf("[p6] hermes runtime created (256 MB heap)\n");

    auto instance = std::make_unique<ReactInstance>(
            std::move(jsRuntime), messageQueueThread, timerManager,
            [](jsi::Runtime & /*runtime*/, const JsErrorHandler::ProcessedError &error) {
                printf("[p6] JS ERROR: %s\n", error.message.c_str());
            });
    timerManager->setRuntimeExecutor(instance->getBufferedRuntimeExecutor());

    auto contextContainer = std::make_shared<const ContextContainer>();
    auto runtimeExecutor = instance->getUnbufferedRuntimeExecutor();

    // Only the components the example app uses. A finished platform registers the whole
    // set the codegen produced.
    ComponentRegistryFactory componentRegistryFactory =
            [](const EventDispatcher::Weak &eventDispatcher,
               const std::shared_ptr<const ContextContainer> &contextContainer)
            -> SharedComponentDescriptorRegistry {
        auto providerRegistry = std::make_shared<ComponentDescriptorProviderRegistry>();
        providerRegistry->add(concreteComponentDescriptorProvider<RootComponentDescriptor>());
        providerRegistry->add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
        return providerRegistry->createComponentDescriptorRegistry(
                {eventDispatcher, contextContainer, nullptr});
    };

    LoggingSchedulerDelegate schedulerDelegate;

    SchedulerToolbox toolbox{};
    toolbox.contextContainer = contextContainer;
    toolbox.componentRegistryFactory = componentRegistryFactory;
    toolbox.runtimeExecutor = runtimeExecutor;
    toolbox.bridgelessBindingsExecutor = std::nullopt;
    toolbox.eventBeatFactory = [](std::shared_ptr<EventBeat::OwnerBox> ownerBox)
            -> std::unique_ptr<EventBeat> { return nullptr; };

    auto scheduler = std::make_shared<Scheduler>(toolbox, nullptr, &schedulerDelegate);
    printf("[p6] scheduler created\n");

    instance->initializeRuntime({}, [&](jsi::Runtime &runtime) {
        printf("[p6] installing bindings\n");

        UIManagerBinding::createAndInstallIfNeeded(runtime, scheduler->getUIManager());

        bindHasComponentProvider(runtime, [](const std::string &name) {
            printf("[p6] hasComponent(%s)\n", name.c_str());
            return true;
        });

        // The provider is asked for a module by name; DefaultTurboModules answers for the
        // C++ ones that ship with ReactCommon - performance, feature flags, microtasks,
        // DOM. Anything else is a module this platform has not implemented yet.
        auto callInvoker =
                std::make_shared<RuntimeSchedulerCallInvoker>(instance->getRuntimeScheduler());
        TurboModuleBinding::install(
                runtime,
                TurboModuleProviderFunctionTypeWithRuntime(
                        [callInvoker](jsi::Runtime & /*runtime*/,
                                      const std::string &name) -> std::shared_ptr<TurboModule> {
                            auto module = DefaultTurboModules::getTurboModule(name, callInvoker);
                            printf("[p6] TurboModule %s: %s\n", name.c_str(),
                                   module != nullptr ? "provided" : "MISSING");
                            return module;
                        }));
    });

    instance->loadScript(
            std::make_unique<JSBigStdString>(source), bundlePath,
            [](jsi::Runtime &) { printf("[p6] evaluating bundle\n"); },
            [](jsi::Runtime &) { printf("[p6] bundle evaluated\n"); });

    printf("[p6] running the app\n");
    folly::dynamic parameters = folly::dynamic::object("rootTag", 1)(
            "initialProps", folly::dynamic::object())("fabric", true);
    instance->callFunctionOnModule("AppRegistry", "runApplication",
                                   folly::dynamic::array("WebOSExample", parameters));

    // React renders in a microtask and schedules work through timers; drain both.
    uint32_t timerID = 0;
    int fired = 0;
    while (timerRegistryPtr->drainOne(timerID) && fired < 100) {
        timerManager->callTimer(timerID);
        fired++;
    }
    printf("[p6] fired %d timers, saw %d mutations\n", fired, schedulerDelegate.mutations());

    return schedulerDelegate.mutations() > 0 ? 0 : 1;
}
