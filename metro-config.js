// The Metro half of the webos platform, for the apps that use it.
//
// An out-of-tree platform is two things to Metro: `platforms`, which makes `.webos.js`
// files win over neutral ones and `--platform webos` mean anything at all, and a
// `resolveRequest` that answers for the per-platform modules React Native imports by
// relative path. `Libraries/Utilities/Platform.js` does `import Platform from './Platform'`,
// which for android resolves to Platform.android.js sitting next to it - and for webos
// would resolve to itself, leaving Platform undefined. Redirecting the request is how an
// out-of-tree platform fills that in without patching React Native.
//
// This is published rather than kept in this repository's own metro.config.js because it
// is knowledge about the platform, not about any project using it. An app writes:
//
//     const {getDefaultConfig} = require('@react-native/metro-config');
//     const {withWebOS} = require('@webosbrew/react-native-webos/metro-config');
//     module.exports = withWebOS(getDefaultConfig(__dirname));
//
const path = require('path');
const {warnAboutReactNativeInstall} = require('./scripts/check-react-native-install');

// React Native module path (as imported) -> our implementation.
const PLATFORM_MODULES = {
    'Libraries/Utilities/Platform': path.join(__dirname, 'js', 'Platform.webos.js'),
    'Libraries/NativeComponent/BaseViewConfig': path.join(
        __dirname, 'js', 'BaseViewConfig.webos.js'),
    // Same shape again: Image.js is `import Image from './Image'`, and without a
    // .webos.js beside it that resolves to itself. The export is then undefined, which
    // React reports much later as "Element type is invalid ... but got: undefined".
    'Libraries/Image/Image': path.join(__dirname, 'js', 'Image.webos.js'),
    // And the native component beneath it, whose view config React Native picks by
    // Platform.OS - so webos gets the iOS branch, which does not declare fadeDuration or
    // loadingIndicatorSource. Both are read by the C++ renderer, and a prop missing from
    // validAttributes is dropped in silence.
    'Libraries/Image/ImageViewNativeComponent': path.join(
        __dirname, 'js', 'ImageViewNativeComponent.webos.js'),
    // And again for the networking layer, which XMLHttpRequest - and so fetch - calls.
    'Libraries/Network/RCTNetworking': path.join(__dirname, 'js', 'RCTNetworking.webos.js'),
    // TextInput is not a self-import like the others - it branches on Platform.OS inside
    // and leaves its native component undefined for anything that is not android or ios,
    // so the whole component is replaced rather than a module beneath it.
    'Libraries/Components/TextInput/TextInput': path.join(__dirname, 'js', 'TextInput.webos.js'),
    // And the module that decides which field is focused, which is a different kind of gap:
    // it resolves perfectly well, it just does nothing. focusTextInput and blurTextInput
    // are if-ios / else-if-android with no third case, so on webos neither branch runs and
    // no command reaches native - and Keyboard.dismiss() is nothing but blurTextInput of
    // the focused input, so LG's on-screen keyboard could not be dismissed by an app at all
    // (#28). Same shape as legacySendAccessibilityEvent below and as #17. Redirected rather
    // than patched because the commands React Native would dispatch come from the Android
    // and iOS native components, neither of which exists in this renderer.
    'Libraries/Components/TextInput/TextInputState': path.join(
        __dirname, 'js', 'TextInputState.webos.js'),
    // Alert.alert does nothing at all off iOS and Android - Alert.js branches on
    // Platform.OS and falls off the end - so an app reporting a failure reports it to
    // nobody, silently. js/Alert.webos.js says why the dialog is React rather than the
    // television's own.
    'Libraries/Alert/Alert': path.join(__dirname, 'js', 'Alert.webos.js'),
    // Neither has a cross-platform native view: ReactCommon carries an androidswitch and
    // an iosswitch and nothing else, and ActivityIndicator covers UIActivityIndicatorView
    // and Android's ProgressBar. Both are drawn here out of <View> and <Animated.View>,
    // which on a television is better than binding either would have been - a switch is
    // focused and pressed rather than dragged, and it has to show a focus ring.
    'Libraries/Components/Switch/Switch': path.join(__dirname, 'js', 'Switch.webos.js'),
    // React Native's Button renders as bare blue text on anything that is not Android -
    // iOS's look, inherited rather than chosen, and close to invisible on a television.
    'Libraries/Components/Button': path.join(__dirname, 'js', 'Button.webos.js'),
    // React Native ships legacySendAccessibilityEvent only for Android and iOS, and its
    // generic version throws - so AccessibilityInfo.setAccessibilityFocus, which is how an
    // app moves the highlight here, would fail with "undefined is not a function".
    'Libraries/Components/AccessibilityInfo/legacySendAccessibilityEvent': path.join(
        __dirname, 'js', 'legacySendAccessibilityEvent.webos.js'),
    // And the module above it, which is issue #17 itself. AccessibilityInfo.js resolves
    // fine and asks the wrong question: every one of its ten queries is if-android /
    // else-the-iOS-module, so webos takes the else and rejects against a UIKit module that
    // cannot exist here, while announceForAccessibility ends at an optional chain on null
    // and returns as though it worked. The native module those calls should reach -
    // NativeAccessibilityInfoCxxSpec in platform/CoreModules.h - has been registered and
    // answering honestly since focus was written; nothing in JavaScript could reach it.
    'Libraries/Components/AccessibilityInfo/AccessibilityInfo': path.join(
        __dirname, 'js', 'AccessibilityInfo.webos.js'),
    // react-native-tvos keeps the remote's API at these two paths. Stock React Native has
    // neither, so an app ported from a TV fork resolves nothing and gets undefined; this
    // answers for both - and it answers for the named exports too, which an earlier version
    // of this comment said it could not. index.js's `useTVEventHandler` getter requires
    // Libraries/Components/TV/useTVEventHandler, that module imports './TVEventHandler'
    // relative to itself, and the resolver below matches the relative form - so redirecting
    // the path is enough, and `import {useTVEventHandler} from 'react-native'` works without
    // intercepting React Native's entry point. examples/conformance/behaviour imports it
    // that way and checks that keys arrive.
    'Libraries/Components/AppleTV/TVEventHandler': path.join(
        __dirname, 'js', 'TVEventHandler.webos.js'),
    'Libraries/Components/TV/TVEventHandler': path.join(
        __dirname, 'js', 'TVEventHandler.webos.js'),
    'Libraries/Components/ActivityIndicator/ActivityIndicator': path.join(
        __dirname, 'js', 'ActivityIndicator.webos.js'),
    // Back, which on a television is not an optional convenience: react-navigation calls
    // BackHandler.addEventListener the moment a navigator mounts, and without this the
    // module resolves to undefined and that call throws before anything renders.
    'Libraries/Utilities/BackHandler': path.join(__dirname, 'js', 'BackHandler.webos.js'),
    // Development only, and therefore easy to miss: setUpReactDevTools imports this
    // unconditionally under __DEV__, so a production bundle builds and a dev bundle does
    // not resolve.
    'src/private/devsupport/rndevtools/ReactDevToolsSettingsManager': path.join(
        __dirname, 'js', 'ReactDevToolsSettingsManager.webos.js'),
};

