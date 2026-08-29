/**
 * Moving the highlight from JavaScript.
 *
 * react-native-tvos says "focus this on mount" with a `hasTVPreferredFocus` prop. That prop
 * cannot work here: React Native declares it in its TypeScript ViewProps and Android's view
 * config carries it, but ReactCommon's ViewProps has no such field, so it never reaches
 * C++ on a platform that did not fork React Native to add one.
 *
 * What this platform has instead is better, and is React Native's own API rather than a
 * fork's: AccessibilityInfo.setAccessibilityFocus(reactTag). On a television that is not a
 * screen-reader concept sitting beside a cursor - focus IS the cursor, and FocusManager
 * owns it - so the existing name already means exactly the right thing. See
 * AccessibilityInfoModule in platform/CoreModules.h.
 *
 * So an app gets both halves: imperative focus at any moment, and the on-mount case as a
 * hook.
 */
import {useEffect} from 'react';
import {AccessibilityInfo, findNodeHandle} from 'react-native';

/**
 * requestTVFocus(ref) — move the highlight to a view now.
 *
 * Takes a ref or a node handle. Silently does nothing if the view is not mounted, which is
 * the useful behaviour: callers should not have to guard a focus request against a race
 * with unmounting.
 */
export function requestTVFocus(target) {
    const tag = typeof target === 'number' ? target : findNodeHandle(target?.current ?? target);
    if (tag != null) {
        AccessibilityInfo.setAccessibilityFocus(tag);
    }
}

/**
 * useTVPreferredFocus(ref, enabled = true) — what hasTVPreferredFocus means.
 *
 * Focuses the view once, after mount. `enabled` is a prop rather than a condition on the
 * hook so that the rules of hooks are not broken by a view that becomes preferred later.
 */
export function useTVPreferredFocus(ref, enabled = true) {
    useEffect(() => {
        if (enabled) {
            requestTVFocus(ref);
        }
        // Only when it becomes enabled: re-running on every render would drag focus back
        // from wherever the viewer has since moved it, which is worse than not working.
    }, [enabled, ref]);
}

export default {requestTVFocus, useTVPreferredFocus};
