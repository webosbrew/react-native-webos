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

// The native stack, which turned out to need far less than its name suggests.
//
// createNativeStackNavigator exists to hand each screen to a platform navigator -
// UINavigationController, a Fragment - and on a television none of what that buys is
// wanted: there is no swipe-back gesture, no system navigation bar, no OS transition. What
// @react-navigation/native-stack actually asks of the package is a container that stacks
// its children, a per-screen wrapper that reports when it appears and disappears, and a set
// of header slots that a TV app replaces with its own chrome anyway.
//
// All of that is <View>s and lifecycle, so it lives here rather than in C++. If the
// transitions ever need to be more than an instant cut, THAT is the point to give
// ScreenStackItem a real component with the scene graph behind it.

// Read, not called: NativeStackView does
//     'usesNewAndroidHeaderHeightImplementation' in compatibilityFlags
// and `in` on undefined is a TypeError - which is exactly how this package's absence used
// to surface, as "right operand of 'in' is not an object" from inside SceneView, naming
// nothing that was actually missing.
export const compatibilityFlags = {};

export const ScreenStack = React.forwardRef(function ScreenStack({children, ...rest}, ref) {
    // Children arrive in stack order, and later siblings paint over earlier ones, so
    // nothing has to be reordered - the top of the stack is already on top.
    return <View ref={ref} {...rest}>{children}</View>;
});

export const ScreenStackItem = React.forwardRef(function ScreenStackItem(
    {
        children,
        style,
        activityState,
        screenId,
        onAppear,
        onDisappear,
        onDismissed,
        onHeaderBackButtonClicked,
        headerConfig,
        shouldFreeze,
        ...rest
    },
    ref,
) {
    const active = activityState !== 0;
    const wasActive = React.useRef(false);

    // The navigator waits on these: it settles its transition state when a screen says it
    // has appeared, and reports a pop through onDismissed. Nothing here animates, so they
    // fire as soon as the screen is mounted and active - an instant transition is still a
    // transition, and a navigator left waiting for a callback that never comes is a screen
    // that never becomes interactive.
    React.useEffect(() => {
        if (active && !wasActive.current) {
            wasActive.current = true;
            onAppear?.({nativeEvent: {}});
        } else if (!active && wasActive.current) {
            wasActive.current = false;
            onDisappear?.({nativeEvent: {}});
        }
    }, [active, onAppear, onDisappear]);

    React.useEffect(() => {
        return () => {
            // Unmounting IS the dismissal here: there is no native container to outlive
            // the React tree and report it separately.
            onDismissed?.({nativeEvent: {dismissCount: 1}});
        };
        // eslint-disable-next-line react-hooks/exhaustive-deps
    }, []);

    return (
        <View
            ref={ref}
            style={[style, !active && {display: 'none'}]}
            pointerEvents={active ? undefined : 'none'}
            {...rest}>
            {active ? children : null}
        </View>
    );
});

// Header slots. A television app draws its own chrome - there is no back button to press
// and no title bar the viewer can reach - so these render their children where they have
// any and nothing where they do not, rather than pretending to a native header.
const passthrough = name =>
    Object.assign(
        function HeaderSlot({children}) {
            return children ?? null;
        },
        {displayName: name},
    );

export const ScreenStackHeaderConfig = () => null;
export const ScreenStackHeaderCenterView = passthrough('ScreenStackHeaderCenterView');
export const ScreenStackHeaderLeftView = passthrough('ScreenStackHeaderLeftView');
export const ScreenStackHeaderRightView = passthrough('ScreenStackHeaderRightView');
export const ScreenStackHeaderSearchBarView = passthrough('ScreenStackHeaderSearchBarView');
export const ScreenStackHeaderBackButtonImage = () => null;
export const ScreenStackHeaderSubview = passthrough('ScreenStackHeaderSubview');

export default {
    enableScreens,
    screensEnabled,
    enableFreeze,
    compatibilityFlags,
    ScreenContainer,
    Screen,
    ScreenStack,
    ScreenStackItem,
};
