/**
 * <Switch> for webOS.
 *
 * React Native has no cross-platform switch: `ReactCommon/react/renderer/components/switch`
 * contains `androidswitch` and `iosswitch` and nothing else, both of which are covers over a
 * native control that does not exist here. Fabric therefore has no descriptor for `<Switch>`
 * on this platform, and an app that renders one gets a hole where the control should be.
 *
 * Built from <Pressable> and <Animated.View> instead, which is not a compromise on a
 * television: a switch there is never dragged, only focused and pressed. The thumb animates
 * on the native driver, so toggling costs no JavaScript.
 *
 * It draws no focus indicator of its own. It used to paint a white border when focused,
 * from a time when the platform's ring was four straight rectangles and looked wrong on
 * anything with a corner radius. The ring follows the radius now - see
 * WebOSView::updateOutline - so a focused switch was getting two rings, one inside the
 * other.
 */
import * as React from 'react';
import {Animated, Pressable, View} from 'react-native';

import {colors} from './theme.webos';

// Limestone's Switch is 120x60 with a 48 thumb, in its UHD pixels, so halved for the 1080p
// this port renders at. Two independent checks that this is the right size rather than a
// misread: Sandstone's is 2.375rem x 1.25rem, which at its 24px rem is 57x30, and React
// Native's own switch is about 51x31 on both other platforms. The 84x44 this used to be was
// nobody's number and about 45% oversized.
const TRACK_WIDTH = 60;
const TRACK_HEIGHT = 30;
const THUMB = 24;
const PADDING = (TRACK_HEIGHT - THUMB) / 2;

export default function Switch({
    value = false,
    onValueChange,
    disabled = false,
    trackColor,
    thumbColor,
    ios_backgroundColor,
    style,
    ...rest
}) {
    const position = React.useRef(new Animated.Value(value ? 1 : 0)).current;

    React.useEffect(() => {
        Animated.timing(position, {
            toValue: value ? 1 : 0,
            duration: 140,
            useNativeDriver: true,
        }).start();
    }, [value, position]);

    const onTrack = trackColor?.true ?? colors.toggleTrackActive;
    const offTrack = trackColor?.false ?? ios_backgroundColor ?? colors.toggleTrack;

    return (
        <Pressable
            accessibilityRole="switch"
            accessibilityState={{checked: value, disabled}}
            disabled={disabled}
            onPress={() => onValueChange && onValueChange(!value)}
            style={[
                {
                    width: TRACK_WIDTH,
                    height: TRACK_HEIGHT,
                    borderRadius: TRACK_HEIGHT / 2,
                    backgroundColor: value ? onTrack : offTrack,
                    opacity: disabled ? 0.4 : 1,
                    justifyContent: 'center',
                },
                style,
            ]}
            {...rest}>
            <Animated.View
                style={{
                    width: THUMB,
                    height: THUMB,
                    borderRadius: THUMB / 2,
                    backgroundColor: thumbColor ?? colors.toggleThumb,
                    transform: [
                        {
                            translateX: position.interpolate({
                                inputRange: [0, 1],
                                outputRange: [PADDING, TRACK_WIDTH - THUMB - PADDING],
                            }),
                        },
                    ],
                }}
            />
        </Pressable>
    );
}
