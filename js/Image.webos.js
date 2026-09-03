/**
 * <Image> for webOS.
 *
 * React Native has no cross-platform Image: `Libraries/Image/Image.js` is a one-line
 * `import Image from './Image'`, which resolves to `Image.android.js` or `Image.ios.js` by
 * haste extension. On a platform that supplies neither, that import resolves to the file
 * itself and the export is `undefined` - which React reports, several frames later, as
 * "Element type is invalid ... but got: undefined".
 *
 * So this is written from the pieces the two share. Where they differ, the choice is made
 * per piece and stated, because picking one parent wholesale inherits its assumptions about
 * a renderer this platform does not have:
 *
 *   source normalisation   iOS. `getImageSourcesFromImageProps` is the same function on
 *                          both, but Android then HOISTS the headers out of the first
 *                          source into a separate `headers` prop for ReactImageManager to
 *                          read. The C++ here reads headers from inside each ImageSource
 *                          (ReactCommon .../components/image/conversions.h:77-83), which is
 *                          the iOS shape, and a top-level `headers` prop is not in the view
 *                          config and would be dropped without a word.
 *   intrinsic size         Android. iOS gives an ARRAY of sources no default size at all
 *                          (Image.ios.js:125-127) because its native RCTImageView picks
 *                          among them by scale against the frame it was given - a decision
 *                          that depends on the layout it is meant to inform. Nothing here
 *                          works that way: an array is a set of scales OF ONE PICTURE, so
 *                          every entry describes the same box, and the first entry's size is
 *                          the size whichever of them is drawn will occupy. Without this a
 *                          one-element array lays out 0x0 and draws nothing, while the same
 *                          object passed bare lays out correctly.
 *   load events            iOS. Android gates every event on `shouldNotifyLoadEvents`, a
 *                          prop only its own view config declares; the renderer here emits
 *                          unconditionally (WebOSImageView.cpp:103-109).
 *
 * Everything below the source handling - objectFit, width/height props, alt - is the same
 * in both parents, and is copied from iOS because that is the branch the view config in
 * js/ImageViewNativeComponent.webos.js follows.
 */
import * as React from 'react';

import ImageViewNativeComponent from 'react-native/Libraries/Image/ImageViewNativeComponent';
import resolveAssetSource from 'react-native/Libraries/Image/resolveAssetSource';
import {getImageSourcesFromImageProps} from 'react-native/Libraries/Image/ImageSourceUtils';
import {convertObjectFitToResizeMode} from 'react-native/Libraries/Image/ImageUtils';
import NativeImageLoader from 'react-native/src/private/specs_DEPRECATED/modules/NativeImageLoaderAndroid';
import StyleSheet from 'react-native/Libraries/StyleSheet/StyleSheet';
import flattenStyle from 'react-native/Libraries/StyleSheet/flattenStyle';

const styles = StyleSheet.create({
    base: {
        overflow: 'hidden',
    },
});

// What `getImageSourcesFromImageProps` returns when nothing named an image at all. Same
// shape as a resolved source so the code below need not branch on null.
const EMPTY_SOURCE = {uri: undefined, width: undefined, height: undefined};

// One warning per process, not per render: a list of a hundred posters would otherwise
// print a hundred identical lines and bury whatever came next.
let warnedPartialLoad = false;

