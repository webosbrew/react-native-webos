/**
 * Alert for webOS.
 *
 * React Native's Alert is native on both platforms it supports, and its `alert` does
 * literally nothing anywhere else: `Libraries/Alert/Alert.js` branches on `Platform.OS`,
 * calls `Alert.prompt` for ios, `NativeDialogManagerAndroid` for android, and falls off the
 * end otherwise. An app that reports a failure with `Alert.alert('Could not sign in', ...)`
 * therefore reports nothing at all, and nothing in the log says so - which is the worst
 * shape a gap can have.
 *
 * webOS has its own dialog, `luna://com.webos.notification/createAlert`, and it looks right
 * because it is the one the television uses for its own questions. It is not used here, for
 * one reason: the subscription answers with an alert id and never with the button pressed.
 * A button's `onclick` is a luna URI, so hearing the answer would mean the app registering a
 * service on the bus to be called back on - a second binary in the ipk, and a role file, to
 * deliver one integer.
 *
 * So the dialog is React, mounted into every root by the wrapper js/setup.js installs. It
 * costs an app nothing, it is focusable by the platform's own focus model - which is what
 * makes it usable with a remote at all - and the callbacks are ordinary JavaScript.
 */
import * as React from 'react';
import {Pressable, Text, View} from 'react-native';

import {colors, radius} from './theme.webos';

// Module state, because Alert.alert is imperative and can be called from anywhere - an
// event handler, a promise rejection, a native event - with no component in sight.
let show = null;
const pending = [];

export function registerAlertHost(setter) {
    show = setter;
    // Anything raised before the first root mounted. Rare, but an alert lost because it was
    // early is exactly the kind of thing that gets blamed on the platform.
    while (show && pending.length > 0) {
        show(pending.shift());
    }
}

function raise(config) {
    if (show) {
        show(config);
    } else {
        pending.push(config);
    }
}

const Alert = {
    alert(title, message, buttons, options) {
        raise({
            title,
            message,
            buttons: buttons && buttons.length > 0 ? buttons : [{text: 'OK'}],
            options,
        });
    },

    // iOS-only in React Native, and text entry in a dialog on a television means the
    // on-screen keyboard over the top of a dialog over the top of an app. Refused rather
    // than half-built: an app that needs a value should ask for it on a screen.
    prompt(title, message, callbackOrButtons, type, defaultValue, keyboardType, options) {
        console.warn(
            'Alert.prompt is not implemented on webOS; use a <TextInput> on a screen.',
        );
        Alert.alert(title, message, Array.isArray(callbackOrButtons) ? callbackOrButtons : undefined, options);
    },
};

function Button({button, onDone}) {
    const [focused, setFocused] = React.useState(false);
    const destructive = button.style === 'destructive';
    return (
        <Pressable
            onFocus={() => setFocused(true)}
            onBlur={() => setFocused(false)}
            onPress={() => {
                onDone();
                if (button.onPress) {
                    button.onPress();
                }
            }}
            style={{
                // Limestone's Button geometry, halved from UHD: height 132, min-width 300,
                // h-padding 60, border-width 6, and @lime-component-spacing 36 between.
                // The COLOURS are the popup set rather than the standard one, because a
                // button inside an alert sits on a pale panel.
                minWidth: 150, height: 66, paddingLeft: 30, paddingRight: 30,
                marginLeft: 18, borderRadius: radius.control, borderWidth: 3,
                justifyContent: 'center',
                borderColor: focused ? colors.focusSurface : 'transparent',
                backgroundColor: focused ? colors.focusSurface : colors.popupSurface,
            }}>
            <Text
                style={{
                    fontSize: 30, textAlign: 'center', fontWeight: '600',
                    color: destructive ? colors.error : focused ? colors.onFocusSurface : colors.onPopupSurface,
                }}>
                {button.text ?? 'OK'}
            </Text>
        </Pressable>
    );
}

/**
 * Mounted once per root by the wrapper in js/setup.js. Renders nothing until something is
 * raised, so an app that never calls Alert pays for one null render.
 */
export function AlertHost() {
    const [current, setCurrent] = React.useState(null);

    React.useEffect(() => {
        registerAlertHost(setCurrent);
        return () => registerAlertHost(null);
    }, []);

    if (current == null) {
        return null;
    }

    const dismiss = () => setCurrent(null);

    return (
        // Positioned over everything and covering the whole screen: the platform's focus
        // model confines focus to the frontmost view that covers the television, which is
        // what stops the remote reaching the app behind this while it is up.
        //
        // collapsable={false} is what makes that work rather than an optimisation to skip.
        // React Native flattens a view that only groups its children, so without it this
        // scrim is removed and the dialog's buttons become siblings of the app's - there is
        // no scope left to confine focus to, and the remote keeps reaching the screen
        // underneath while a dialog covers it.
        <View
            collapsable={false}
            style={{
                position: 'absolute', left: 0, top: 0, right: 0, bottom: 0,
                backgroundColor: 'rgba(0, 0, 0, 0.72)',
                alignItems: 'center', justifyContent: 'center',
            }}>
            <View
                style={{
                    // @lime-alert-overlay-width 1128 and -padding 90, halved.
                    width: 564, paddingLeft: 45, paddingRight: 45,
                    paddingTop: 45, paddingBottom: 45,
                    borderRadius: radius.popup,
                    backgroundColor: colors.popupBackground,
                }}>
                {/* 54 is #guide.header[standard-title-font-size], 108, halved. Reached the
                    long way round, and worth writing down: Limestone renders this title as
                    a <Heading size="title">, and @lime-heading-title-font-size resolves to
                    that guide entry. @lime-alert-title-font-size is also 108, but it only
                    applies to `.title` under `.fullscreen`, which this is not.

                    Limestone would not draw a title here at all - Alert.js gates it on
                    `fullscreen || size === 'large'`, and this is a default-size overlay. A
                    React Native Alert has a title whether or not Enact would show one, so
                    it is drawn at the size Limestone gives the component it uses for it. */}
                {current.title ? (
                    <Text style={{fontSize: 54, color: colors.onPopup, marginBottom: 12}}>
                        {current.title}
                    </Text>
                ) : null}
                {/* marginBottom is @lime-alert-overlay-buttons-margin-top, 72 halved.
                    fontSize is @lime-alert-overlay-font-size, --primitive-font-size-60,
                    halved - reached through .lime-alert-overlay-content(), the mixin
                    Alert.module.less applies to `.content` under `&.overlay`. It was 24
                    here, guessed, and 24 is not a Limestone number.

                    The same mixin sets @lime-alert-font-weight, semibold, which is why the
                    weight is stated rather than left to default: a dialog's message is
                    heavier than body text in this theme.

                    It also sets line-height 1.34em, which is NOT applied: lineHeight is one
                    of the text props this renderer still drops on the floor. Writing it
                    here would look like it did something. */}
                {current.message ? (
                    <Text style={{fontSize: 30, fontWeight: '600', color: colors.onPopupSub,
                                  marginBottom: 36}}>
                        {current.message}
                    </Text>
                ) : null}
                <View style={{flexDirection: 'row', justifyContent: 'flex-end'}}>
                    {current.buttons.map((button, index) => (
                        <Button
                            key={`${button.text ?? 'OK'}-${index}`}
                            button={button}
                            onDone={dismiss}
                        />
                    ))}
                </View>
            </View>
        </View>
    );
}

export default Alert;
