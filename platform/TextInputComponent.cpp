#include "TextInputComponent.h"

#include <react/renderer/core/ValueFactory.h>

namespace facebook::react {

// The name JavaScript registers the host component under; the two must agree exactly, and
// a mismatch shows up as React rendering nothing with no error at all.
extern const char WebOSTextInputComponentName[] = "WebOSTextInput";

namespace {

// Every one of these events carries the text and nothing else. React Native's own inputs
// also send an event count, used to discard native updates that raced a JavaScript one;
// this platform edits on the native side only, so there is no race to resolve yet.
ValueFactory payloadWithText(const std::string &text) {
    return [text](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "text", jsi::String::createFromUtf8(runtime, text));
        return jsi::Value(runtime, payload);
    };
}

}  // namespace

void WebOSTextInputEventEmitter::onChange(const std::string &text) const {
    dispatchEvent("change", payloadWithText(text));
}

void WebOSTextInputEventEmitter::onEndEditing(const std::string &text) const {
    dispatchEvent("endEditing", payloadWithText(text));
}

void WebOSTextInputEventEmitter::onSubmitEditing(const std::string &text) const {
    dispatchEvent("submitEditing", payloadWithText(text));
}

}  // namespace facebook::react
