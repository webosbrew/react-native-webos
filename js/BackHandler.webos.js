/**
 * BackHandler for webOS.
 *
 * React Native ships `BackHandler.android.js` and `BackHandler.ios.js` - the Android one
 * real, the iOS one a set of no-ops - and `BackHandler.js` resolves between them by
 * platform extension. For webos that resolution finds nothing and falls back to the file
 * doing the resolving, so `BackHandler` arrives as undefined and the first
 * `BackHandler.addEventListener` in any navigation library throws.
 *
 * The logic here is Android's, because it is not Android's: the list of subscriptions,
 * called last-registered-first and stopping at the first one to return true, is what
 * `hardwareBackPress` means everywhere, and react-navigation is written against exactly
 * this contract. Copying it is what makes an unmodified navigator work on a television.
 *
 * What is webOS' is underneath. platform/KeyInput.cpp turns the remote's Back button into
 * this event and consumes the key press, so the shell does not background the app while
 * React is still deciding; if no subscription claims it, `exitApp` asks the application
 * manager to close the app, which is what Back at the root of a TV app should do.
 */
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';
import NativeDeviceEventManager from 'react-native/Libraries/NativeModules/specs/NativeDeviceEventManager';

const DEVICE_BACK_EVENT = 'hardwareBackPress';

const _backPressSubscriptions = [];

RCTDeviceEventEmitter.addListener(DEVICE_BACK_EVENT, function () {
    // Reverse order: the screen pushed last is the one Back should pop, and it is also the
    // one that subscribed last.
    for (let i = _backPressSubscriptions.length - 1; i >= 0; i--) {
        if (_backPressSubscriptions[i]?.()) {
            return;
        }
    }
    BackHandler.exitApp();
});

const BackHandler = {
    exitApp: function () {
        if (!NativeDeviceEventManager) {
            return;
        }
        NativeDeviceEventManager.invokeDefaultBackPressHandler();
    },

    /**
     * Adds an event handler. Supported events:
     *
     * - `hardwareBackPress`: fires when the remote's Back button is pressed.
     */
    addEventListener: function (eventName, handler) {
        if (_backPressSubscriptions.indexOf(handler) === -1) {
            _backPressSubscriptions.push(handler);
        }
        return {
            remove: () => {
                const index = _backPressSubscriptions.indexOf(handler);
                if (index !== -1) {
                    _backPressSubscriptions.splice(index, 1);
                }
            },
        };
    },
};

export default BackHandler;
