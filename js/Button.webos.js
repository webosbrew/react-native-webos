/**
 * <Button> for webOS.
 *
 * React Native's Button is a Touchable wrapping a Text, and on anything that is not Android
 * it renders as blue text with no chrome - iOS's look, inherited here by accident rather
 * than chosen. On a television that is close to invisible: no fill to catch the eye and
 * nothing that reads as a target from three metres.
 *
 * This is Limestone's Button instead, whose whole specification turns out to be ordinary
 * React Native styles - height, padding, radius, border, font size and two colour pairs -
 * which is the interesting part. Nothing about it needs a shadow node or custom drawing.
 * See docs/PORTING.md on what a Limestone component actually costs to port.
 *
 * All values are Limestone's UHD pixels halved for the 1080p this port renders at:
 * height 132, min-width-default 840, h-padding --primitive-spacing-60, border-width 6,
 * font-size 60.
 */
import * as React from 'react';
import {Pressable, Text} from 'react-native';

import {colors, radius} from './theme.webos';

const HEIGHT = 66;
// @lime-button-min-width-DEFAULT is 840 at UHD. @lime-button-min-width, 300, is a
// floor for other cases and was the wrong one to read: a Limestone button with the
// label "ok" still measures 420 on the set, so the default is what binds.
const MIN_WIDTH = 420;
const H_PADDING = 30;
const BORDER = 3;
const FONT_SIZE = 30;
// @lime-component-spacing, --primitive-spacing-36.
const SPACING = 18;
// @lime-focusexpand-focus-transform. Limestone's Button defaults to focusEffect 'expand',
// which scales the whole control rather than growing its box: measured on the set, a
// focused button goes 420x68 -> 470x76, which is this scale and not a layout change.
const FOCUS_SCALE = 1.1;

export default function Button({
    title,
    onPress,
    color,
    disabled = false,
    hasTVPreferredFocus,
    touchSoundDisabled,
    accessibilityLabel,
    testID,
    ...rest
}) {
    const [focused, setFocused] = React.useState(false);

    // Limestone's spotlight: the control inverts. Its surface goes to
    // surface-default-focused and its label to on-surface-main-focused - pale plate, dark
    // text - rather than gaining an outline. `color` is React Native's own prop and means
    // the fill, so an app that sets one keeps it when unfocused and still inverts.
    const fill = focused ? colors.focusSurface : color ?? colors.surface;
    const label = focused ? colors.onFocusSurface : colors.onSurface;

    // hasTVPreferredFocus is passed on below, but NOTHING HONOURS IT YET. It is
    // react-native-tvos's way of saying "focus this on mount": React Native declares it in
    // its TypeScript ViewProps and Android's view config carries it, but ReactCommon's
    // ViewProps has no such field, so it never reaches C++ here. The machinery to grant it
    // exists - MountingManager::grantAutoFocus already does exactly this for
    // <TextInput autoFocus> - and what is missing is a way for the prop to cross. Kept so
    // an app written for a TV fork is not rejected, not because it does anything.
    return (
        <Pressable
            accessible
            accessibilityRole="button"
            accessibilityLabel={accessibilityLabel ?? title}
            accessibilityState={{disabled}}
            testID={testID}
            disabled={disabled}
            hasTVPreferredFocus={hasTVPreferredFocus}
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={onPress}
            style={{
                height: HEIGHT,
                minWidth: MIN_WIDTH,
                paddingLeft: H_PADDING,
                paddingRight: H_PADDING,
                marginLeft: SPACING,
                marginRight: SPACING,
                borderRadius: radius.control,
                borderWidth: BORDER,
                borderColor: 'transparent',
                backgroundColor: fill,
                alignItems: 'center',
                justifyContent: 'center',
                // @lime-disabled-opacity.
                opacity: disabled ? 0.3 : 1,
                // A transform, so it does not disturb the layout around it - which is what
                // Limestone's scale() does too.
                transform: [{scale: focused ? FOCUS_SCALE : 1}],
            }}
            {...rest}>
            <Text
                numberOfLines={1}
                style={{fontSize: FONT_SIZE, fontWeight: '600', color: label}}>
                {title}
            </Text>
        </Pressable>
    );
}
