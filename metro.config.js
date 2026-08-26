// Metro configuration for the webos platform.
//
// Two things are needed. `platforms` makes `.webos.js` files win over neutral ones and
// `--platform webos` mean something at all. `resolveRequest` is how a package outside
// React Native supplies the per-platform modules React Native imports by relative path:
// `Libraries/Utilities/Platform.js` does `import Platform from './Platform'`, which for
// android resolves to Platform.android.js sitting next to it - and for webos would
// resolve to itself, leaving Platform undefined. Redirecting the request is how an
// out-of-tree platform fills that in without patching React Native.
const path = require('path');
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');

// React Native module path (as imported) -> our implementation.
const PLATFORM_MODULES = {
    'Libraries/Utilities/Platform': path.join(__dirname, 'js', 'Platform.webos.js'),
    'Libraries/NativeComponent/BaseViewConfig': path.join(
        __dirname, 'js', 'BaseViewConfig.webos.js'),
    // Same shape again: Image.js is `import Image from './Image'`, and without a
    // .webos.js beside it that resolves to itself. The export is then undefined, which
    // React reports much later as "Element type is invalid ... but got: undefined".
    'Libraries/Image/Image': path.join(__dirname, 'js', 'Image.webos.js'),
    // And again for the networking layer, which XMLHttpRequest - and so fetch - calls.
    'Libraries/Network/RCTNetworking': path.join(__dirname, 'js', 'RCTNetworking.webos.js'),
    // TextInput is not a self-import like the others - it branches on Platform.OS inside
    // and leaves its native component undefined for anything that is not android or ios,
    // so the whole component is replaced rather than a module beneath it.
    'Libraries/Components/TextInput/TextInput': path.join(__dirname, 'js', 'TextInput.webos.js'),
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
};

const config = {
    // RNTester lives in React Native's monorepo rather than on npm, so its sources sit
    // outside this tree and Metro has to be told they exist.
    watchFolders: ['/tmp/claude-1000/-home-mariotaku-Projects-webosbrew-samples/e1d39ab2-a053-434c-9ecf-8a640f90441c/scratchpad/rn-src/packages/rn-tester'],
    resolver: {
        platforms: ['webos', 'native', 'android', 'ios'],

        // Sources outside this tree - RNTester's, above - look for their dependencies
        // beside themselves and find nothing. This says where the project's are.
        nodeModulesPaths: [path.join(__dirname, 'node_modules')],

        // Everything here is build output, and one of them is actively hostile to a file
        // watcher: `build/app/staging-*` is created and deleted on every ipk, so Metro
        // follows it, the directory vanishes, and the dev server dies with ENOENT. The
        // others - a full Hermes checkout, the vendored third-party sources - are simply
        // enormous and contain no JavaScript any bundle imports.
        blockList: [
            /\/build\/.*/,
            /\/hermes\/.*/,
            /\/third-party\/.*/,
        ],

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
            return context.resolveRequest(context, moduleName, platform);
        },
    },
};

module.exports = mergeConfig(getDefaultConfig(__dirname), config);
