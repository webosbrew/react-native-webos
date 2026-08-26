/*
 * <Video> as a component this platform defines for itself.
 *
 * React Native has no video component at all - react-native-video is a community package,
 * and every platform behind it is native. So webOS declares its own, "WebOSVideo", with the
 * props an app actually sets and nothing else.
 *
 * The shape is unusual and worth stating plainly: this component draws nothing. The picture
 * is decoded into a hardware plane the compositor puts *behind* the app's surface, and the
 * only thing the item contributes is a rectangle saying where the plane belongs and a hole
 * punched through itself so it can be seen. Everything about layout, focus and z-order goes
 * on working, because as far as Fabric is concerned this is a view like any other.
 *
 * js/Video.webos.js is the other half.
 */
#pragma once

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/components/view/ViewEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/PropsParserContext.h>

#include <string>

namespace facebook::react {

extern const char WebOSVideoComponentName[];

class WebOSVideoProps final : public ViewProps {
public:
    WebOSVideoProps() = default;
    WebOSVideoProps(const PropsParserContext &context, const WebOSVideoProps &sourceProps,
                    const RawProps &rawProps);

    // What to play. Everything the pipeline needs is a URI it can fetch itself - the media
    // pipeline does demux, decode and audio - so an app hands over an address rather than a
    // stream.
    std::string source;
    bool paused{false};
    // Restarts when it ends, without a round trip through JavaScript.
    bool repeat{false};
    // 0 to 1, as every other volume in React Native is.
    float volume{1.0f};
    bool muted{false};
    // "contain" or "cover". A television is 16:9 and most video is not, so this decides
    // whether the picture is letterboxed or cropped.
    std::string resizeMode{"contain"};
};

class WebOSVideoEventEmitter : public ViewEventEmitter {
public:
    using ViewEventEmitter::ViewEventEmitter;

    // Duration and the picture's own size, once the decoder knows them - which is not when
    // the app asked, and is why an app cannot lay out against them beforehand.
    void onLoad(double durationSeconds, int width, int height) const;
    void onProgress(double currentSeconds, double durationSeconds) const;
    void onEnd() const;
    void onError(const std::string &message) const;
    // Whether the pipeline is waiting for data. On a television with a slow connection this
    // is the difference between a spinner and a picture that appears to have frozen.
    void onBuffer(bool buffering) const;
};

using WebOSVideoShadowNode =
        ConcreteViewShadowNode<WebOSVideoComponentName, WebOSVideoProps, WebOSVideoEventEmitter>;

using WebOSVideoComponentDescriptor = ConcreteComponentDescriptor<WebOSVideoShadowNode>;

}  // namespace facebook::react
