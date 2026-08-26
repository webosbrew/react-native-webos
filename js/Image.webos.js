/**
 * <Image> for webOS.
 *
 * React Native has no cross-platform Image: `Libraries/Image/Image.js` is a one-line
 * `import Image from './Image'`, which resolves to `Image.android.js` or `Image.ios.js` by
 * haste extension. On a platform that supplies neither, that import resolves to the file
 * itself and the export is `undefined` - which React reports, several frames later, as
 * "Element type is invalid ... but got: undefined".
 *
 * The two platform implementations are mostly about things this platform does not have -
 * iOS's tintColor and image cache, Android's load-event plumbing and drawable resources -
 * so this is written from the pieces that are shared, rather than by re-exporting one of
 * them. `ImageViewNativeComponent` is itself cross-platform, and the C++ side reads
 * exactly two props: `source` (an array of ImageSources) and `resizeMode`.
 */
import * as React from 'react';

import ImageViewNativeComponent from 'react-native/Libraries/Image/ImageViewNativeComponent';
import resolveAssetSource from 'react-native/Libraries/Image/resolveAssetSource';
import NativeImageLoader from 'react-native/src/private/specs_DEPRECATED/modules/NativeImageLoaderAndroid';
import StyleSheet from 'react-native/Libraries/StyleSheet/StyleSheet';
import flattenStyle from 'react-native/Libraries/StyleSheet/flattenStyle';

const styles = StyleSheet.create({
    base: {
        overflow: 'hidden',
    },
});

const Image = React.forwardRef((props, forwardedRef) => {
    const {source, style, resizeMode, ...rest} = props;

    // require('./logo.png') is a number until resolveAssetSource turns it into a uri and,
    // for a static asset, the size it was authored at. That size becomes the default
    // layout, which is what lets <Image source={require(...)} /> have dimensions without
    // the app stating them.
    const resolved = resolveAssetSource(source) ?? {uri: undefined};
    const flattened = flattenStyle([
        resolved.width != null && resolved.height != null
            ? {width: resolved.width, height: resolved.height}
            : null,
        styles.base,
        style,
    ]);

    return (
        <ImageViewNativeComponent
            {...rest}
            ref={forwardedRef}
            style={flattened}
            // The C++ ImageProps parses `source` as a list, whichever form JavaScript sent.
            source={resolved.uri != null ? [resolved] : []}
            resizeMode={resizeMode ?? flattened?.resizeMode ?? 'cover'}
        />
    );
});

Image.displayName = 'Image';
Image.resolveAssetSource = resolveAssetSource;

// These ask the platform to fetch and decode an image without displaying it, off the thread
// that draws - which is what platform/ImageLoader.cpp already does for <Image> itself. The
// ImageLoader TurboModule is the same decoder behind a promise; getSize resolves with the
// dimensions the decoder found, and prefetch warms the same cache a later <Image> reads.
//
// RNTester found these still rejecting long after the module existed, which is a good
// argument for running somebody else's test suite.
Image.getSize = (uri, success, failure) => {
    const size = NativeImageLoader.getSize(uri);
    if (success) {
        size.then(({width, height}) => success(width, height), failure);
        return undefined;
    }
    return size;
};

Image.getSizeWithHeaders = (uri, headers, success, failure) => {
    const size = NativeImageLoader.getSizeWithHeaders(uri, headers);
    if (success) {
        size.then(({width, height}) => success(width, height), failure);
        return undefined;
    }
    return size;
};

Image.prefetch = uri => NativeImageLoader.prefetchImage(uri, 0);
Image.queryCache = uris => NativeImageLoader.queryCache(uris);

export default Image;
