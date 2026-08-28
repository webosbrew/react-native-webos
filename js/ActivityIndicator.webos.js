/**
 * <ActivityIndicator> for webOS.
 *
 * React Native's is a cover over UIActivityIndicatorView and Android's ProgressBar, neither
 * of which exists here - `<ActivityIndicator>` mounts as `ActivityIndicatorView`, Fabric has
 * no descriptor for it, and the app gets a hole.
 *
 * A spinner is one rotating view, so it is drawn here instead of bound: an <Animated.View>
 * with a partial border, turned by a looping timing animation on the native driver. Nothing
 * about it is webOS-specific except that it exists.
 */
import * as React from 'react';
import {Animated, Easing, View} from 'react-native';

import {colors} from './theme.webos';

const SIZES = {small: 24, large: 44};

export default function ActivityIndicator({
    animating = true,
    color = colors.foregroundSub,
    size = 'small',
    hidesWhenStopped = true,
    style,
    ...rest
}) {
    const spin = React.useRef(new Animated.Value(0)).current;
    const diameter = typeof size === 'number' ? size : SIZES[size] ?? SIZES.small;

    React.useEffect(() => {
        if (!animating) {
            return undefined;
        }
        // Reset rather than continue: a loop restarted from wherever it stopped makes the
        // first turn a different length from the rest, which reads as a stutter.
        spin.setValue(0);
        const loop = Animated.loop(
            Animated.timing(spin, {
                toValue: 1,
                duration: 900,
                easing: Easing.linear,
                useNativeDriver: true,
            }),
        );
        loop.start();
        return () => loop.stop();
    }, [animating, spin]);

    if (!animating && hidesWhenStopped) {
        return <View style={[{width: diameter, height: diameter}, style]} {...rest} />;
    }

    return (
        <View style={[{width: diameter, height: diameter}, style]} {...rest}>
            <Animated.View
                style={{
                    width: diameter,
                    height: diameter,
                    borderRadius: diameter / 2,
                    borderWidth: Math.max(2, Math.round(diameter / 10)),
                    borderColor: color,
                    // One edge left uncoloured is what makes a ring look like it is turning
                    // rather than just sitting there.
                    borderTopColor: 'transparent',
                    transform: [
                        {
                            rotate: spin.interpolate({
                                inputRange: [0, 1],
                                outputRange: ['0deg', '360deg'],
                            }),
                        },
                    ],
                }}
            />
        </View>
    );
}
