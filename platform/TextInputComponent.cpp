#include "TextInputComponent.h"

#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/ValueFactory.h>

#include <QtGui/QFontMetricsF>

#include "TextSupport.h"
#include "WebOSDefaults.h"

#include <algorithm>

namespace facebook::react {

// The name JavaScript registers the host component under; the two must agree exactly, and
// a mismatch shows up as React rendering nothing with no error at all.
extern const char WebOSTextInputComponentName[] = "WebOSTextInput";

namespace {

// endEditing and submitEditing carry the text and nothing else; change carries a count
// beside it (below), which is what lets a controlled field's stale `text` prop be told
// apart from a deliberate one.
ValueFactory payloadWithText(const std::string &text) {
    return [text](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "text", jsi::String::createFromUtf8(runtime, text));
        return jsi::Value(runtime, payload);
    };
}

}  // namespace

// The one event that carries the count. `eventCount` is the number of changes this view has
// originated, this one included, and JavaScript's only job with it is to hand it straight
// back as `mostRecentEventCount` - see js/TextInput.webos.js and the guard in
// WebOSTextInputView::applyTextInputProps that reads it.
void WebOSTextInputEventEmitter::onChange(const std::string &text, int eventCount) const {
    dispatchEvent("change", [text, eventCount](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "text", jsi::String::createFromUtf8(runtime, text));
        payload.setProperty(runtime, "eventCount", eventCount);
        return jsi::Value(runtime, payload);
    });
}

void WebOSTextInputEventEmitter::onEndEditing(const std::string &text) const {
    dispatchEvent("endEditing", payloadWithText(text));
}

void WebOSTextInputEventEmitter::onSubmitEditing(const std::string &text) const {
    dispatchEvent("submitEditing", payloadWithText(text));
}

// The key as React Native names it: "Enter", "Backspace", or the character that was typed,
// space included. Not a key CODE - an app matching on `e.nativeEvent.key === 'Enter'` is
// the whole reason this event exists, and a number would break every one of them.
void WebOSTextInputEventEmitter::onKeyPress(const std::string &key) const {
    dispatchEvent("keyPress", [key](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "key", jsi::String::createFromUtf8(runtime, key));
        return jsi::Value(runtime, payload);
    });
}

// A range even though a remote can only ever produce a caret, because that is the object
// React Native's own inputs send and what an app destructures out of it. Where there is no
// selection the two ends are equal - see the note on caret_ in WebOSTextInputView.h.
void WebOSTextInputEventEmitter::onSelectionChange(int start, int end) const {
    dispatchEvent("selectionChange", [start, end](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        auto selection = jsi::Object(runtime);
        selection.setProperty(runtime, "start", start);
        selection.setProperty(runtime, "end", end);
        payload.setProperty(runtime, "selection", selection);
        return jsi::Value(runtime, payload);
    });
}

void WebOSTextInputEventEmitter::onContentSizeChange(double width, double height) const {
    dispatchEvent("contentSizeChange", [width, height](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        auto size = jsi::Object(runtime);
        size.setProperty(runtime, "width", width);
        size.setProperty(runtime, "height", height);
        payload.setProperty(runtime, "contentSize", size);
        return jsi::Value(runtime, payload);
    });
}

// How big an input wants to be when nothing has said otherwise.
//
// Measured the same way the text itself is measured - through TextSupport, so that the
// size Yoga is told and the glyphs WebOSTextInputView draws come from one font - and then
// held to Sandstone's own input metrics, which is what makes an unstyled field here look
// like an unstyled field everywhere else on the television.
//
// The placeholder is measured when there is no text, because that is what will be on
// screen, and a field that grows the moment someone types is worse than one that starts
// the right size.
Size WebOSTextInputShadowNode::measureContent(
        const LayoutContext & /*layoutContext*/,
        const LayoutConstraints &layoutConstraints) const {
    namespace defaults = webos::defaults;
    const auto &props = getConcreteProps();

    const QFont font = webos::fontFor(props.textAttributes, defaults::kInputFontSize);
    const QFontMetricsF metrics(font);

    const std::string &shown = props.text.empty() ? props.placeholder : props.text;
    QString text = QString::fromStdString(shown);
    // A masked field is measured in bullets, not in letters. The intrinsic width has to be
    // the width of what will actually be DRAWN - WebOSTextInputView::displayText replaces
    // every character with U+2022 - and a bullet is wider than an `i` and narrower than a
    // `W`, so measuring the value would size the box for a string nobody ever sees.
    if (props.secureTextEntry && !props.text.empty()) {
        text = QString(text.length(), QChar(u'\u2022'));
    }

    // boundingRect rather than advance: an advance is where the NEXT glyph starts, which
    // clips an italic or a script face whose last glyph leans past it.
    const qreal textWidth = text.isEmpty() ? 0 : metrics.boundingRect(text).width();

    // Multiline grows with its lines; a single line is one line however long the text is.
    // `rows` is the web spelling of numberOfLines and React Native's own TextInput accepts
    // both; it wins where it is set, which is what the DOM-flavoured props do everywhere
    // else. Read here from the same place WebOSTextInputView reads it, so that the size Yoga
    // is given and the number of lines actually drawn cannot disagree.
    const int requested = props.rows > 0
                                  ? props.rows
                                  : static_cast<int>(props.paragraphAttributes.maximumNumberOfLines);
    const int lines = props.multiline ? std::max(1, requested) : 1;
    const qreal textHeight = metrics.height() * lines;

    // Sandstone's InputField is 3.5rem tall with .625rem of padding either side, and its
    // height is a floor rather than the answer: a font larger than the default has to
    // still fit. See WebOSDefaults.h for where these come from.
    // A floor of ten characters of this field's own font, so an empty field is still a
    // field. Derived rather than a fixed width: a larger font should get a larger box.
    const qreal minimumWidth =
            metrics.averageCharWidth() * defaults::kInputMinCharacters + 2 * defaults::kInputPaddingX;
    const Float width = static_cast<Float>(
            std::max<qreal>(textWidth + 2 * defaults::kInputPaddingX, minimumWidth));
    const Float height = static_cast<Float>(
            std::max<qreal>(textHeight, defaults::kInputHeight));

    return layoutConstraints.clamp({.width = width, .height = height});
}

}  // namespace facebook::react
