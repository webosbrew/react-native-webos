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
