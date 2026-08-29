/**
 * The remote, in the shape react-native-tvos gives it.
 *
 * This platform already sends every key to JavaScript: ReactHost::attachKeyInput emits a
 * `webosKey` device event carrying `{key, pressed}` for anything the focus manager did not
 * consume. That is enough to drive an app, but it is not the API a television app is
 * written against - react-native-tvos exposes `useTVEventHandler` and `TVEventHandler`, and
 * an app ported from tvOS or Android TV expects those names and that event shape.
 *
 * So this is a translation, not a new mechanism. The keys the focus manager DOES consume -
 * the four arrows, while moving the highlight - never arrive here, which is correct and
 * matches the fork: `useTVEventHandler` on tvOS does not see the presses that moved focus
 * either.
 *
 * WHAT IS NOT REPRODUCED. The fork's event carries `eventKeyAction` (0 down, 1 up) only on
 * Android TV, and `tag` for the focused view; neither is available here. Pan and swipe
 * events are Siri-remote gestures and there is no such hardware.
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

function toTVEvent(key, pressed) {
    return {
        eventType: EVENT_TYPES[key] ?? key,
        eventKeyAction: pressed ? 0 : 1,
        // The raw name, always, so an app can reach the keys the fork has no word for.
        key,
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
            ({key, pressed}) => {
                // Key-down only, which is what the fork delivers by default: an app that
                // acts on both sees every press twice.
                if (pressed) {
                    latest.current(toTVEvent(key, pressed));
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
            ({key, pressed}) => {
                if (pressed) {
                    callback(component, toTVEvent(key, pressed));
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
}

export default TVEventHandler;
