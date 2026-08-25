// Ask React Native to render the app, the way a platform's C++ runtime does after the
// bundle has been evaluated: AppRegistry.runApplication with a Fabric surface.
print('[js] --- running the app ---');
const appRegistry = globalThis.__callableModules.AppRegistry;
if (!appRegistry) {
    print('[js] AppRegistry never registered');
} else {
    try {
        appRegistry().runApplication('WebOSExample', {
            rootTag: 1,
            initialProps: {},
            fabric: true,
        });
        print('[js] runApplication returned');
    } catch (error) {
        print('[js] runApplication threw: ' + error.message);
    }
}

// Drain the microtask queue, which is where React 19 does its rendering work.
let drained = 0;
while (globalThis.__microtasks.length > 0 && drained < 100) {
    const task = globalThis.__microtasks.shift();
    drained++;
    try {
        task();
    } catch (error) {
        print('[js] microtask threw: ' + error.message);
        break;
    }
}
print('[js] drained ' + drained + ' microtasks');