// Packages outside React Native that a platform has to answer for. Keyed by the exact
// module name an app imports, because these are bare specifiers rather than paths inside
// React Native, and matching them by suffix would catch every file in the package.
const PLATFORM_PACKAGES = {
    // react-navigation's JavaScript stack degrades to plain <View> when this is absent -
    // views/Screens.js wraps the require in a try/catch. But Metro resolves imports while
    // building the bundle, not while running it, and the package's Android- and
    // Apple-only files fail to resolve for webos long before that catch could run.
    'react-native-screens': path.join(__dirname, 'js', 'react-native-screens.webos.js'),
    // @react-navigation/elements calls useSafeAreaInsets from its header, so a navigator
    // does not mount without this. On a television the insets really are zero - see the
    // shim, which explains why that is an answer rather than a stub.
    'react-native-safe-area-context': path.join(
        __dirname, 'js', 'react-native-safe-area-context.webos.js'),
    // react-native-video is a community package whose every platform is native code, so
    // there is nothing for webos to resolve and a TV app that imports it does not bundle at
    // all. js/Video.webos.js was written against that package's prop names from the start -
    // source, paused, repeat, volume, muted, resizeMode, onLoad, onProgress, onEnd, onError,
    // onBuffer - so pointing the name at it costs nothing and makes those apps build.
    //
    // It is NOT all of v6, and the difference is worth knowing before an app depends on it:
    // there is no ref (so no seek, pause or resume through one), and rate, poster, controls,
    // playInBackground, selectedAudioTrack, selectedTextTrack, onLoadStart, onSeek,
    // onReadyForDisplay and onPlaybackStateChanged are absent. Unknown props are forwarded
    // to the native view, where a prop missing from validAttributes is dropped in silence -
    // so an app using one of those gets no error and no behaviour. See the shim's header.
    'react-native-video': path.join(__dirname, 'js', 'Video.webos.js'),
    // Whether the television is online, which nothing here could answer before. The
    // package's every platform is native code, so a TV app that imports it does not bundle
    // at all - and the previous answer, shimming whatever network library an app happened
    // to use, could only invent a connected interface that never changed. This one is a
    // subscription to the set's own connection manager: platform/NetInfo.cpp holds it, and
    // js/netinfo.webos.js is the mapping onto NetInfo's state object, with the fields it
    // cannot answer written down there rather than guessed at.
    '@react-native-community/netinfo': path.join(__dirname, 'js', 'netinfo.webos.js'),
};

