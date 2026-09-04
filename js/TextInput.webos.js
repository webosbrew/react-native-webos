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

// By its path in this package rather than through React Native's, though metro-config.js
// redirects that path here and both resolve to this one file. The direct import is the
// honest one: this component IS the thing that has to keep the module's record true, and it
// should not be the redirect's job to make that so.
import TextInputState from './TextInputState.webos.js';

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
        // The other half of `text`, and useless without it. Native stamps every change it
        // originates with a count and sends it out beside the text; this is that count
        // coming back, and WebOSTextInputView::applyTextInputProps refuses a `text` whose
        // count is behind what the field has already accepted. Absent from this list it
        // would be dropped before it reached C++ - see the note further down - and the
        // guard would read 0 forever, which would refuse every value an app ever set.
        mostRecentEventCount: true,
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

// There is no module-local `focusedInput` here any more, and that is the point of #28's
// JavaScript half. This file used to keep its own tag of the focused field, set from its
// own onFocus/onBlur, which was true and which nothing else could see: React Native's
// TextInputState kept the record everything ELSE reads - Keyboard.dismiss(), ScrollView's
// keyboardShouldPersistTaps, ReactNativeElement.focus() - and nobody ever wrote to it, so
// `currentlyFocusedInput()` was permanently null and dismissKeyboard blurred nothing. Two
// copies of one fact, one of them dead. The record lives in js/TextInputState.webos.js now
// and this component maintains it.

