// P6: the two halves joined - React Native's JavaScript driving React Native's C++
// renderer, on a webOS TV.
//
// P4 and P5 drove Fabric from C++ with no JavaScript. The prelude in examples/apps/basic/ drove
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
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/mounting/MountingCoordinator.h>
#include <react/renderer/scheduler/Scheduler.h>
#include <react/renderer/scheduler/SchedulerDelegate.h>
#include <react/renderer/scheduler/SchedulerToolbox.h>
#include <react/renderer/scheduler/SurfaceHandler.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>

#include "ExceptionsManager.h"
#include <react/renderer/runtimescheduler/RuntimeSchedulerCallInvoker.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/runtime/PlatformTimerRegistry.h>
#include <react/runtime/ReactInstance.h>
#include <react/runtime/TimerManager.h>
#include <hermes/hermes.h>
#include <react/runtime/JSRuntimeFactory.h>
#include <react/utils/ContextContainer.h>

#include <execinfo.h>

#include <cstdio>
#include <cstring>
#include <exception>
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
        printf("[scheduler] transaction %d, %zu mutations\n", transaction->getNumber(),
               transaction->getMutations().size());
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

namespace {

// std::terminate runs before the stack unwinds, so the frames that threw are still there.
// Addresses, not names: everything interesting is inside a shared library, and
// /proc/self/maps plus addr2line turns them back into source lines.
void printBacktraceAndDie() {
    void *frames[32];
    const int count = backtrace(frames, 32);
    printf("\nterminate - backtrace:\n");
    for (int i = 0; i < count; ++i) {
        printf("  %p\n", frames[i]);
    }
    if (auto *maps = fopen("/proc/self/maps", "r")) {
        char line[512];
        while (fgets(line, sizeof(line), maps)) {
            if (strstr(line, "r-xp") != nullptr) {
                printf("%s", line);
            }
        }
        fclose(maps);
    }
    _exit(1);
}

}  // namespace

int main(int argc, char *argv[]) {
    // Unbuffered: when this crashes, the last line printed is the diagnosis.
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::set_terminate(printBacktraceAndDie);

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

    // The Scheduler reaches into the ContextContainer for the RuntimeScheduler rather than
    // taking it as an argument, and a platform is expected to have put it there. Without
    // it the lookup returns an empty optional; the assertion that would say so is compiled
    // out of a release build, and what reaches the TV is std::bad_optional_access from
    // inside the Scheduler constructor. Weak, because the ReactInstance owns it.
    contextContainer->insert(
            RuntimeSchedulerKey,
            std::weak_ptr<RuntimeScheduler>(instance->getRuntimeScheduler()));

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
    // Fabric batches events and flushes them on a beat - the moment the host platform is
    // about to draw a frame. A real webOS platform will beat from the compositor's frame
    // callback; the base class already knows how to route a beat through the
    // RuntimeScheduler, which is all a headless probe needs. It must not be null: the
    // Scheduler calls setBeatCallback on whatever comes back.
    toolbox.eventBeatFactory =
            [runtimeScheduler = instance->getRuntimeScheduler()](
                    std::shared_ptr<EventBeat::OwnerBox> ownerBox) -> std::unique_ptr<EventBeat> {
        return std::make_unique<EventBeat>(std::move(ownerBox), *runtimeScheduler);
    };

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
                            if (name == webos::ExceptionsManager::kModuleName) {
                                return std::make_shared<webos::ExceptionsManager>(callInvoker);
                            }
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

    // A surface is the root React renders into, and starting one is what actually calls
    // AppRegistry.runApplication on the JavaScript side - with a shadow tree behind it, so
    // the commit has somewhere to land. Calling runApplication directly instead, as an
    // earlier version of this probe did, runs the component and then discards it: React
    // renders into a root the C++ side never registered, and no mutation ever arrives.
    SurfaceHandler surfaceHandler{"WebOSExample", 1};
    surfaceHandler.setProps(folly::dynamic::object());
    auto layoutConstraints = LayoutConstraints{};
    layoutConstraints.minimumSize = layoutConstraints.maximumSize = {1920, 1080};
    surfaceHandler.constraintLayout(layoutConstraints, LayoutContext{});
    scheduler->registerSurface(surfaceHandler);

    printf("[p6] starting the surface\n");
    surfaceHandler.start();

    // A platform drives React from its run loop: expired scheduler tasks, then the
    // microtasks their continuations queue - React 19 renders inside one - then any
    // timers that came due. None of it happens on its own, and one pass is not enough,
    // because each pass schedules the next: a render commits, the commit schedules an
    // effect, the effect sets state. This is that run loop, iterated until it goes quiet.
    auto runtimeScheduler = instance->getRuntimeScheduler();
    int fired = 0;
    for (int pass = 0; pass < 10; ++pass) {
        runtimeExecutor([&](jsi::Runtime &runtime) {
            runtimeScheduler->callExpiredTasks(runtime);
            runtime.drainMicrotasks();
        });

        uint32_t timerID = 0;
        while (timerRegistryPtr->drainOne(timerID) && fired < 100) {
            timerManager->callTimer(timerID);
            fired++;
        }
    }
    // What actually reached the shadow tree, independent of whether any transaction was
    // pulled: the committed revision is the renderer's own record of the surface.
    scheduler->getUIManager()->getShadowTreeRegistry().visit(1, [](const ShadowTree &shadowTree) {
        auto revision = shadowTree.getCurrentRevision();
        printf("[p6] shadow tree revision %ld, root has %zu children\n",
               static_cast<long>(revision.number),
               revision.rootShadowNode->getChildren().size());
        std::function<void(const ShadowNode &, int)> describe = [&](const ShadowNode &node,
                                                                   int depth) {
            // Layout lives on LayoutableShadowNode, not on every node.
            const auto *layoutable = dynamic_cast<const LayoutableShadowNode *>(&node);
            const auto frame = layoutable != nullptr ? layoutable->getLayoutMetrics().frame
                                                     : Rect{};
            printf("[p6] %*s%s tag %d  %g,%g %gx%g\n", depth * 2, "",
                   node.getComponentName(), node.getTag(), frame.origin.x, frame.origin.y,
                   frame.size.width, frame.size.height);
            for (const auto &child : node.getChildren()) {
                describe(*child, depth + 1);
            }
        };
        describe(*revision.rootShadowNode, 1);
    });

    printf("[p6] fired %d timers, saw %d mutations\n", fired, schedulerDelegate.mutations());

    surfaceHandler.stop();
    scheduler->unregisterSurface(surfaceHandler);

    return schedulerDelegate.mutations() > 0 ? 0 : 1;
}
