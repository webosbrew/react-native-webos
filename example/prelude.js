// A hand-written stand-in for what the C++ runtime installs, used to find out - one error
// at a time - what React Native's JavaScript actually demands at startup.
//
// The real versions of these come from ReactInstance (RN$Bridgeless, the TurboModule
// proxy, the callable-module registry) and UIManagerBinding (nativeFabricUIManager).
// ReactInstance does exactly this on a real platform: React Native's JavaScript reads
// `global.X` throughout, and Hermes has no `global` of its own - only `globalThis`.
globalThis.global = globalThis;

globalThis.RN$Bridgeless = true;
globalThis.RN$useAlwaysAvailableJSErrorHandling = false;

// Returning null means "no such module", and React Native then falls back to the legacy
// bridge and dies on __fbBatchedBridgeConfig. So every module exists, and every method on
// it is a no-op that says what was asked for - which is how the list below was found.
// React 19 renders inside a microtask, so a stub that merely logs the call means nothing
// ever renders. These are queued and drained by the epilogue.
globalThis.__microtasks = [];

const seen = {};
globalThis.__turboModuleProxy = function (name) {
    if (!seen[name]) {
        seen[name] = new Proxy({}, {
            get(target, property) {
                if (property === 'getConstants') {
                    return function () { return {}; };
                }
                if (name === 'ExceptionsManager' && property === 'reportException') {
                    return function (data) {
                        print('[js] EXCEPTION: ' + (data && data.message));
                        const frames = (data && data.stack) || [];
                        for (let i = 0; i < Math.min(frames.length, 8); i++) {
                            print('        at ' + frames[i].methodName + ' (' +
                                  frames[i].file + ':' + frames[i].lineNumber + ')');
                        }
                    };
                }
                if (name === 'NativeMicrotasksCxx' && property === 'queueMicrotask') {
                    return function (callback) { globalThis.__microtasks.push(callback); };
                }
                if (typeof property !== 'string' || property === 'then') {
                    return undefined;
                }
                return function () {
                    print('[js] ' + name + '.' + String(property) + '()');
                    return undefined;
                };
            },
        });
        print('[js] TurboModule requested: ' + name);
    }
    return seen[name];
};

globalThis.__callableModules = {};
globalThis.RN$registerCallableModule = function (name, factory) {
    print('[js] callable module registered: ' + name);
    globalThis.__callableModules[name] = factory;
};

// The Fabric binding. The real one is UIManagerBinding.cpp, which installs exactly this
// global; this stand-in logs the calls React makes so the contract can be read off.
let nextNode = 0;
function fabricNode(tag, viewName, props) {
    return {tag: tag, viewName: viewName, props: props, children: []};
}
globalThis.nativeFabricUIManager = {
    createNode(tag, viewName, rootTag, props, instanceHandle) {
        nextNode++;
        print('[fabric] createNode tag=' + tag + ' ' + viewName + ' ' +
              JSON.stringify(props).slice(0, 90));
        return fabricNode(tag, viewName, props);
    },
    cloneNode(node) { print('[fabric] cloneNode ' + node.tag); return fabricNode(node.tag, node.viewName, node.props); },
    cloneNodeWithNewChildren(node) { print('[fabric] cloneNodeWithNewChildren ' + node.tag); return fabricNode(node.tag, node.viewName, node.props); },
    cloneNodeWithNewProps(node, props) { print('[fabric] cloneNodeWithNewProps ' + node.tag); return fabricNode(node.tag, node.viewName, props); },
    cloneNodeWithNewChildrenAndProps(node, props) { print('[fabric] cloneNodeWithNewChildrenAndProps ' + node.tag); return fabricNode(node.tag, node.viewName, props); },
    createChildSet(rootTag) { print('[fabric] createChildSet root=' + rootTag); return []; },
    appendChild(parent, child) { print('[fabric] appendChild ' + child.tag + ' -> ' + parent.tag); parent.children.push(child); return parent; },
    appendChildToSet(set, child) { print('[fabric] appendChildToSet ' + child.tag); set.push(child); },
    completeRoot(rootTag, childSet) { print('[fabric] completeRoot root=' + rootTag + ' children=' + childSet.length); },
    registerEventHandler() { print('[fabric] registerEventHandler'); },
    measure() {}, measureInWindow() {}, measureLayout() {},
    setNativeProps() {}, dispatchCommand() {},
    getBoundingClientRect() { return [0, 0, 0, 0]; },
    findNodeAtPoint() {},
    unstable_DefaultEventPriority: 0,
    unstable_DiscreteEventPriority: 1,
    unstable_getCurrentEventPriority() { return 0; },
};

// The bare hermes CLI has print() but no console; RN's error reporting binds to it.
const consoleMethods = ['log', 'info', 'warn', 'error', 'debug', 'trace', 'group',
                        'groupEnd', 'groupCollapsed', 'table', 'dir', 'assert', 'time',
                        'timeEnd'];
globalThis.console = globalThis.console || {};
for (const method of consoleMethods) {
    if (typeof globalThis.console[method] !== 'function') {
        globalThis.console[method] = function () {
            print('[' + method + '] ' + Array.prototype.join.call(arguments, ' '));
        };
    }
}

// Installed by NativeComponentRegistryBinding.cpp on a real platform. Without it,
// unstable_hasComponent throws "Global function is not registered" and no host component
// can be resolved.
globalThis.__nativeComponentRegistry__hasComponent = function (name) {
    print('[js] hasComponent(' + name + ')');
    return true;
};

globalThis.setTimeout = globalThis.setTimeout || function (fn) { fn(); return 0; };
globalThis.clearTimeout = globalThis.clearTimeout || function () {};
globalThis.setImmediate = globalThis.setImmediate || function (fn) { fn(); return 0; };
globalThis.queueMicrotask = globalThis.queueMicrotask || function (fn) { fn(); };
