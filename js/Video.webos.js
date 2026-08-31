/**
 * <Video> for webOS.
 *
 * React Native has no video component - react-native-video is a community package and every
 * platform behind it is native code - so this is the platform's own, with the props that
 * package taught everyone to expect. An app writes what it would write anywhere:
 *
 *     import Video from '@webosbrew/react-native-webos/js/Video.webos';
 *
 * or, since metro-config.js redirects the package name here, simply
 *
 *     import Video from 'react-native-video';
 *
 * THE REF works the way react-native-video's does:
 *
 *     const player = useRef(null);
 *     <Video ref={player} ... />
 *     player.current.seek(30);   // seconds, fractional
 *     player.current.pause();
 *     player.current.resume();
 *
 * These are COMMANDS rather than props, because that is what they are: "go to 30 seconds" is
 * an event, and expressing it as a prop means inventing a token to change so the same seek
 * can be asked for twice.
 *
 * WHAT IS NOT HERE, stated because a missing prop on this platform is SILENT - anything not
 * in validAttributes below is dropped on the way to C++, so an app gets no error and no
 * behaviour. Against react-native-video v6: rate, poster, controls, playInBackground,
 * selectedAudioTrack, selectedTextTrack, onLoadStart, onSeek, onReadyForDisplay and
 * onPlaybackStateChanged do not exist. What is here is what the television's pipeline is
 * already driven by.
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
 *
 * One television cannot play anything at all: webOS 1 ships no Qt Multimedia, so the native
 * component is not in that build. A bundle is built once and runs on every set, so this is
 * a run-time question - the native side answers it through __webosCapabilities, and what
 * happens here is that the view still occupies its place in the layout and onError is
 * called once, which is the same shape as a source that will not play.
 */
import * as React from 'react';
import View from 'react-native/Libraries/Components/View/View';
import * as NativeComponentRegistry from 'react-native/Libraries/NativeComponent/NativeComponentRegistry';
import ReactNativeStyleAttributes from 'react-native/Libraries/Components/View/ReactNativeStyleAttributes';
import {dispatchCommand} from 'react-native/Libraries/ReactNative/RendererProxy';

// Absent only on webOS 1. Defaulting to true keeps every other host - including a bundle
// run against a native side too old to publish this - behaving exactly as before.
const HAS_VIDEO = global.__webosCapabilities?.video !== false;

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

export default React.forwardRef(function Video({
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
}, ref) {
    const nativeRef = React.useRef(null);

    // The commands go to the native view through the same route TVFocusGuideView's
    // setDestinations takes. They reach C++ only because view commands were plumbed at all -
    // ReactHost::schedulerDidDispatchCommand used to be an empty override, so every
    // Commands.* call in every component was dropped in silence.
    const send = React.useCallback((name, args) => {
        if (nativeRef.current) {
            dispatchCommand(nativeRef.current, name, args);
        }
    }, []);
    React.useImperativeHandle(ref, () => ({
        seek: seconds => send('seek', [Number(seconds) || 0]),
        pause: () => send('pause', []),
        resume: () => send('resume', []),
    }), [send]);

    // Accept both `{uri}` and a bare string, because both are written in the wild.
    const uri = typeof source === 'string' ? source : source?.uri;

    // Reported once per mount, not once per render, and after the view has laid out - an
    // app that swaps in its own message on error gets the same sequence it would get from
    // a file that turns out to be unplayable.
    React.useEffect(() => {
        if (!HAS_VIDEO && onError) {
            onError({error: 'no video support on this webOS version'});
        }
    }, [onError]);

    if (!HAS_VIDEO) {
        return <View style={style} {...rest} />;
    }


    return (
        <NativeVideo
            ref={nativeRef}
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
});
