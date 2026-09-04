/*
 * <TextInput> as a component this platform defines for itself.
 *
 * React Native has no cross-platform text input: the renderer side is
 * components/textinput/platform/{android,ios}, and TextInput.js branches on Platform.OS
 * and leaves everything undefined for anything else. So webOS declares its own component,
 * "WebOSTextInput", rather than borrowing Android's - which would drag in a props class
 * full of things a television does not have and a shadow node that talks to Java.
 *
 * What is borrowed is `BaseTextInputProps`, which sits in the shared part of that
 * directory and is genuinely cross-platform: text, placeholder, colours, maxLength, and
 * the text attributes a paragraph needs. Everything about how a field BEHAVES is not in
 * there - it is what each platform's own props class adds - so this port has one of those
 * too, WebOSTextInputProps, and the shadow node below is built on it rather than on the
 * shared class. js/TextInput.webos.js is the other half.
 */
#pragma once

#include "WebOSTextInputProps.h"

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>

#include <string>

namespace facebook::react {

extern const char WebOSTextInputComponentName[];

class WebOSTextInputEventEmitter : public ViewEventEmitter {
public:
    using ViewEventEmitter::ViewEventEmitter;

    // The three an app actually binds: every keystroke, the text at the moment focus
    // leaves, and the OK button on the on-screen keyboard.
    //
    // onChange carries a count as well as the text, and the two names being different is
    // React Native's, not this port's: the field in the EVENT is `eventCount` and the prop
    // JavaScript echoes back is `mostRecentEventCount`. An app reading
    // `e.nativeEvent.eventCount` is reading the same field it would read on Android or iOS,
    // so the asymmetry is kept rather than tidied away. What it is for is in
    // WebOSTextInputView::applyTextInputProps.
    //
    // The other two do not carry it. They cannot resolve anything - nothing pushes a value
    // back in response to an endEditing - and the count means "how much of this field's
    // history you have seen", which only the guard on `text` has any use for.
    void onChange(const std::string &text, int eventCount) const;
    void onEndEditing(const std::string &text) const;
    void onSubmitEditing(const std::string &text) const;

    // And the three an app cannot do without and this platform had none of (#30). The
    // auto-growing composer - a message box that gets taller as it fills - is built out of
    // onContentSizeChange and nothing else, so without these a whole shape of input simply
    // could not be written against this renderer.
    //
    // The payloads are React Native's, not this port's: {key} for a keystroke, a
    // {selection:{start,end}} object for the caret, a {contentSize:{width,height}} object
    // for the laid-out text. An app written for Android or iOS reads these callbacks
    // without knowing which platform produced them, so the shape is not ours to simplify.
    void onKeyPress(const std::string &key) const;
    void onSelectionChange(int start, int end) const;
    void onContentSizeChange(double width, double height) const;
};

// A shadow node rather than an alias, because a text input has to MEASURE ITSELF.
//
// This was the difference between an unstyled <TextInput /> here and one on iOS or
// Android: theirs report an intrinsic size from the text and the font, ours was a plain
// ConcreteViewShadowNode with no measureContent, so Yoga had nothing to go on and gave it
// 0x0. An app that set no height got a control two pixels wide - present, focusable, and
// invisible.
class WebOSTextInputShadowNode final
    : public ConcreteViewShadowNode<WebOSTextInputComponentName, WebOSTextInputProps,
                                    WebOSTextInputEventEmitter> {
public:
    using ConcreteViewShadowNode::ConcreteViewShadowNode;

    static ShadowNodeTraits BaseTraits() {
        auto traits = ConcreteViewShadowNode::BaseTraits();
        // Measurable, and a leaf: the text is drawn by the renderer, not by child nodes,
        // so Yoga must ask rather than descend.
        traits.set(ShadowNodeTraits::Trait::LeafYogaNode);
        traits.set(ShadowNodeTraits::Trait::MeasurableYogaNode);
        return traits;
    }

    Size measureContent(const LayoutContext &layoutContext,
                        const LayoutConstraints &layoutConstraints) const override;
};

using WebOSTextInputComponentDescriptor = ConcreteComponentDescriptor<WebOSTextInputShadowNode>;

}  // namespace facebook::react
