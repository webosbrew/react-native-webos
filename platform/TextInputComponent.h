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
 * the text attributes a paragraph needs. js/TextInput.webos.js is the other half.
 */
#pragma once

#include <react/renderer/components/textinput/BaseTextInputProps.h>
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
    void onChange(const std::string &text) const;
    void onEndEditing(const std::string &text) const;
    void onSubmitEditing(const std::string &text) const;
};

using WebOSTextInputShadowNode =
        ConcreteViewShadowNode<WebOSTextInputComponentName, BaseTextInputProps,
                               WebOSTextInputEventEmitter>;

using WebOSTextInputComponentDescriptor = ConcreteComponentDescriptor<WebOSTextInputShadowNode>;

}  // namespace facebook::react
