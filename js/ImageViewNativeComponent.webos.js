/**
 * <Image>'s native component, with the view config this platform actually needs.
 *
 * React Native builds this config in two branches, android and everything-else, and picks
 * by Platform.OS - so webos gets the iOS one. That branch is close to right here, and it is
 * wrong in exactly two places, both of which are props the C++ renderer reads and the
 * config does not declare. A prop missing from validAttributes is dropped silently on its
 * way to C++; nothing warns, and the feature simply does not work.
 *
 *   fadeDuration           ImageProps.h defaults it to 300, so the fade runs whether or not
 *                          anyone asked for it. Declaring it is what lets an app choose a
 *                          duration, or pass 0 and have images appear at once. Without this
 *                          the fade was mandatory - see platform/WebOSImageView.cpp.
 *   loadingIndicatorSource what to show while the real image loads. Note the spelling: the
 *                          android branch calls it loadingIndicatorSrc, and C++ parses
 *                          "loadingIndicatorSource" (ImageProps.cpp:163), so the android
 *                          name would have been dropped just as quietly.
 *
 * Two props are deliberately absent, and this is the file that would declare them:
 *
 *   overlayColor           Android composites a rounded image OVER a solid colour instead
 *                          of cutting the corners out of it, because its image pipeline
 *                          cannot mask. This renderer masks for real - the rounded corner
 *                          is a shape in the material, see WebOSImageView.cpp's setSelfMask
 *                          - so there is nothing for overlayColor to fix and declaring it
 *                          would promise a composite that never happens. An app wanting a
 *                          colour behind a translucent image sets backgroundColor.
 *   shouldNotifyLoadEvents Android's gate on whether load events are dispatched at all.
 *                          This platform emits them unconditionally, as the iOS branch
 *                          expects (WebOSImageView.cpp, imageEmitter()).
 *
 * onPartialLoad IS declared, because React Native declares it and an app may pass it, but
 * nothing emits it: a partial load means handing over an image decoded from part of the
 * bytes, and QImage::loadFromData decodes all or nothing. js/Image.webos.js warns under
 * __DEV__ when an app passes one, rather than leaving it waiting for a call that cannot
 * come. onProgress next to it is real - platform/ImageLoader.cpp reports the transfer.
 *
 * The rest is React Native's non-android branch as of 0.86.3, copied rather than imported
 * because metro-config points this module name here - importing the original would resolve
 * back to this file, and registering RCTImageView twice throws. If a React Native upgrade
 * changes that branch, this is the file to reconcile it with.
 */
import {colorAttribute} from 'react-native/Libraries/Components/View/ReactNativeStyleAttributes';
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import {ConditionallyIgnoredEventHandlers} from 'react-native/Libraries/NativeComponent/ViewConfigIgnore';

export const __INTERNAL_VIEW_CONFIG = {
    uiViewClassName: 'RCTImageView',
    bubblingEventTypes: {},
    directEventTypes: {
        topLoadStart: {registrationName: 'onLoadStart'},
        topProgress: {registrationName: 'onProgress'},
        topError: {registrationName: 'onError'},
        topPartialLoad: {registrationName: 'onPartialLoad'},
        topLoad: {registrationName: 'onLoad'},
        topLoadEnd: {registrationName: 'onLoadEnd'},
    },
    validAttributes: {
        blurRadius: true,
        capInsets: {
            diff: require('react-native/Libraries/Utilities/differ/insetsDiffer').default,
        },
        defaultSource: {
            process: require('react-native/Libraries/Image/resolveAssetSource').default,
        },
        internal_analyticTag: true,
        resizeMode: true,
        source: true,
        tintColor: colorAttribute,

        // The two this file exists for.
        fadeDuration: true,
        loadingIndicatorSource: {
            process: require('react-native/Libraries/Image/resolveAssetSource').default,
        },

        ...ConditionallyIgnoredEventHandlers({
            onLoadStart: true,
            onLoad: true,
            onLoadEnd: true,
            onProgress: true,
            onError: true,
            onPartialLoad: true,
        }),
    },
};

const ImageViewNativeComponent = NativeComponentRegistry.get(
    'RCTImageView',
    () => __INTERNAL_VIEW_CONFIG,
);

export default ImageViewNativeComponent;
