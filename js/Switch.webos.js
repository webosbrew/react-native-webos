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
import {Animated, Easing, Pressable, View} from 'react-native';

import {colors} from './theme.webos';

// Limestone's Switch, in its UHD pixels halved for the 1080p this port renders at:
// client 120x60, icon 48, icon inset (60-48)/2. The icon is `<div className={css.icon} />` -
// an empty div - so the thumb really is just a circle, despite the font-size still on the
// rule from when it was an Icon.
const TRACK_WIDTH = 60;
const TRACK_HEIGHT = 30;
const THUMB = 24;
const PADDING = (TRACK_HEIGHT - THUMB) / 2;

// .lime-toggle-motion: the thumb overshoots and settles when it is switched ON, on top of
// the position transition. keyframes 0% / 50% / 80% / 100% of translateX 0, +offset,
// -offset/2, 0 - over --lime-motion-medium2-duration, 300ms, ease-out. The offset default
// is 6px at UHD.
const BOUNCE = 3;
const BOUNCE_MS = 300;
const SLIDE_MS = 200;

// forwardRef, because a ref on a switch has to reach something real: React Native's own
// Switch forwards, and on this platform a ref is also how an app moves focus to a control -
// see js/TVFocus.webos.js, which needs findNodeHandle to resolve to the pressable.
const Switch = React.forwardRef(function Switch({
    value = false,
    onValueChange,
    disabled = false,
    trackColor,
    thumbColor,
    ios_backgroundColor,
    style,
    ...rest
}, ref) {
    const position = React.useRef(new Animated.Value(value ? 1 : 0)).current;
    const bounce = React.useRef(new Animated.Value(0)).current;

    React.useEffect(() => {
        Animated.timing(position, {
            toValue: value ? 1 : 0,
            duration: SLIDE_MS,
            easing: Easing.out(Easing.ease),
            useNativeDriver: true,
        }).start();

        // Only on the way ON: Limestone puts the bounce on `&.selected .icon`.
        if (!value) {
            return;
        }
        bounce.setValue(0);
        Animated.sequence([
            Animated.timing(bounce, {toValue: BOUNCE, duration: BOUNCE_MS * 0.5,
                easing: Easing.out(Easing.ease), useNativeDriver: true}),
            Animated.timing(bounce, {toValue: -BOUNCE / 2, duration: BOUNCE_MS * 0.3,
                easing: Easing.out(Easing.ease), useNativeDriver: true}),
            Animated.timing(bounce, {toValue: 0, duration: BOUNCE_MS * 0.2,
                easing: Easing.out(Easing.ease), useNativeDriver: true}),
        ]).start();
    }, [value, position, bounce]);

    const onTrack = trackColor?.true ?? colors.toggleTrackActive;
    const offTrack = trackColor?.false ?? ios_backgroundColor ?? colors.toggleTrack;

    return (
        <Pressable
            ref={ref}
            accessibilityRole="switch"
            accessibilityState={{checked: value, disabled}}
            disabled={disabled}
            onPress={() => onValueChange && onValueChange(!value)}
            style={[
                {
                    width: TRACK_WIDTH,
                    height: TRACK_HEIGHT,
                    borderRadius: TRACK_HEIGHT / 2,
                    backgroundColor: offTrack,
                    // @lime-disabled-opacity.
                    opacity: disabled ? 0.3 : 1,
                    justifyContent: 'center',
                },
                style,
            ]}
            {...rest}>
            {/* The track's colour transitions over 200ms in Limestone. Animating a colour
                needs the JavaScript driver, so the "on" colour is a second layer faded in
                over the "off" one instead: the same crossfade, on the native driver, and
                toggling still costs no JavaScript. */}
            <Animated.View
                pointerEvents="none"
                style={{
                    position: 'absolute',
                    left: 0, top: 0, right: 0, bottom: 0,
                    borderRadius: TRACK_HEIGHT / 2,
                    backgroundColor: onTrack,
                    opacity: position,
                }}
            />
            <Animated.View
                style={{
                    width: THUMB,
                    height: THUMB,
                    borderRadius: THUMB / 2,
                    // Grey when off, white when on: handle-inactive is
                    // surface-toggle-handle and handle-active is on-surface-main, which are
                    // not the same colour. Overridable in one go by thumbColor, as React
                    // Native's prop is a single value.
                    backgroundColor: thumbColor ?? colors.toggleThumb,
                    transform: [
                        {
                            translateX: Animated.add(
                                position.interpolate({
                                    inputRange: [0, 1],
                                    outputRange: [PADDING, TRACK_WIDTH - THUMB - PADDING],
                                }),
                                bounce,
                            ),
                        },
                    ],
                }}>
                {/* The "on" thumb colour, faded in the same way and for the same reason. */}
                <Animated.View
                    style={{
                        position: 'absolute',
                        left: 0, top: 0, right: 0, bottom: 0,
                        borderRadius: THUMB / 2,
                        backgroundColor: thumbColor ?? colors.toggleThumbActive,
                        opacity: position,
                    }}
                />
            </Animated.View>
        </Pressable>
    );
});

export default Switch;
