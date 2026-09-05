/**
 * The parameters an app was launched - or relaunched - with.
 *
 * This is how a television app is deep linked. A launcher tile, a voice command, a
 * notification, another app: all of them reach SAM, and SAM starts or wakes the app with a
 * JSON object beside it.
 *
 *     ares-launch -d <tv> org.example.app -p contentId=12345
 *
 * React Native's usual answer for this is `Linking.getInitialURL()`, and it is not the
 * answer here: webOS carries an object of named parameters rather than a URL, so there is
 * no URL to return that would not have been invented on the way. The object is given back
 * as it arrived.
 *
 * Two ways to read it, because an app can be written either way:
 *
 *   - as props on the root component, which the platform sets from the launch parameters
 *     before the surface starts - the same thing Android's `getLaunchOptions` and Apple's
 *     `initialProperties` do, so `AppRegistry.registerComponent('App', () => App)` with an
 *     `App({contentId})` needs nothing from this module at all;
 *   - through `getLaunchParameters()` below, for the far more common app whose root
 *     component takes no props and whose navigation decision is made five files away.
 *
 * THE TYPES ARE THE LAUNCHER'S, not this platform's. Nothing is coerced on the way in, and
 * the two ways of launching an app do not agree about what a value is: `-p` encodes
 * everything as a string, so `ares-launch -p contentId=12345` arrives as `'12345'`, while a
 * launch made through luna with real JSON keeps what it was given -
 *
 *     ares-do -d <tv> luna 'luna://com.webos.applicationManager/launch' \
 *         '{"id":"org.example.app","params":{"contentId":12345,"ready":true}}'
 *
 * reaches here as `12345` and `true`. Measured on a webOS 3.4.0 set. A deep link that can
 * arrive both ways has to compare loosely or coerce; guessing on this side would be worse,
 * because an app that meant the string "007" would get 7.
 *
 * THREE NAMES ARE SPOKEN FOR. `devServer`, `bundleEntry` and `fastRefresh` belong to the
 * development loop - they decide where the bundle comes from, and platform/DevServer.h
 * reads them off the same object before the app sees it - so an app is better off not
 * using those three for its own purposes. Everything else in the object is the app's.
 *
 * The platform's half is platform/ReactHost.cpp: `launchParametersFrom` normalises the two
 * shapes SAM sends (nested under "parameters" on modern firmware, flat beside SAM's own
 * fields on webOS 3), `startSurface` passes them as props, and `publishLaunchParameters`
 * keeps the `__webosLaunchParameters` global this reads in step with them.
 */
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';

const RELAUNCH_EVENT = 'webosRelaunch';

/**
 * getLaunchParameters() — what this app was most recently asked for.
 *
 * An empty object when the launch carried nothing, never null: a caller reading
 * `getLaunchParameters().contentId` should not have to guard against the ordinary case of
 * a viewer opening the app from its own tile.
 *
 * "Most recently" rather than "at startup": a relaunch that carries parameters replaces
 * them, so a component reading this in response to the relaunch event below sees the new
 * ones. A relaunch that carries nothing leaves them alone - being brought forward is not
 * the same as being told to forget the link that started the app.
 */
export function getLaunchParameters() {
    const parameters = global.__webosLaunchParameters;
    // Absent when the bundle is running anywhere that is not this platform - a jest
    // environment, a web preview, a Metro server evaluating the module to build a bundle -
    // and an app should not have to know which of those it is in.
    return parameters != null && typeof parameters === 'object' ? parameters : {};
}

/**
 * addRelaunchListener(handler) — the deep links that arrive after startup.
 *
 * An app that is already running is not started again for a second deep link: SAM wakes it
 * and says what it was asked for, which reaches JavaScript as the `webosRelaunch` device
 * event. The handler is called with the parameters, which is an empty object when the
 * relaunch carried none - the viewer simply came back to an app they had left.
 *
 * Returns a subscription with a `remove()`, as every other React Native event API does, so
 * that a `useEffect` can return it directly:
 *
 *     useEffect(() => addRelaunchListener(p => open(p.contentId)).remove, []);
 *
 * The shape follows BackHandler's, which follows React Native's own: this platform's job
 * is to make a television look like a platform an app is already written for.
 */
export function addRelaunchListener(handler) {
    return RCTDeviceEventEmitter.addListener(RELAUNCH_EVENT, parameters => {
        handler(parameters != null && typeof parameters === 'object' ? parameters : {});
    });
}

export default {getLaunchParameters, addRelaunchListener};