const TextInput = React.forwardRef((props, forwardedRef) => {
    const {onChangeText, onChange, onSubmitEditing, onEndEditing, value, defaultValue, ...rest} =
        props;

    // How much of this field's history this render has seen. Native counts the changes it
    // originates - a keystroke, a Backspace, a commit from the on-screen keyboard - and
    // stamps each onChange with the running total; what is kept here is the last one that
    // arrived, and it goes straight back down as `mostRecentEventCount` so that C++ can
    // date the `text` we send it. React Native keeps exactly this state for exactly this
    // reason (TextInput.js:398).
    const [mostRecentEventCount, setMostRecentEventCount] = React.useState(0);

    const handleChange = React.useCallback(
        event => {
            const text = event.nativeEvent.text;
            // Read HERE, in the same synchronous breath as the text, and for the same
            // reason: React pools synthetic events, so `event.nativeEvent` is null by the
            // time anything deferred looks at it. Reading it from a timeout or a promise
            // is a render-phase throw, which on this platform is a black screen rather
            // than a red box.
            setMostRecentEventCount(event.nativeEvent.eventCount);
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
    //
    // They go through TextInputState rather than dispatching straight, which is what React
    // Native's own ref does (ReactNativeElement.js:148-157 for the host instance's focus and
    // blur). It costs two guards that a bare dispatch did not have - focusTextInput declines
    // for a field that already holds the record or is editable={false}, and blurTextInput
    // declines for one that does not hold it - and buys the record being right afterwards.
    // Both guards are safe here because the record is written from the NATIVE focus event
    // (handleFocus below), which FocusManager::focus emits for every grant including
    // autoFocus, so "holds the record" and "is focused on screen" are the same statement.
    const nativeRef = React.useRef(null);
    React.useImperativeHandle(forwardedRef, () => {
        const node = nativeRef.current;
        if (node == null) {
            return null;
        }
        // Spread rather than replaced, and it MATTERS beyond measure() and measureLayout()
        // still being reachable: Object.assign returns the host instance itself, so the ref
        // an app holds, `nativeRef.current`, and the thing handed to focusInput below are
        // one object. TextInputState compares by identity and then hands what it stored
        // straight to dispatchCommand, so a wrapper object here - or a tag - would make
        // Keyboard.dismiss() either miss the comparison or dispatch to nothing.
        return Object.assign(node, {
            focus: () => TextInputState.focusTextInput(node),
            blur: () => TextInputState.blurTextInput(node),
            isFocused: () => TextInputState.currentlyFocusedInput() === node,
            clear: () => onChangeText && onChangeText(''),
        });
    }, [onChangeText]);

    // Registered so that isTextInput() is true for our fields. ScrollView asks it of the
    // view a press landed on to decide whether that press should dismiss the keyboard
    // (ScrollView.js:1535), and ReactNativeElement.focus()/blur() - the DOM-shaped API on
    // every host instance - does nothing at all for a node it does not recognise
    // (ReactNativeElement.js:148-157). A field nobody registered is invisible to both.
    React.useLayoutEffect(() => {
        const node = nativeRef.current;
        if (node == null) {
            return;
        }
        TextInputState.registerInput(node);
        return () => {
            TextInputState.unregisterInput(node);
            // React Native blurs a focused field as it unmounts, and here that is not
            // merely tidy bookkeeping: FocusManager::viewUnmounted clears focusedTag_
            // without calling setFocused(false), and it is setFocused(false) that hides
            // LG's panel - so a screen replaced while its search box holds focus would
            // leave the keyboard standing over whatever came next. Going through
            // blurTextInput rather than the ref keeps the two effects together: the record
            // is cleared even if the command arrives too late to reach a view being torn
            // down, so a later Keyboard.dismiss() cannot dispatch at a dead instance.
            if (TextInputState.currentlyFocusedInput() === node) {
                TextInputState.blurTextInput(node);
            }
        };
    }, []);

    // Focus is the OSK's cue on this platform, so these two are the only honest place to
    // record it: focus arrives from an arrow key as often as from a focus() call, and only
    // the native event knows which field the remote actually landed on.
    const handleFocus = React.useCallback(
        event => {
            TextInputState.focusInput(nativeRef.current);
            if (props.onFocus) {
                props.onFocus(event);
            }
        },
        [props.onFocus],
    );
    const handleBlur = React.useCallback(
        event => {
            TextInputState.blurInput(nativeRef.current);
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
            // Sent as the real count only for a CONTROLLED field, and this is the one place
            // where following React Native literally would break something here.
            //
            // The prop says "the text beside me was computed from a state that had seen
            // this many of your changes". A controlled field can say that: `value` is
            // rendered from state the app updates out of onChange. An uncontrolled one
            // cannot - `text` is its defaultValue and nothing has recomputed it since the
            // first render - so it has no claim to make and sends 0, which is behind the
            // field the moment anything is typed and is refused for exactly the right
            // reason. React Native has no need of this distinction because it pushes text
            // through a view COMMAND guarded by `typeof props.value === 'string'`
            // (TextInput.js:204); this port has no commands and `text` is an ordinary prop,
            // so the guard has to be here.
            //
            // Without it an uncontrolled field would be reset by its own keystrokes: the
            // state above re-renders the shim on every change, that render carries
            // text=defaultValue with a count that is exactly current, and the guard - quite
            // correctly, on what it was told - would put defaultValue back. The state is
            // still kept for an uncontrolled field, because one that later becomes
            // controlled must not start out pretending it has seen nothing.
            //
            // Zero rather than undefined so the prop's type never changes under React's
            // diff, which turns an absent prop into a null and leaves C++ parsing one.
            mostRecentEventCount={value != null ? mostRecentEventCount : 0}
            onChange={handleChange}
            onEndEditing={onEndEditing}
            onSubmitEditing={onSubmitEditing}
        />
    );
});

TextInput.displayName = 'TextInput';

// React Native's TextInput carries these as statics, and apps and libraries call them
// rather than only checking they exist. The same four names as upstream
// (TextInput.js:973-978), and now the same four functions: they are TextInputState's own,
// passed through rather than reimplemented.
//
// Reimplementing them is what they used to do, and it was wrong in two ways that only
// showed up from outside. currentlyFocusedInput returned a react TAG where every caller
// expects a host instance - hand that to blurTextInput and it takes the deprecated-tag
// branch and returns - and currentlyFocusedField returned that same tag from a different
// record than the one dismissKeyboard reads, so the two disagreed about which field was
// focused whenever anything but this component was asking.
TextInput.State = {
    currentlyFocusedInput: TextInputState.currentlyFocusedInput,
    currentlyFocusedField: TextInputState.currentlyFocusedField,
    focusTextInput: TextInputState.focusTextInput,
    blurTextInput: TextInputState.blurTextInput,
};

export default TextInput;
