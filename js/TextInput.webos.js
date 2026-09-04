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
import {dispatchCommand, findNodeHandle} from 'react-native/Libraries/ReactNative/RendererProxy';
import processColor from 'react-native/Libraries/StyleSheet/processColor';

const WebOSTextInput = NativeComponentRegistry.get('WebOSTextInput', () => ({
    uiViewClassName: 'WebOSTextInput',
    bubblingEventTypes: {},
    directEventTypes: {
        topChange: {registrationName: 'onChange'},
        topEndEditing: {registrationName: 'onEndEditing'},
        topSubmitEditing: {registrationName: 'onSubmitEditing'},

        // Issue #30. Without these an app cannot observe a keystroke or the caret, and the
        // auto-growing multiline box - which is how every message composer is built - cannot
        // be built at all. onKeyPress carries what React Native's own platforms carry:
        // 'Enter', 'Backspace', or the character typed. onSelectionChange is the one that
        // earns its place on a television specifically, where the caret is moved by the
        // remote's arrows rather than by a tap, so an app has no other way to follow it.
        topKeyPress: {registrationName: 'onKeyPress'},
        topSelectionChange: {registrationName: 'onSelectionChange'},

        // topContentSizeChange is missing from this list deliberately, not by oversight.
        // BaseViewConfig.webos.js:102 already declares it, and React Native composes the
        // platform base config over every component's partial one
        // (NativeComponent/ViewConfig.js:31-33), so it arrives here already. Declaring it
        // again would be a second copy of one fact, and the two would eventually disagree.
        // Only the C++ emit was ever missing.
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
        // Without this the prop below is dropped before it reaches C++ and the input is
        // not focusable at all - see the comment where it is set.
        focusable: true,

        // Everything from here down is issue #29, and it is one gap rather than twenty.
        //
        // `BaseTextInputProps` - the shared, cross-platform half of React Native's text
        // input props - has a field for NONE of these. Each is a trait a platform adds in
        // its own props class, and until platform/WebOSTextInputProps.h existed this port
        // had no such class, so there was nowhere for any of them to land. The visible end
        // of that was a sign-in screen rendering its password in plain text on a television.
        //
        // Listed here whether the renderer acts on them or not, and that is deliberate. A
        // prop absent from this list never reaches C++, so it never reaches the prop audit
        // either - and a prop the audit cannot see is one it cannot report. Carrying the
        // ones that cannot work on a television is what turns them from silently forgotten
        // into named and explained; RN_WEBOS_PROPS=1 prints which is which, and
        // platform/PropAudit.cpp says why for each.
        secureTextEntry: true,
        keyboardType: true,
        inputMode: true,
        returnKeyType: true,
        enterKeyHint: true,
        autoCorrect: true,
        spellCheck: true,
        caretHidden: true,
        selectTextOnFocus: true,
        clearTextOnFocus: true,
        showSoftInputOnFocus: true,
        enablesReturnKeyAutomatically: true,
        rows: true,
        autoComplete: true,
        textContentType: true,
        importantForAutofill: true,
        contextMenuHidden: true,
        clearButtonMode: true,
        keyboardAppearance: true,
        inputAccessoryViewID: true,
    },
}));

// The tag of whatever input is focused, kept here because TextInput.State asks for it and
// there is nowhere else that knows. Set by the component's own onFocus/onBlur, so it stays
// true whether focus arrived from an arrow key or from a focus() call.
let focusedInput = null;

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

    // focus() and blur() on the ref, which is what an app calls and what every form library
    // calls. They are COMMANDS - MountingManager answers focus, blur and requestTVFocus
    // through FocusManager, because focus on this platform is FocusManager's idea and a view
    // granting itself focus would leave its record wrong. Before this the ref carried
    // whatever the host component happened to provide, ref.focus() dispatched nothing, and
    // an input simply never took focus when asked.
    const nativeRef = React.useRef(null);
    React.useImperativeHandle(forwardedRef, () => {
        const node = nativeRef.current;
        if (node == null) {
            return null;
        }
        // Spread rather than replaced: a host instance carries measure(), measureLayout()
        // and the rest, and a library that calls one of those should still find it.
        return Object.assign(node, {
            focus: () => dispatchCommand(node, 'focus', []),
            blur: () => dispatchCommand(node, 'blur', []),
            isFocused: () => focusedInput === findNodeHandle(node),
            clear: () => onChangeText && onChangeText(''),
        });
    }, [onChangeText]);

    const handleFocus = React.useCallback(
        event => {
            focusedInput = event.target ?? findNodeHandle(nativeRef.current);
            if (props.onFocus) {
                props.onFocus(event);
            }
        },
        [props.onFocus],
    );
    const handleBlur = React.useCallback(
        event => {
            focusedInput = null;
            if (props.onBlur) {
                props.onBlur(event);
            }
        },
        [props.onBlur],
    );

    return (
        <WebOSTextInput
            {...rest}
            ref={nativeRef}
            onFocus={handleFocus}
            onBlur={handleBlur}
            // focusable is what this platform reads to decide the remote can land on a
            // view, and an input that cannot be focused cannot be typed into. It used to
            // read `accessible`; when that changed to follow react-native-tvos, this shim
            // was not changed with it and every TextInput silently stopped being reachable -
            // by the remote AND by ref.focus(). Defaulted to true because a text input is
            // focusable by its nature, unlike a bare <View>.
            focusable={props.focusable !== false}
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
// React Native's TextInput carries these as statics, and apps and libraries call them
// rather than only checking they exist. They were no-ops returning null, which is a shape
// that satisfies every existence check and does nothing at all.
TextInput.State = {
    currentlyFocusedInput: () => focusedInput,
    currentlyFocusedField: () => focusedInput,
    focusTextInput: node => node && dispatchCommand(node, 'focus', []),
    blurTextInput: node => node && dispatchCommand(node, 'blur', []),
};

export default TextInput;