const Image = React.forwardRef((props, forwardedRef) => {
    const {
        // Every spelling of "which image". `source` was the only one read before, which is
        // why `src`, `srcSet` and an array all rendered an empty box: they fell into `rest`
        // and were passed to a native component with no field for them, and a prop missing
        // from validAttributes is dropped in silence.
        source,
        src,
        srcSet,
        crossOrigin,
        referrerPolicy,
        // Layout as props rather than style - the web spelling, supported since 0.71.
        // Pulled out of `rest` because they are not native props: they become style below.
        width,
        height,
        style,
        resizeMode,
        alt,
        children,
        'aria-label': ariaLabel,
        accessibilityLabel,
        accessible,
        ...rest
    } = props;

    if (children != null) {
        // Same as both parents. Loud on purpose: <Image> has no way to draw children, and
        // silently dropping them is how an app ends up with an invisible label.
        throw new Error(
            'The <Image> component cannot contain children. If you want to render content ' +
            'on top of the image, consider using the <ImageBackground> component or ' +
            'absolute positioning.',
        );
    }

    if (__DEV__ && !warnedPartialLoad && props.onPartialLoad != null) {
        warnedPartialLoad = true;
        // Declared in the view config because React Native declares it, and never emitted:
        // progressive decode means handing over an image built from part of the bytes, and
        // QImage::loadFromData decodes all or nothing. Saying so beats waiting for a
        // callback that cannot arrive. onProgress, next to it, IS emitted - for remote
        // images, from platform/ImageLoader.cpp.
        console.warn(
            '<Image onPartialLoad> is never called on webOS: images are decoded in one ' +
            'pass, so there is no partial result to report. Use onLoad.',
        );
    }

    // require('./logo.png') is a number until resolveAssetSource turns it into a uri and,
    // for a static asset, the size it was authored at. `getImageSourcesFromImageProps` does
    // that AND understands src/srcSet/crossOrigin/referrerPolicy and array sources, all
    // normalised to the one shape - which is the whole of issue #24's headline bug.
    const resolved =
        getImageSourcesFromImageProps({
            source,
            src,
            srcSet,
            crossOrigin,
            referrerPolicy,
            width,
            height,
        }) ?? EMPTY_SOURCE;

    const list = Array.isArray(resolved) ? resolved : [resolved];
    // An entry with no uri is not a source; sending one would make the renderer ask for the
    // empty string. Kept separate from `list` so the size below can still come from a
    // source that named a size but no image.
    const usable = list.filter(
        entry => entry != null && entry.uri != null && entry.uri !== '',
    );
    const first = usable[0] ?? list[0];

    if (__DEV__ && list.some(entry => entry != null && entry.uri === '')) {
        console.warn('source.uri should not be an empty string');
    }

    // The size the image was authored at becomes the default layout, which is what lets
    // <Image source={require(...)} /> have dimensions without the app stating them. The
    // width/height PROPS are the fallback for a source that carries no size - the same
    // order Android uses (Image.android.js:223).
    const intrinsic = {
        width: first?.width ?? width,
        height: first?.height ?? height,
    };
    const flattened = flattenStyle([intrinsic, styles.base, style]);

    // objectFit is the web spelling and lives in the STYLE; resizeMode is React Native's
    // and is a prop. objectFit wins where both are given, as on both parents.
    const objectFit = convertObjectFitToResizeMode(flattened?.objectFit);

    return (
        <ImageViewNativeComponent
            {...rest}
            ref={forwardedRef}
            // alt is the web spelling of accessibilityLabel, and an image with alt text is
            // by definition something to announce.
            accessible={alt != null ? true : accessible}
            accessibilityLabel={ariaLabel ?? accessibilityLabel ?? alt}
            style={flattened}
            // The C++ ImageProps parses `source` as a list, whichever form JavaScript sent.
            // <Image /> with no source at all therefore mounts an image view that asks for
            // nothing, rather than one asking for "".
            source={usable}
            resizeMode={objectFit || resizeMode || flattened?.resizeMode || 'cover'}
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

// Android's shape (Image.android.js:34-109), not iOS's - iOS has no requestId/abort
// concept for a prefetch at all, and the native spec here is NativeImageLoaderAndroidCxxSpec
// (platform/CoreModules.h:252), which does.
//
// A counter, not a hash: Image.abortPrefetch just needs to name ONE specific in-flight
// request, and the native side (platform/ImageLoader.cpp, ImageLoader::trackPrefetch)
// only ever looks it up by exact value. Starts at 1, matching Image.android.js - 0 was
// what every prefetch call sent before this existed, and nothing native ever read it.
let _prefetchRequestId = 0;

Image.prefetch = (uri, callback) => {
    const requestId = ++_prefetchRequestId;
    if (callback) {
        callback(requestId);
    }
    return NativeImageLoader.prefetchImage(uri, requestId);
};

Image.abortPrefetch = requestId => NativeImageLoader.abortRequest(requestId);
Image.queryCache = uris => NativeImageLoader.queryCache(uris);

export default Image;
