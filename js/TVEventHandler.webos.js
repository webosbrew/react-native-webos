/**
 * The remote, in the shape react-native-tvos gives it.
 *
 * This platform already sends every key to JavaScript: ReactHost::attachKeyInput emits a
 * `webosKey` device event carrying `{key, pressed, target, consumed}`. That is enough to
 * drive an app, but it is not the API a television app is written against -
 * react-native-tvos exposes `useTVEventHandler` and `TVEventHandler`, and an app ported
 * from tvOS or Android TV expects those names and that event shape.
 *
 * So this is a translation, not a new mechanism.
 *
 * EVERY key arrives here, including the arrows that moved the highlight. That follows
 * ANDROID TV, where ReactAndroidHWInputDeviceHelper dispatches unconditionally and never
 * consumes, so the native focus system moves focus and JavaScript is told which key did it.
 * tvOS behaves the other way - its focus engine takes directional presses before
 * RCTTVRemoteHandler sees them - and this port followed tvOS until it turned out that
 * Android's behaviour is the one TV apps are written against: it is what lets an app run
 * its own focus engine without the platform guessing whether to stand aside.
 *
 * `target` is the focused view's tag, as Android sends its lastFocusedViewId, so a handler
 * can tell which control a key was aimed at; it reaches an app under both of the fork's
 * names for it, `target` and `tag`. `consumed` says whether this platform's own focus
 * manager acted on it, which the fork has no equivalent for and an app can ignore.
 *
 * WHAT IS NOT REPRODUCED. Pan and swipe events are Siri-remote gestures and there is no
 * such hardware here.
 */
import {useEffect, useRef} from 'react';
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';

const WEBOS_KEY_EVENT = 'webosKey';

// webOS key names on the left, the fork's eventType on the right. Anything without an
// equivalent keeps its own name rather than being dropped: a colour button or the guide key
// is real on this remote and has nowhere to map, and silently swallowing it would be worse
// than handing over a name the app can switch on.
const EVENT_TYPES = {
    ArrowUp: 'up',
    ArrowDown: 'down',
    ArrowLeft: 'left',
    ArrowRight: 'right',
    Enter: 'select',
    Play: 'playPause',
    Pause: 'playPause',
    // The fork's 'menu' is the tvOS menu button, which is what Back is here - and Back is
    // also delivered as React Native's own hardwareBackPress, so an app may see both. That
    // is deliberate: BackHandler is the right way to pop a screen, and this is the right
    // way to hear the key.
    Back: 'menu',
};

// The fork's payload names the focused view TWICE, and both names have to be here.
//
// `target` is what react-native-tvos calls it in its own type (TVRemoteEvent in
// Libraries/Types/CoreEventTypes.js declares `tag`, `target`, `eventType`, `eventKeyAction`
// and `body`), and it is the name this platform's native side already sends. `tag` is the
// name the fork's own code DISPATCHES on: TVFocusEventHandler keeps a Map from a component's
// reactTag to a callback and looks it up with `data.tag`, so a payload without `tag` finds
// nothing in that map and every handler registered through it is unreachable - which is
// exactly what happened here (issue #33). Android sends the same number under both names
// (ReactAndroidHWInputDeviceHelper fills tag and target from lastFocusedViewId) and so do
// we: they are one thing, the reactTag of whatever holds focus, 0 when nothing does.
//
// `body` is in the fork's type but nothing in react-native reads it - on tvOS it carries
// Siri-remote pan and swipe detail, which is hardware that does not exist here - so it is
// left off rather than filled with an empty object that would claim a gesture happened.
function toTVEvent(key, pressed, target) {
    return {
        eventType: EVENT_TYPES[key] ?? key,
        eventKeyAction: pressed ? 0 : 1,
        // The raw name, always, so an app can reach the keys the fork has no word for.
        key,
        target,
        tag: target,
    };
}

/**
 * useTVEventHandler(handler)
 *
 * Calls `handler` with a TV event for every key this platform did not consume itself.
 */
export function useTVEventHandler(handler) {
    // Held in a ref so that a handler redefined on every render - which is most of them -
    // does not tear the subscription down and build it again each time.
    const latest = useRef(handler);
    latest.current = handler;

    useEffect(() => {
        const subscription = RCTDeviceEventEmitter.addListener(
            WEBOS_KEY_EVENT,
            ({key, pressed, target}) => {
                // Key-down only, which is what the fork delivers by default: an app that
                // acts on both sees every press twice.
                if (pressed) {
                    latest.current(toTVEvent(key, pressed, target));
                }
            },
        );
        return () => subscription.remove();
    }, []);
}

/**
 * The class form, for components that predate hooks. `enable` takes the component as its
 * first argument the way the fork does, and hands it back to the callback.
 */
export class TVEventHandler {
    __subscription = null;

    enable(component, callback) {
        this.disable();
        this.__subscription = RCTDeviceEventEmitter.addListener(
            WEBOS_KEY_EVENT,
            ({key, pressed, target}) => {
                if (pressed) {
                    callback(component, toTVEvent(key, pressed, target));
                }
            },
        );
    }

    disable() {
        if (this.__subscription) {
            this.__subscription.remove();
            this.__subscription = null;
        }
    }

    /**
     * The STATIC form, which is the one the fork's own code calls.
     *
     * This is not an extra convenience. metro-config.js points
     * Libraries/Components/TV/TVEventHandler at this file, so every module inside
     * react-native that reaches for TVEventHandler gets this class - and three of them call
     * `TVEventHandler.addListener(cb)` as a static:
     *
     *   Libraries/Components/TV/useTVEventHandler.js   the hook every tvOS app uses
     *   Libraries/Components/TV/TVFocusEventHandler.js which TVTextScrollView needs
     *
     * TVFocusEventHandler is why the payload carries `tag`: it subscribes here once, at
     * module load, and routes each event to the one callback registered for `data.tag`.
     * It is the whole of the fork's per-component TV event API, so a payload that omits
     * `tag` silently disables it rather than failing loudly.
     *
     * Without it `import {useTVEventHandler} from 'react-native'` - the canonical spelling,
     * the one react-native-tvos documents - threw "undefined is not a function" from inside
     * its effect. Found by running the fork's OWN rn-tester examples, which is exactly the
     * kind of thing a test written by the same hand as the implementation cannot catch:
     * this port's own examples import useTVEventHandler from js/TVEventHandler.webos, so
     * they exercised the named export and never the module the rest of the world imports.
     *
     * The subscription's shape is the fork's: an object with remove().
     */
    static addListener(callback) {
        return RCTDeviceEventEmitter.addListener(
            WEBOS_KEY_EVENT,
            ({key, pressed, target}) => {
                if (pressed) {
                    callback(toTVEvent(key, pressed, target));
                }
            },
        );
    }
}

export default TVEventHandler;
