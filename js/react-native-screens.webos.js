/**
 * react-native-screens, for a platform that has no native screens.
 *
 * The package exists to hand each route to the platform's own container - UIViewController
 * on Apple, Fragment on Android - so the ones behind the top of the stack can be detached
 * from the view hierarchy. webOS has neither, and every view here is a QQuickItem.
 *
 * @react-navigation/stack already copes with the package being absent: views/Screens.js
 * wraps its `require` in a try/catch and falls back to plain <View>. What it cannot cope
 * with is Metro, which resolves imports when it builds the bundle rather than when the code
 * runs, and fails on `TabsHost` - one of the package's Android/Apple-only files - long
 * before the try/catch could catch anything.
 *
 * So this supplies the small part the JavaScript stack actually uses, and keeps the part
 * that matters: `activityState === 0` means the screen is behind another one, and not
 * rendering its children then is the whole optimisation the real package exists for. What
 * is deliberately not here is the native stack - `ScreenStack` and everything
 * createNativeStackNavigator needs - because there is nothing underneath it to be native.
 */
import * as React from 'react';
import {View} from 'react-native';

// The real package lets an app turn native screens off; here they were never on.
export function enableScreens(/* shouldEnable */) {}
export function screensEnabled() {
    return false;
}
export function enableFreeze(/* shouldEnable */) {}

export const ScreenContainer = React.forwardRef(function ScreenContainer(
    {enabled, hasTwoStates, ...rest},
    ref,
) {
    return <View ref={ref} {...rest} />;
});

export const Screen = React.forwardRef(function Screen(
    {enabled, active, activityState, children, style, ...rest},
    ref,
) {
    // activityState: 0 is "underneath", 1 "transitioning", 2 "on top". The real package
    // detaches a 0; the closest honest thing here is to stop drawing it, which keeps the
    // saving - a stack ten deep lays out one screen, not ten - without pretending to a
    // native container this platform does not have.
    const state = activityState != null ? activityState : active;
    const detached = state === 0;
    return (
        <View
            ref={ref}
            style={[style, detached && {display: 'none'}]}
            pointerEvents={detached ? 'none' : undefined}
            {...rest}>
            {detached ? null : children}
        </View>
    );
});

export const ScreenStack = ScreenContainer;
export const ScreenStackHeaderConfig = () => null;

export default {enableScreens, screensEnabled, enableFreeze, ScreenContainer, Screen};
