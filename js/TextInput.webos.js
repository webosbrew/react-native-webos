/**
 * <TextInput> for webOS.
 *
 * React Native's own TextInput branches on `Platform.OS === 'android'` / `'ios'` and
 * leaves its native component `undefined` for anything else, so there is nothing to
 * re-export even if that were wanted: the Android one is a Java view and the iOS one a
 * UIKit one. This is a small input written against the component this platform declares,
 * `WebOSTextInput` (see platform/TextInputComponent.h).
 *
 * Text entry on a television is the on-screen keyboard, and the keyboard follows *focus* -
 * there is no tap to wait for - so an input raises it the moment the remote lands on it.
 * That is a deliberate difference from a phone, and it is what makes a search field usable
 * with five keys.
 */
import * as React from 'react';

import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import ReactNativeStyleAttributes from 'react-native/Libraries/Components/View/ReactNativeStyleAttributes';
import processColor from 'react-native/Libraries/StyleSheet/processColor';

const WebOSTextInput = NativeComponentRegistry.get('WebOSTextInput', () => ({
    uiViewClassName: 'WebOSTextInput',
    bubblingEventTypes: {},
    directEventTypes: {
        topChange: {registrationName: 'onChange'},
        topEndEditing: {registrationName: 'onEndEditing'},
        topSubmitEditing: {registrationName: 'onSubmitEditing'},
    },
    validAttributes: {
        style: ReactNativeStyleAttributes,
        text: true,
        placeholder: true,
        placeholderTextColor: {process: processColor},
        editable: true,
        maxLength: true,
        // Without these two here React drops them before they reach C++, and the prop
        // simply does nothing however well the renderer handles it. This platform supplies
        // its own view config, so anything absent from this list is absent full stop -
        // which is the first thing to check when a prop appears to be ignored.
        multiline: true,
        numberOfLines: true,
        autoCapitalize: true,
        autoFocus: true,
        readOnly: true,
        submitBehavior: true,
        cursorColor: {process: processColor},
        selectionColor: {process: processColor},
        // React Native sends the text colour inside style, and the C++ reads it from the
        // props' text attributes - which is where colour ends up for a text component.
        color: {process: processColor},
        fontSize: true,
        fontWeight: true,
        fontFamily: true,
        accessible: true,
    },
}));

const TextInput = React.forwardRef((props, forwardedRef) => {
    const {onChangeText, onChange, onSubmitEditing, onEndEditing, value, defaultValue, ...rest} =
        props;

    const handleChange = React.useCallback(
        event => {
            const text = event.nativeEvent.text;
            if (onChange) {
                onChange(event);
            }
            if (onChangeText) {
                onChangeText(text);
            }
        },
        [onChange, onChangeText],
    );

    return (
        <WebOSTextInput
            {...rest}
            ref={forwardedRef}
            // accessible is what this platform reads to decide the remote can land on a
            // view; an input that cannot be focused cannot be typed into.
            accessible={props.accessible !== false}
            text={value != null ? value : defaultValue}
            onChange={handleChange}
            onEndEditing={onEndEditing}
            onSubmitEditing={onSubmitEditing}
        />
    );
});

TextInput.displayName = 'TextInput';

// React Native's TextInput carries these as statics; apps and libraries check for them.
TextInput.State = {
    currentlyFocusedInput: () => null,
    currentlyFocusedField: () => null,
    focusTextInput: () => {},
    blurTextInput: () => {},
};

export default TextInput;
