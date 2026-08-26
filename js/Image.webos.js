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

// Both of these ask the platform to fetch and decode an image before it is displayed, off
// the thread that draws. That machinery does not exist yet, so they reject rather than
// quietly never settling.
Image.getSize = () => Promise.reject(new Error('Image.getSize is not implemented on webOS'));
Image.prefetch = () => Promise.reject(new Error('Image.prefetch is not implemented on webOS'));
Image.queryCache = () => Promise.resolve({});

export default Image;
