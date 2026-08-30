/**
 * Moving the highlight from JavaScript.
 *
 * `requestTVFocus(ref)` is the imperative half, and it is React Native's own API rather
 * than a fork's: AccessibilityInfo.setAccessibilityFocus(reactTag). On a television that is
 * not a screen-reader concept sitting beside a cursor - focus IS the cursor, and
 * FocusManager owns it - so the existing name already means exactly the right thing. See
 * AccessibilityInfoModule in platform/CoreModules.h. Nothing supersedes this: no prop
 * moves focus in response to something that happens later.
 *
 * The on-mount half is a different story now. useTVPreferredFocus existed because
 * ReactCommon's ViewProps had no hasTVPreferredFocus field, so the real prop could not
 * reach C++ on a platform that had not forked React Native to add one. This platform now
 * builds against react-native-tvos, which is that fork, so the prop works - FocusManager
 * reads it when it decides where a freshly mounted screen starts. Write the prop.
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
 * useTVPreferredFocus(ref, enabled = true) — SUPERSEDED by the hasTVPreferredFocus prop.
 *
 * Kept because deleting an exported function breaks apps that import it, and because the
 * two are not quite identical: the prop is read when a screen settles, this hook fires
 * from an effect after mount. An app being ported from Apple TV or Android TV should write
 * the prop; see examples/focus/tvapi/App.js, which does.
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
