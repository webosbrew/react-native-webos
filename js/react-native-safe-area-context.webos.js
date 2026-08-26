/**
 * react-native-safe-area-context, for a screen with nothing in the way.
 *
 * The package exists because a phone's window is not all usable: a notch, a status bar, a
 * home indicator, a rotated keyboard. It answers with four insets measured by native code,
 * through a native view - RNCSafeAreaProvider - which is Android and Apple code and does
 * not exist here. @react-navigation/elements calls useSafeAreaInsets from its header, so a
 * navigator does not mount without an answer.
 *
 * On a television the whole window is usable and the insets are genuinely zero. That is not
 * a stub standing in for something unimplemented - there is nothing to implement. LSM gives
 * an app the entire surface, and the panel is digital, so there is no overscan to lose
 * pixels to either.
 *
 * A television does have a convention that looks like a safe area: broadcast title-safe
 * margins, around 5% in from each edge, which is why TV designs put nothing in the corners.
 * That is a design decision for an app to make with padding it can see, not an inset a
 * platform should impose - so it is not smuggled in here.
 */
import * as React from 'react';
import {View, useWindowDimensions} from 'react-native';

const ZERO_INSETS = {top: 0, right: 0, bottom: 0, left: 0};

export const SafeAreaInsetsContext = React.createContext(ZERO_INSETS);
export const SafeAreaFrameContext = React.createContext(null);

export function useSafeAreaInsets() {
    return ZERO_INSETS;
}

export function useSafeAreaFrame() {
    const {width, height} = useWindowDimensions();
    return {x: 0, y: 0, width, height};
}

export const initialWindowMetrics = {
    insets: ZERO_INSETS,
    frame: {x: 0, y: 0, width: 0, height: 0},
};
// The old name, still imported by some versions.
export const initialWindowSafeAreaInsets = ZERO_INSETS;

export function SafeAreaProvider({children, style, ...rest}) {
    return (
        <View style={[{flex: 1}, style]} {...rest}>
            {children}
        </View>
    );
}

// edges and mode are honoured by doing nothing, which is what zero insets amount to.
export const SafeAreaView = React.forwardRef(function SafeAreaView(
    {children, style, edges, mode, ...rest},
    ref,
) {
    return (
        <View ref={ref} style={style} {...rest}>
            {children}
        </View>
    );
});

export function useSafeAreaEnv() {
    return null;
}

export function withSafeAreaInsets(WrappedComponent) {
    return React.forwardRef((props, ref) => (
        <WrappedComponent {...props} ref={ref} insets={ZERO_INSETS} />
    ));
}

export const SafeAreaConsumer = SafeAreaInsetsContext.Consumer;
export const SafeAreaContext = SafeAreaInsetsContext;
