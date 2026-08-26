#include "VideoComponent.h"

#include <react/renderer/core/ValueFactory.h>
#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

// The name JavaScript registers the host component under; the two must agree exactly, and
// a mismatch shows up as React rendering nothing with no error at all.
extern const char WebOSVideoComponentName[] = "WebOSVideo";

WebOSVideoProps::WebOSVideoProps(const PropsParserContext &context,
                                 const WebOSVideoProps &sourceProps, const RawProps &rawProps)
    : ViewProps(context, sourceProps, rawProps),
      source(convertRawProp(context, rawProps, "source", sourceProps.source, std::string{})),
      paused(convertRawProp(context, rawProps, "paused", sourceProps.paused, false)),
      repeat(convertRawProp(context, rawProps, "repeat", sourceProps.repeat, false)),
      volume(convertRawProp(context, rawProps, "volume", sourceProps.volume, 1.0f)),
      muted(convertRawProp(context, rawProps, "muted", sourceProps.muted, false)),
      resizeMode(convertRawProp(context, rawProps, "resizeMode", sourceProps.resizeMode,
                                std::string{"contain"})) {}

void WebOSVideoEventEmitter::onLoad(double durationSeconds, int width, int height) const {
    dispatchEvent("load", [durationSeconds, width, height](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "duration", durationSeconds);
        auto size = jsi::Object(runtime);
        size.setProperty(runtime, "width", width);
        size.setProperty(runtime, "height", height);
        payload.setProperty(runtime, "naturalSize", size);
        return jsi::Value(runtime, payload);
    });
}

void WebOSVideoEventEmitter::onProgress(double currentSeconds, double durationSeconds) const {
    dispatchEvent("progress", [currentSeconds, durationSeconds](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "currentTime", currentSeconds);
        payload.setProperty(runtime, "seekableDuration", durationSeconds);
        return jsi::Value(runtime, payload);
    });
}

void WebOSVideoEventEmitter::onEnd() const {
    dispatchEvent("end", [](jsi::Runtime &runtime) { return jsi::Value(jsi::Object(runtime)); });
}

void WebOSVideoEventEmitter::onError(const std::string &message) const {
    dispatchEvent("error", [message](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "error", jsi::String::createFromUtf8(runtime, message));
        return jsi::Value(runtime, payload);
    });
}

void WebOSVideoEventEmitter::onBuffer(bool buffering) const {
    dispatchEvent("buffer", [buffering](jsi::Runtime &runtime) {
        auto payload = jsi::Object(runtime);
        payload.setProperty(runtime, "isBuffering", buffering);
        return jsi::Value(runtime, payload);
    });
}

}  // namespace facebook::react
