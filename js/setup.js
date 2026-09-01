/**
 * Platform setup, imported before anything else in an app's entry point.
 *
 * React Native exports NativeComponentRegistry.setRuntimeConfigProvider for platforms to
 * call, and calls it from nowhere itself - Android and iOS get it from their own JS
 * layers. Without it, `getRuntimeConfig == null` means "static view configs are
 * disabled", so every host component is resolved by native reflection through
 * UIManager.getViewManagerConfig, which a bridgeless platform does not answer. The first
 * <View> then dies with "Cannot read property 'bubblingEventTypes' of undefined".
 *
 * `native: false` says: trust the view config the component provides, do not go asking
 * the native side for one. `verify: false` skips the development-time comparison between
 * the two.
 */
import * as React from 'react';
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import {AppRegistry} from 'react-native';

import {AlertHost} from './Alert.webos';

NativeComponentRegistry.setRuntimeConfigProvider(() => ({
    native: false,
    verify: false,
}));

/**
 * Alert needs somewhere to draw.
 *
 * Alert.alert is imperative and can be called from anywhere, so its dialog cannot live in
 * an app's tree - and React Native's own Alert is native on the two platforms it supports,
 * with nothing at all behind it anywhere else. AppRegistry's wrapper is the hook React
 * Native provides for exactly this: it wraps every root, so an app gets the dialog without
 * writing a line, and an app that never raises one renders a single null.
 *
 * See js/Alert.webos.js for why this is React rather than the television's own dialog.
 */
AppRegistry.setWrapperComponentProvider(() => function WebOSRoot({children}) {
    return (
        <React.Fragment>
            {children}
            <AlertHost />
        </React.Fragment>
    );
});

/**
 * Say which component was asked for, and which ones exist.
 *
 * The platform starts one surface, named by `rnComponent` in appinfo.json - written by
 * scripts/package-webos.js from `--component`, read by app/main.cpp:357 - and React
 * Native's own answer when that name was never registered is an invariant that blames
 * Metro's working directory:
 *
 *   "MyOwnApp" has not been registered. This can happen if:
 *   * Metro (the local dev server) is run from the wrong folder ...
 *
 * which is true on Android and iOS and has nothing to do with anything here: the bundle
 * loaded, the entry ran, it registered a name and the packager was told a different one.
 * This platform knows both halves of that mismatch at the moment it fails, so it says
 * them. Issue #56, where the missing `--component` option made this the first thing a
 * consumer saw.
 *
 * Wrapping the global rather than AppRegistry itself: `AppRegistry` is an ES module
 * namespace object, whose properties are read-only getters, while `RN$AppRegistry` is a
 * plain global assignment (Libraries/ReactNative/AppRegistry.js) and is the object the
 * C++ side actually calls - ReactCommon/react/renderer/uimanager/AppRegistryBinding.cpp
 * looks it up by that name and invokes runApplication on it.
 */
if (global.RN$AppRegistry != null) {
    const registry = global.RN$AppRegistry;
    global.RN$AppRegistry = {
        ...registry,
        runApplication(appKey, ...rest) {
            // LogBox registers itself and is started by React Native, not by us; leaving
            // it to the original keeps this out of a path it knows nothing about.
            if (appKey !== 'LogBox' && !AppRegistry.getAppKeys().includes(appKey)) {
                const registered = AppRegistry.getAppKeys()
                    .filter(key => key !== 'LogBox')
                    .map(key => `"${key}"`);
                throw new Error(
                    `"${appKey}" has not been registered.\n` +
                        `This runtime starts the component named by "rnComponent" in ` +
                        `appinfo.json, which package-webos writes from --component ` +
                        `(default "WebOSExample").\n` +
                        (registered.length
                            ? `Registered in this bundle: ${registered.join(', ')}.\n` +
                              `Either repackage with --component ${registered[0].replace(/"/g, '')}, ` +
                              `or register "${appKey}".`
                            : `Nothing is registered: the entry file never reached ` +
                              `AppRegistry.registerComponent - check for an error thrown ` +
                              `above this one.`),
                );
            }
            return registry.runApplication(appKey, ...rest);
        },
    };
}
