/**
 * <Video> for webOS.
 *
 * React Native has no video component - react-native-video is a community package and every
 * platform behind it is native code - so this is the platform's own, with the props that
 * package taught everyone to expect. An app writes what it would write anywhere:
 *
 *     import Video from '@webosbrew/react-native-webos/js/Video.webos';
 *
 *     <Video source={{uri}} style={{width: 1280, height: 720}} resizeMode="contain"
 *            onLoad={({duration}) => ...} onEnd={...} />
 *
 * Nothing is drawn here and nothing is drawn in C++ either. The picture is decoded into a
 * hardware plane the compositor puts behind the app, and platform/WebOSVideoView.cpp does
 * two things: it keeps that plane lined up with wherever this view lands in layout, and it
 * asks for a hole to be punched through the app's own surface so the plane can be seen.
 * Which means <Video> lays out, scrolls, animates and takes focus like any other view, and
 * 4K playback costs the app's renderer nothing at all.
 *
 * `source` is a URI, because the pipeline fetches and demuxes it itself. Local files work
 * with a file:// address; a bundled asset does not, because there is no asset server here.
 */
import * as React from 'react';
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import ReactNativeStyleAttributes from 'react-native/Libraries/Components/View/ReactNativeStyleAttributes';

// The name has to match platform/VideoComponent.cpp exactly, and the config has to be
// supplied here: js/setup.js tells React Native that view configs are static, so nothing
// asks the native side what this component's props are. A missing entry in validAttributes
// is silent - the prop is dropped on the way to C++ and the video simply never starts.
const NativeVideo = NativeComponentRegistry.get('WebOSVideo', () => ({
    uiViewClassName: 'WebOSVideo',
    bubblingEventTypes: {},
    directEventTypes: {
        topLoad: {registrationName: 'onLoad'},
        topProgress: {registrationName: 'onProgress'},
        topEnd: {registrationName: 'onEnd'},
        topError: {registrationName: 'onError'},
        topBuffer: {registrationName: 'onBuffer'},
    },
    validAttributes: {
        style: ReactNativeStyleAttributes,
        source: true,
        paused: true,
        repeat: true,
        volume: true,
        muted: true,
        resizeMode: true,
        onLoad: true,
        onProgress: true,
        onEnd: true,
        onError: true,
        onBuffer: true,
    },
}));

export default function Video({
    source,
    paused = false,
    repeat = false,
    volume = 1,
    muted = false,
    resizeMode = 'contain',
    onLoad,
    onProgress,
    onEnd,
    onError,
    onBuffer,
    style,
    ...rest
}) {
    // Accept both `{uri}` and a bare string, because both are written in the wild.
    const uri = typeof source === 'string' ? source : source?.uri;

    return (
        <NativeVideo
            source={uri ?? ''}
            paused={paused}
            repeat={repeat}
            volume={volume}
            muted={muted}
            resizeMode={resizeMode}
            onLoad={onLoad ? event => onLoad(event.nativeEvent) : undefined}
            onProgress={onProgress ? event => onProgress(event.nativeEvent) : undefined}
            onEnd={onEnd ? () => onEnd() : undefined}
            onError={onError ? event => onError(event.nativeEvent) : undefined}
            onBuffer={onBuffer ? event => onBuffer(event.nativeEvent) : undefined}
            style={style}
            {...rest}
        />
    );
}
