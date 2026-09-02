/*
 * The webOS half of a <TextInput>'s props.
 *
 * `BaseTextInputProps` is the genuinely cross-platform part of React Native's text input -
 * text, placeholder, colours, maxLength, the text attributes a paragraph needs - and that is
 * all it is. Everything about how a field BEHAVES is left to each platform's own props
 * class: `AndroidTextInputProps` carries twenty-odd fields of its own and iOS the same
 * again, and neither of those is reachable from here without dragging in a shadow node that
 * talks to Java or to UIKit.
 *
 * So this is the parallel of `HostPlatformViewProps`, which this port already maintains for
 * the view, but for the input: the fields a television's text field actually needs, parsed
 * the way Fabric parses everything else. Before it existed `secureTextEntry` had nowhere to
 * land, and a sign-in screen rendered its password in plain text on a television - which is
 * issue #29 and the reason this file is here.
 *
 * Three kinds of prop live here, and they are deliberately not sorted into separate structs:
 *
 *   - the ones this renderer acts on, which is most of them;
 *   - the ones the on-screen keyboard is the far end of - `keyboardType`, `returnKeyType`
 *     and their web-flavoured aliases. This side turns them into Qt input method hints and
 *     hands them to whatever input context is loaded; on a television that is LG's Maliit
 *     server, and whether it honours a given hint is its business, not this file's;
 *   - the ones that cannot work on this platform at all - the autofill family, iOS's
 *     keyboard appearance, its clear button and its input accessory view.
 *
 * That last group is here ON PURPOSE. A prop that is absent from this struct is also absent
 * from the prop audit (platform/PropAudit.cpp), and a prop missing from the audit looks
 * forgotten rather than considered - the app sets it, nothing happens, and nothing anywhere
 * says why. Carrying the field costs a few bytes per input and buys a report that names it
 * and says it cannot work here. See auditTextInputProps for the status each one is given.
 *
 * Adding a prop here is only half of it: js/TextInput.webos.js has to name it in
 * `validAttributes` too, or React drops it long before it reaches this struct.
 */
#pragma once

#include <react/renderer/components/textinput/BaseTextInputProps.h>
#include <react/renderer/core/PropsParserContext.h>

#include <string>

namespace facebook::react {

class WebOSTextInputProps final : public BaseTextInputProps {
public:
    WebOSTextInputProps() = default;
    WebOSTextInputProps(const PropsParserContext &context, const WebOSTextInputProps &sourceProps,
                        const RawProps &rawProps);

    void setProp(const PropsParserContext &context, RawPropsPropNameHash hash, const char *propName,
                 const RawValue &value);

#pragma mark - Read by the renderer

    // The one that made this file necessary. Masks what is DRAWN and nothing else: the value
    // is untouched, `onChange` still carries the real characters, and the caret still counts
    // in characters of the value. See WebOSTextInputView::displayText.
    bool secureTextEntry{false};

    // What kind of keyboard to ask for, in React Native's two spellings. `inputMode` is the
    // web one and wins where both are set, which is what React Native's own TextInput does.
    // Both become Qt input method hints; the keyboard at the other end decides what to do
    // with them.
    std::string keyboardType{};
    std::string inputMode{};

    // What the keyboard's confirm key should say, again in both spellings - `enterKeyHint`
    // is the web one and wins. Becomes Qt::ImEnterKeyType, which the wayland text-input
    // protocol carries.
    std::string returnKeyType{};
    std::string enterKeyHint{};

    // Prediction and correction, as an ASK rather than a switch this renderer implements.
    // Defaulted to true rather than false so that "unset" means "leave the keyboard alone":
    // only an explicit false adds Qt::ImhNoPredictiveText, and a field that says nothing
    // behaves exactly as it did before these props existed.
    bool autoCorrect{true};
    bool spellCheck{true};

    // A caret that is not drawn. Cheap here, and the one thing an app can do about a field
    // that is displaying rather than editing.
    bool caretHidden{false};

    // What focus does to the existing value. `clearTextOnFocus` empties it and tells
    // JavaScript; `selectTextOnFocus` highlights the whole of it so the next keystroke
    // replaces it. The second is the one narrow case where a selection needs no gesture -
    // focus itself makes it - which is why it exists here and arbitrary selection does not.
    bool selectTextOnFocus{false};
    bool clearTextOnFocus{false};

    // Whether landing on this field raises the on-screen keyboard. On a phone this is a
    // nicety; on a television the keyboard follows focus and there is nothing else to raise
    // it with, so a field that wants to be typed at by a barcode scanner or a game pad has
    // no other way to say so.
    bool showSoftInputOnFocus{true};

    // iOS greys its return key while the field is empty. There is no key here to grey - the
    // on-screen keyboard draws its own - so this suppresses the SUBMIT instead, which is the
    // behaviour the prop exists to produce. A newline in a multiline box is not a submit and
    // is left alone.
    bool enablesReturnKeyAutomatically{false};

    // The web spelling of `numberOfLines`, which React Native's own TextInput accepts. Zero
    // means unset; a positive value is the height of a multiline box in lines.
    int rows{0};

#pragma mark - Carried so the audit can name them

    // Autofill, in its three spellings - React Native's cross-platform `autoComplete`,
    // iOS's `textContentType` and Android's `importantForAutofill`. All three name a field
    // to a system credential service, and webOS has none: there is no autofill provider, no
    // keychain a third-party app can read, and the on-screen keyboard fills nothing. The
    // props are meaningful on a television and an app is right to set them; there is simply
    // nothing at this end to deliver them to.
    std::string autoComplete{};
    std::string textContentType{};
    std::string importantForAutofill{};

    // A context menu to hide, a clear button to place, a keyboard whose colour scheme is
    // chosen, and a view pinned above the keyboard. Four iOS affordances, none of which
    // exists here: cut/copy/paste needs a selection gesture a remote does not have, the
    // clear button and the accessory view both need something to press them with, and LG's
    // keyboard has one appearance.
    bool contextMenuHidden{false};
    std::string clearButtonMode{};
    std::string keyboardAppearance{};
    std::string inputAccessoryViewID{};
};

}  // namespace facebook::react