// withWebOS(config) -> config
//
// Merges the platform's resolution into a Metro config, leaving everything else alone.
// An existing `resolveRequest` is kept and called for anything this does not answer, so
// a project that already has one does not lose it.
function withWebOS(config = {}) {
    // Here because it is the earliest thing a consumer runs, and because both problems it
    // reports are silent: two React Natives kill the app on its first <Text> with a message
    // that names nothing wrong, and stock react-native accepts the TV props and ignores
    // them. Warns, never throws - a monorepo or a pnpm layout can look unusual from a
    // directory tree and still be perfectly correct, and refusing to bundle over that would
    // be worse than the thing it guards against.
    warnAboutReactNativeInstall(config.projectRoot || process.cwd());

    const resolver = config.resolver || {};
    const inner = resolver.resolveRequest;

    const platforms = resolver.platforms || [];
    const merged = ['webos', ...platforms.filter(p => p !== 'webos')];

    return {
        ...config,
        resolver: {
            ...resolver,
            platforms: merged.includes('native') ? merged : [...merged, 'native'],
            resolveRequest(context, moduleName, platform) {
                if (platform === 'webos') {
                    const replacement = PLATFORM_PACKAGES[moduleName];
                    if (replacement) {
                        return {type: 'sourceFile', filePath: replacement};
                    }

                    const from = context.originModulePath || '';
                    for (const [suffix, replacement] of Object.entries(PLATFORM_MODULES)) {
                        const importedAsRelative =
                            moduleName.startsWith('.') &&
                            path.resolve(path.dirname(from), moduleName).endsWith(
                                path.normalize(suffix),
                            );
                        if (importedAsRelative || moduleName.endsWith(suffix)) {
                            return {type: 'sourceFile', filePath: replacement};
                        }
                    }
                }
                return (inner || context.resolveRequest)(context, moduleName, platform);
            },
        },
    };
}

module.exports = {withWebOS, PLATFORM_MODULES, PLATFORM_PACKAGES};
