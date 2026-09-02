/*
 * The parsing half of the header beside this one, modelled on
 * platform/reactnative/.../HostPlatformViewProps.cpp - every field parsed twice, once in the
 * constructor and once in setProp, because Fabric reaches props by either route depending on
 * the C++ props-iterator feature flag. A field parsed in only one of the two arrives on some
 * builds and not others, which is the worst shape a bug can have.
 */
#include "WebOSTextInputProps.h"

#include <react/renderer/core/PropsMacros.h>
#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

WebOSTextInputProps::WebOSTextInputProps(const PropsParserContext &context,
                                         const WebOSTextInputProps &sourceProps,
                                         const RawProps &rawProps)
    : BaseTextInputProps(context, sourceProps, rawProps),
      secureTextEntry(convertRawProp(context, rawProps, "secureTextEntry",
                                     sourceProps.secureTextEntry, false)),
      keyboardType(convertRawProp(context, rawProps, "keyboardType", sourceProps.keyboardType, {})),
      inputMode(convertRawProp(context, rawProps, "inputMode", sourceProps.inputMode, {})),
      returnKeyType(
              convertRawProp(context, rawProps, "returnKeyType", sourceProps.returnKeyType, {})),
      enterKeyHint(convertRawProp(context, rawProps, "enterKeyHint", sourceProps.enterKeyHint, {})),
      autoCorrect(convertRawProp(context, rawProps, "autoCorrect", sourceProps.autoCorrect, true)),
      spellCheck(convertRawProp(context, rawProps, "spellCheck", sourceProps.spellCheck, true)),
      caretHidden(convertRawProp(context, rawProps, "caretHidden", sourceProps.caretHidden, false)),
      selectTextOnFocus(convertRawProp(context, rawProps, "selectTextOnFocus",
                                       sourceProps.selectTextOnFocus, false)),
      clearTextOnFocus(convertRawProp(context, rawProps, "clearTextOnFocus",
                                      sourceProps.clearTextOnFocus, false)),
      showSoftInputOnFocus(convertRawProp(context, rawProps, "showSoftInputOnFocus",
                                          sourceProps.showSoftInputOnFocus, true)),
      enablesReturnKeyAutomatically(convertRawProp(context, rawProps,
                                                   "enablesReturnKeyAutomatically",
                                                   sourceProps.enablesReturnKeyAutomatically,
                                                   false)),
      rows(convertRawProp(context, rawProps, "rows", sourceProps.rows, 0)),
      autoComplete(convertRawProp(context, rawProps, "autoComplete", sourceProps.autoComplete, {})),
      textContentType(convertRawProp(context, rawProps, "textContentType",
                                     sourceProps.textContentType, {})),
      importantForAutofill(convertRawProp(context, rawProps, "importantForAutofill",
                                          sourceProps.importantForAutofill, {})),
      contextMenuHidden(convertRawProp(context, rawProps, "contextMenuHidden",
                                       sourceProps.contextMenuHidden, false)),
      clearButtonMode(
              convertRawProp(context, rawProps, "clearButtonMode", sourceProps.clearButtonMode, {})),
      keyboardAppearance(convertRawProp(context, rawProps, "keyboardAppearance",
                                        sourceProps.keyboardAppearance, {})),
      inputAccessoryViewID(convertRawProp(context, rawProps, "inputAccessoryViewID",
                                          sourceProps.inputAccessoryViewID, {})) {}

void WebOSTextInputProps::setProp(const PropsParserContext &context, RawPropsPropNameHash hash,
                                  const char *propName, const RawValue &value) {
    BaseTextInputProps::setProp(context, hash, propName, value);

    static auto defaults = WebOSTextInputProps{};

    switch (hash) {
        RAW_SET_PROP_SWITCH_CASE_BASIC(secureTextEntry);
        RAW_SET_PROP_SWITCH_CASE_BASIC(keyboardType);
        RAW_SET_PROP_SWITCH_CASE_BASIC(inputMode);
        RAW_SET_PROP_SWITCH_CASE_BASIC(returnKeyType);
        RAW_SET_PROP_SWITCH_CASE_BASIC(enterKeyHint);
        RAW_SET_PROP_SWITCH_CASE_BASIC(autoCorrect);
        RAW_SET_PROP_SWITCH_CASE_BASIC(spellCheck);
        RAW_SET_PROP_SWITCH_CASE_BASIC(caretHidden);
        RAW_SET_PROP_SWITCH_CASE_BASIC(selectTextOnFocus);
        RAW_SET_PROP_SWITCH_CASE_BASIC(clearTextOnFocus);
        RAW_SET_PROP_SWITCH_CASE_BASIC(showSoftInputOnFocus);
        RAW_SET_PROP_SWITCH_CASE_BASIC(enablesReturnKeyAutomatically);
        RAW_SET_PROP_SWITCH_CASE_BASIC(rows);
        RAW_SET_PROP_SWITCH_CASE_BASIC(autoComplete);
        RAW_SET_PROP_SWITCH_CASE_BASIC(textContentType);
        RAW_SET_PROP_SWITCH_CASE_BASIC(importantForAutofill);
        RAW_SET_PROP_SWITCH_CASE_BASIC(contextMenuHidden);
        RAW_SET_PROP_SWITCH_CASE_BASIC(clearButtonMode);
        RAW_SET_PROP_SWITCH_CASE_BASIC(keyboardAppearance);
        RAW_SET_PROP_SWITCH_CASE_BASIC(inputAccessoryViewID);
    }
}

}  // namespace facebook::react
