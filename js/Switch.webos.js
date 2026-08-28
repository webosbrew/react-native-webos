/**
 * <Switch> for webOS.
 *
 * React Native has no cross-platform switch: `ReactCommon/react/renderer/components/switch`
 * contains `androidswitch` and `iosswitch` and nothing else, both of which are covers over a
 * native control that does not exist here. Fabric therefore has no descriptor for `<Switch>`
 * on this platform, and an app that renders one gets a hole where the control should be.
 *
 * Built from <Pressable> and <Animated.View> instead, which is not a compromise on a
 * television: a switch there is never dragged, only focused and pressed, and it has to show
 * a focus ring that neither platform control draws. The thumb animates on the native driver,
 * so toggling costs no JavaScript.
 */
import * as React from 'react';
import {Animated, Pressable, View} from 'react-native';

import {colors} from './theme.webos';

const TRACK_WIDTH = 84;
const TRACK_HEIGHT = 44;
const THUMB = 34;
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
    const [focused, setFocused] = React.useState(false);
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
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={() => onValueChange && onValueChange(!value)}
            style={[
                {
                    width: TRACK_WIDTH,
                    height: TRACK_HEIGHT,
                    borderRadius: TRACK_HEIGHT / 2,
                    backgroundColor: value ? onTrack : offTrack,
                    opacity: disabled ? 0.4 : 1,
                    // The focus ring is drawn as a border rather than an outline, because
                    // there is no pointer here and focus is the only thing that says which
                    // control a press will reach.
                    borderWidth: 2,
                    borderColor: focused ? colors.focusSurface : 'transparent',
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
                                outputRange: [
                                    PADDING - 2,
                                    TRACK_WIDTH - THUMB - PADDING - 2,
                                ],
                            }),
                        },
                    ],
                }}
            />
        </Pressable>
    );
}
