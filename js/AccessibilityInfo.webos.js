/**
 * AccessibilityInfo for webOS - issue #17, and the module that made the shape a pattern
 * rather than a one-off.
 *
 * React Native's own copy resolves perfectly well here; it is not a per-platform file and
 * nothing was ever missing at bundle time. It simply asks the wrong question. Every one of
 * its ten queries is written as `if (Platform.OS === 'android') { … } else { … the iOS
 * module … }`, and `Platform.OS` is 'webos', so the ELSE branch runs on a television:
 *
 *     isBoldTextEnabled            AccessibilityInfo.js:93   -> rejects
 *     isGrayscaleEnabled                                118  -> rejects
 *     isInvertColorsEnabled                             153  -> rejects
 *     isReduceMotionEnabled                             188  -> rejects
 *     isHighTextContrastEnabled                         217  -> rejects
 *     isDarkerSystemColorsEnabled                       243  -> rejects
 *     prefersCrossFadeTransitions                       275  -> rejects
 *     isReduceTransparencyEnabled                       307  -> rejects
 *     isScreenReaderEnabled                             332  -> rejects
 *
 * Every one of those rejects with `new Error('NativeAccessibilityManagerIOS is not
 * available')`, because NativeAccessibilityManagerIOS is a UIKit module that cannot exist
 * in this renderer. An app doing the ordinary thing - `if (await
 * AccessibilityInfo.isReduceMotionEnabled()) …` inside a `useEffect` with no catch - gets
 * an unhandled rejection instead of an answer, and the branch it was guarding never runs.
 *
 * `announceForAccessibility` (:474) and `announceForAccessibilityWithOptions` (:493) are
 * worse than that, and are the exact shape this port keeps finding: they end at
 * `NativeAccessibilityManagerIOS?.announceForAccessibility(announcement)`. The optional
 * chain swallows the null, nothing is dispatched, nothing throws, and the call returns as
 * if it had worked. A silent no-op is harder to find than a rejection, because there is
 * nothing to see.
 *
 * NONE OF THIS NEEDED NATIVE WORK. platform/CoreModules.h already implements
 * `NativeAccessibilityInfoCxxSpec` under the name React Native looks it up by -
 * TurboModuleRegistry.get('AccessibilityInfo') - and has since focus was written, because
 * setAccessibilityFocus is how this platform moves the highlight from JavaScript
 * (js/legacySendAccessibilityEvent.webos.js says why that meaning is exact here rather than
 * approximate). The module answers every query in the Android spec and answers them
 * honestly. What was missing was a caller: AccessibilityInfo.js only reaches
 * NativeAccessibilityInfo under `Platform.OS === 'android'`, so this port has been shipping
 * a working accessibility module that no line of JavaScript could ever call.
 *
 * So this file is not new behaviour. It is the android branch, pointed at the module that
 * is already there.
 *
 * WHAT THE ANSWERS ARE AND WHY. The C++ returns false for reduce-motion, touch
 * exploration, inverted colours, high text contrast, grayscale and accessibility services,
 * and returns the app's own figure for getRecommendedTimeoutMillis - see the comments
 * there. False is not a stub: a television has no such system setting to read, and an app
 * that trimmed its animations on a `true` invented here would be trimming them for a
 * preference nobody can express. The four queries with no counterpart in the Android spec
 * at all - bold text, darker system colours, cross-fade transitions, reduce transparency -
 * are iOS accessibility settings, and `false` is answered locally for the same reason: the
 * setting does not exist, and saying so is better than a promise that never settles.
 *
 * Audio Guidance, webOS's own screen reader, is deliberately NOT reported by
 * isScreenReaderEnabled. It exists - it is `audioGuidance` under com.webos.settingsservice
 * - but it reads the system UI and web apps through a bus this native app has no plugin
 * for, so it cannot see this app's tree and cannot speak an accessibilityLabel from it.
 * Reporting true would tell an app that a reader is following along when nothing is, which
 * is the more damaging lie of the two: an app that believes it has a screen reader stops
 * drawing the affordances it would otherwise draw for someone who does not.
 */
