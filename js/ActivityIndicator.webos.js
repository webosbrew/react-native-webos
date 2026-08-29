/**
 * <ActivityIndicator> for webOS.
 *
 * React Native's is a cover over UIActivityIndicatorView and Android's ProgressBar, neither
 * of which exists here - `<ActivityIndicator>` mounts as `ActivityIndicatorView`, Fabric has
 * no descriptor for it, and the app gets a hole.
 *
 * A spinner is one rotating view, so it is drawn here instead of bound: an <Animated.View>
 * with a partial border, turned by a looping timing animation on the native driver.
 *
 * The numbers are Limestone's Spinner, in its UHD pixels halved for the 1080p this port
 * renders at: 96 and 48 across, a 6px line, and 1.25s a turn - a duration, so not halved.
 * The colour is on-background-main, white, with the track drawn underneath at 0.2 of it;
 * on-background-sub is the LABEL colour, which is what this used to use for the ring.
 */
import * as React from 'react';
import {Animated, Easing, View} from 'react-native';

import {colors} from './theme.webos';

// Limestone's Spinner is 'medium' by default, at @lime-spinner-size 96 - so 48 here, which
// is React Native's 'large'. Its 'small' is 48 at UHD, so 24, which is React Native's
// 'small'. The names differ; the two sizes are the same two sizes.
const SIZES = {small: 24, large: 48};
// The plate the arc sits on, which Limestone draws unless `transparent` is set - so it is
// part of the control rather than an option. @lime-spinner-client-height, 132, halves to 66,
// but a Limestone spinner MEASURES 72 on the set against a 48 arc, so the ratio is taken
// from what renders rather than from the variable.
const PLATE_SCALE = 72 / 48;
// @lime-spinner-line-width, 6px at UHD.
const LINE = 3;
// @lime-spinner-time. A duration rather than a length, so it is not halved.
const TURN_MS = 1250;
// @lime-spinner-empty-color: the ring colour at 0.2, drawn all the way round behind the head.
const TRACK_OPACITY = 0.2;

export default function ActivityIndicator({
    animating = true,
    color = colors.foreground,
    size = 'small',
    hidesWhenStopped = true,
    style,
    ...rest
}) {
    const spin = React.useRef(new Animated.Value(0)).current;
    const diameter = typeof size === 'number' ? size : SIZES[size] ?? SIZES.small;
    const line = typeof size === 'number' ? Math.max(2, Math.round(diameter / 16)) : LINE;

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
                duration: TURN_MS,
                easing: Easing.linear,
                useNativeDriver: true,
            }),
        );
        loop.start();
        return () => loop.stop();
    }, [animating, spin]);

    if (!animating && hidesWhenStopped) {
        const hidden = Math.round(diameter * PLATE_SCALE);
        return <View style={[{width: hidden, height: hidden}, style]} {...rest} />;
    }

    const ring = {
        position: 'absolute',
        width: diameter,
        height: diameter,
        borderRadius: diameter / 2,
        borderWidth: line,
    };

    const plate = Math.round(diameter * PLATE_SCALE);

    return (
        <View
            style={[
                {width: plate, height: plate, alignItems: 'center', justifyContent: 'center'},
                style,
            ]}
            {...rest}>
            {/* The plate. Sized from @lime-spinner-client-height rather than the ring, which
                is why it is larger than the arc it holds. */}
            <View
                style={{
                    position: 'absolute',
                    width: plate,
                    height: plate,
                    borderRadius: plate / 2,
                    backgroundColor: colors.spinnerSurface,
                }}
            />
            {/* The track: the full circle at 0.2, which is what stops the head reading as a
                stray arc floating in the dark. */}
            <View style={[ring, {borderColor: color, opacity: TRACK_OPACITY}]} />
            <Animated.View
                style={[
                    ring,
                    {
                        borderColor: color,
                        // One edge left uncoloured is what makes a ring look like it is
                        // turning rather than just sitting there.
                        borderTopColor: 'transparent',
                        transform: [
                            {
                                rotate: spin.interpolate({
                                    inputRange: [0, 1],
                                    outputRange: ['0deg', '360deg'],
                                }),
                            },
                        ],
                    },
                ]}
            />
        </View>
    );
}
