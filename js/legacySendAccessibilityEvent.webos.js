/**
 * AccessibilityInfo.setAccessibilityFocus, on a platform where focus is the pointer.
 *
 * React Native routes setAccessibilityFocus through this file, and ships only
 * `.android.js` and `.ios.js` versions - Android goes via UIManager.sendAccessibilityEvent
 * and iOS via NativeAccessibilityManager. The generic `.js` throws. So without this a
 * webOS app calling setAccessibilityFocus gets "undefined is not a function".
 *
 * Here it goes straight to NativeAccessibilityInfo, which this platform implements in
 * platform/CoreModules.h and which posts the request to FocusManager on the main thread.
 * On a television that is not a near-miss for the intended meaning: there is no pointer,
 * so the accessibility focus and the thing the remote is pointing at are the same thing.
 */
import NativeAccessibilityInfo from 'react-native/Libraries/Components/AccessibilityInfo/NativeAccessibilityInfo';

export default function legacySendAccessibilityEvent(reactTag, eventType) {
    // 'click' has no meaning without a pointer, and a remote's OK key already reaches the
    // focused view as a press - so only 'focus' does anything.
    if (eventType === 'focus' && NativeAccessibilityInfo != null) {
        NativeAccessibilityInfo.setAccessibilityFocus(reactTag);
    }
}
