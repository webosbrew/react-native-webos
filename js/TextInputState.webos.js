/**
 * TextInputState for webOS - the module that decides whether Keyboard.dismiss() does anything.
 *
 * React Native's own copy is not resolved by platform extension, so nothing was missing at
 * bundle time and nothing complained; it simply does not work here. Two halves of it are
 * platform-shaped:
 *
 *   1. `blurTextInput` and `focusTextInput` are
 *      `if (Platform.OS === 'ios') … else if (Platform.OS === 'android') …` with no third
 *      case (TextInputState.js:98-107 and 129-138). `Platform.OS` is 'webos', so NEITHER
 *      branch runs: the module updates its own bookkeeping and dispatches nothing to
 *      native. Exactly the shape of the AccessibilityInfo gap in issue #17.
 *   2. The commands it would dispatch come from AndroidTextInputNativeComponent and
 *      RCTSingelineTextInputNativeComponent - a Java view and a UIKit one. Neither exists
 *      in this renderer, so they cannot simply be called for a third platform either.
 *
 * That is why `Keyboard.dismiss()` was a no-op on a television (#28). It is
 * `blurTextInput(currentlyFocusedInput())` and nothing else
 * (Libraries/Utilities/dismissKeyboard.js), so it fell down both halves at once - the ref
 * was never recorded, and blurring it would have dispatched nothing anyway. On a phone
 * that costs a keyboard that stays up; on a television LG's on-screen keyboard is a panel
 * the system draws across the bottom of the screen, over the app, and the remote drives IT
 * rather than the app while it is there - so an app that cannot dismiss it cannot get its
 * own remote back.
 *
 * Everything else here is React Native's, deliberately and line for line: the ref
 * bookkeeping, the `inputs` Set behind registerInput/isTextInput, the findNodeHandle in the
 * deprecated *Field pair, and the __DEV__ errors for the deprecated entry points and for
 * being handed a react tag where a host component belongs. All eleven exports are present
 * because ReactNativePrivateInterface (which hands the whole module to the renderer),
 * ScrollView (six call sites, including isTextInput on a touch target) and TextInput itself
 * consume different subsets of it, and a partial shim breaks whichever one it left out.
 *
 * The ONLY thing that differs is the platform branch: where React Native calls
 * iOSTextInputCommands.blur or AndroidTextInputCommands.blur, this dispatches the command
 * this platform actually implements. focus and blur are answered by MountingManager through
 * FocusManager - focus here is FocusManager's idea, and a view granting itself focus would
 * leave its record wrong - which is the same route js/TextInput.webos.js already takes for
 * ref.focus() and ref.blur().
 */
import {dispatchCommand, findNodeHandle} from 'react-native/Libraries/ReactNative/RendererProxy';

let currentlyFocusedInputRef = null;
const inputs = new Set();

function currentlyFocusedInput() {
    return currentlyFocusedInputRef;
}

/**
 * Returns the ID of the currently focused text field, if one exists
 * If no text field is focused it returns null
 */
function currentlyFocusedField() {
    if (__DEV__) {
        console.error(
            'currentlyFocusedField is deprecated and will be removed in a future release. Use currentlyFocusedInput',
        );
    }

    return findNodeHandle(currentlyFocusedInputRef);
}

function focusInput(textField) {
    if (currentlyFocusedInputRef !== textField && textField != null) {
        currentlyFocusedInputRef = textField;
    }
}

function blurInput(textField) {
    if (currentlyFocusedInputRef === textField && textField != null) {
        currentlyFocusedInputRef = null;
    }
}

function focusField(textFieldID) {
    if (__DEV__) {
        console.error('focusField no longer works. Use focusInput');
    }

    return;
}

function blurField(textFieldID) {
    if (__DEV__) {
        console.error('blurField no longer works. Use blurInput');
    }

    return;
}

/**
 * @param {number} TextInputID id of the text field to focus
 * Focuses the specified text field
 * noop if the text field was already focused or if the field is not editable
 */
function focusTextInput(textField) {
    if (typeof textField === 'number') {
        if (__DEV__) {
            console.error(
                'focusTextInput must be called with a host component. Passing a react tag is deprecated.',
            );
        }

        return;
    }

    if (textField != null) {
        const fieldCanBeFocused =
            currentlyFocusedInputRef !== textField &&
            textField.currentProps?.editable !== false;

        if (!fieldCanBeFocused) {
            return;
        }
        focusInput(textField);
        // Not a component command like React Native's two: the component this platform
        // declares is WebOSTextInput and it answers 'focus' by name, so the host instance
        // is enough and there is no generated Commands object to go through.
        dispatchCommand(textField, 'focus', []);
    }
}

/**
 * @param {number} textFieldID id of the text field to unfocus
 * Unfocuses the specified text field
 * noop if it wasn't focused
 */
function blurTextInput(textField) {
    if (typeof textField === 'number') {
        if (__DEV__) {
            console.error(
                'blurTextInput must be called with a host component. Passing a react tag is deprecated.',
            );
        }

        return;
    }

    if (currentlyFocusedInputRef === textField && textField != null) {
        blurInput(textField);
        // The line Keyboard.dismiss() ends up at. It only reaches the panel because
        // WebOSView::setFocused is virtual as of this branch: it was not, so
        // WebOSTextInputView's override was a shadow rather than an override,
        // FocusManager::releaseFocus called the base through a WebOSView* and the input
        // method was never disabled - the field lost focus and the keyboard stayed up.
        // Measured on uh6100: the hide now logs `[keyboard] hidden 0x0 at 0,1080`.
        dispatchCommand(textField, 'blur', []);
    }
}

function registerInput(textField) {
    if (typeof textField === 'number') {
        if (__DEV__) {
            console.error(
                'registerInput must be called with a host component. Passing a react tag is deprecated.',
            );
        }

        return;
    }

    inputs.add(textField);
}

function unregisterInput(textField) {
    if (typeof textField === 'number') {
        if (__DEV__) {
            console.error(
                'unregisterInput must be called with a host component. Passing a react tag is deprecated.',
            );
        }

        return;
    }
    inputs.delete(textField);
}

function isTextInput(textField) {
    if (typeof textField === 'number') {
        if (__DEV__) {
            console.error(
                'isTextInput must be called with a host component. Passing a react tag is deprecated.',
            );
        }

        return false;
    }

    return inputs.has(textField);
}

const TextInputState = {
    currentlyFocusedInput,
    focusInput,
    blurInput,

    currentlyFocusedField,
    focusField,
    blurField,
    focusTextInput,
    blurTextInput,
    registerInput,
    unregisterInput,
    isTextInput,
};

export default TextInputState;