import RCTDeviceEventEmitter from 'react-native/Libraries/EventEmitter/RCTDeviceEventEmitter';
import NativeAccessibilityInfo from 'react-native/Libraries/Components/AccessibilityInfo/NativeAccessibilityInfo';
import {sendAccessibilityEvent} from 'react-native/Libraries/ReactNative/RendererProxy';
import legacySendAccessibilityEvent from './legacySendAccessibilityEvent.webos';

// A query whose native counterpart exists, wrapped so that an absent module resolves false
// rather than leaving a promise that never settles. The module is registered by
// platform/ReactHost.cpp and is always there on a television; the guard is for the case
// this file is bundled against a host that predates it.
function query(method) {
    return new Promise(resolve => {
        const fn = NativeAccessibilityInfo?.[method];
        if (typeof fn === 'function') {
            fn.call(NativeAccessibilityInfo, resolve);
        } else {
            resolve(false);
        }
    });
}

// A setting a television does not have and cannot be asked about. Answered here rather
// than sent across the bridge, because there is nothing on the other side to ask.
function absent() {
    return Promise.resolve(false);
}

const AccessibilityInfo = {
    // The four iOS-only settings. See the header: false because the preference does not
    // exist here, not because nobody has wired it up yet.
    isBoldTextEnabled: absent,
    isDarkerSystemColorsEnabled: absent,
    prefersCrossFadeTransitions: absent,
    isReduceTransparencyEnabled: absent,

    // The six the native module answers.
    isGrayscaleEnabled: () => query('isGrayscaleEnabled'),
    isInvertColorsEnabled: () => query('isInvertColorsEnabled'),
    isReduceMotionEnabled: () => query('isReduceMotionEnabled'),
    isHighTextContrastEnabled: () => query('isHighTextContrastEnabled'),
    isAccessibilityServiceEnabled: () => query('isAccessibilityServiceEnabled'),
    // React Native's name for it on Android is isTouchExplorationEnabled, which is what the
    // spec declares and what CoreModules implements; isScreenReaderEnabled is the public
    // name for the same question.
    isScreenReaderEnabled: () => query('isTouchExplorationEnabled'),

    /**
     * A subscription that is real but that nothing currently feeds.
     *
     * React Native's version maps the public event name onto a platform-specific device
     * event name and subscribes to RCTDeviceEventEmitter - which is why the iOS branch it
     * takes here is harmless in itself, the same way Keyboard.js's `new
     * NativeEventEmitter(null)` is harmless (see platform/ReactHost.cpp, watchKeyboard).
     * The public names are used verbatim rather than either platform's aliases, so that a
     * device event emitted from this port under the obvious name arrives; none is emitted
     * today, because none of the settings above can change while an app is running.
     */
    addEventListener(eventName, handler) {
        return RCTDeviceEventEmitter.addListener(eventName, handler);
    },

    /**
     * Moving the highlight, which on this platform is the one method here that does
     * something visible. js/legacySendAccessibilityEvent.webos.js carries the reasoning:
     * with no pointer, accessibility focus and the thing the remote is aimed at are the
     * same thing.
     */
    setAccessibilityFocus(reactTag) {
        legacySendAccessibilityEvent(reactTag, 'focus');
    },

    sendAccessibilityEvent(handle, eventType) {
        // React Native drops 'click' on iOS only; here it is dropped too, and for a firmer
        // reason - there is no pointer to click with, and the remote's OK key already
        // reaches the focused view as a press without going through this.
        if (eventType === 'click') {
            return;
        }
        sendAccessibilityEvent(handle, eventType);
    },

    announceForAccessibility(announcement) {
        NativeAccessibilityInfo?.announceForAccessibility(announcement);
    },

    announceForAccessibilityWithOptions(announcement, _options) {
        // `queue` and `priority` are properties of iOS's announcement queue. There is no
        // queue here - see the native side, which logs the announcement under RN_WEBOS_FOCUS
        // and has nothing to speak it - so dropping the options is honest rather than lossy.
        NativeAccessibilityInfo?.announceForAccessibility(announcement);
    },

    getRecommendedTimeoutMillis(originalTimeout) {
        return new Promise(resolve => {
            const fn = NativeAccessibilityInfo?.getRecommendedTimeoutMillis;
            if (typeof fn === 'function') {
                fn.call(NativeAccessibilityInfo, originalTimeout, resolve);
            } else {
                resolve(originalTimeout);
            }
        });
    },
};

export default AccessibilityInfo;
