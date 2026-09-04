// Metro configuration for this repository's own examples.
//
// The platform's share of this - the `.webos.js` resolution and the per-platform module
// redirects React Native needs - lives in ./metro-config.js, which is published for apps
// to use. What is left here is about this tree specifically: where RNTester's sources are,
// and which directories a file watcher must not follow.
const fs = require('fs');
const path = require('path');
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {withWebOS} = require('./metro-config');

// RNTester lives in React Native's monorepo rather than on npm, so its sources sit outside
// this tree entirely. `examples/conformance/rntester` imports them as `rn-tester/...`, and this is where
// that name is given a directory: a sparse checkout of the monorepo at the version this port
// pins, beside this repo, or wherever RN_TESTER_PATH points. The commands that make one are
// in the error thrown below. Nothing else in the project depends on it existing.
const RN_TESTER = path.resolve(
    process.env.RN_TESTER_PATH || path.join(__dirname, '..', 'rn-src', 'packages', 'rn-tester'),
);
const haveRnTester = fs.existsSync(RN_TESTER);

// Metro's own asset URLs escape the project, and its own URL parsing then breaks them.
//
// An asset's URL is `/assets/<path from the project root>`, so an asset outside the project
// - RNTester's are, because rn-tester is a checkout beside this repo - gets a URL full of
// `..`:
//
//     /assets/../../../../rn-src/packages/rn-tester/js/assets/search-icon.png
//
// The WHATWG URL parser collapses those segments before routing, so the path arrives as
// `/tmp/...` or `/home/...`, no longer begins with `/assets/`, and Metro's asset handler
// never sees it. Connect answers "Cannot GET" and every icon in the gallery is missing -
// 25 of them on one page.
//
// The alternative fix is to move the project root up to a directory containing both trees,
// which is what a monorepo does. That would change what every bundle entry is named -
// `-p bundleEntry=examples/conformance/rntester/index` becomes a path through the parent - for the sake
// of one example's icons. This serves the collapsed URLs instead, and only for a file that
// is genuinely inside a watch folder and genuinely an image.
function serveEscapedAssets(middleware) {
    const imageTypes = {
        '.png': 'image/png', '.jpg': 'image/jpeg', '.jpeg': 'image/jpeg',
        '.gif': 'image/gif', '.webp': 'image/webp', '.svg': 'image/svg+xml',
    };

    return (req, res, next) => {
        const filePath = decodeURIComponent((req.url || '').split('?')[0]);
        const type = imageTypes[path.extname(filePath).toLowerCase()];
        const insideWatchFolder =
            haveRnTester && path.resolve(filePath).startsWith(RN_TESTER + path.sep);

        if (!type || !insideWatchFolder || !fs.existsSync(filePath)) {
            return middleware(req, res, next);
        }
        res.setHeader('Content-Type', type);
        fs.createReadStream(filePath).pipe(res);
    };
}

const config = {
    // Metro only reads files under the project root unless told otherwise.
    watchFolders: haveRnTester ? [RN_TESTER] : [],
    server: {enhanceMiddleware: serveEscapedAssets},
    resolver: {
        // `rn-tester` is not a dependency and never will be - it is a directory somewhere
        // else on disk, named so that examples/conformance/rntester can import it without hard-coding
        // one machine's layout.
        extraNodeModules: {'rn-tester': RN_TESTER},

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
            // Said here rather than left to the resolver, because "Unable to resolve module
            // rn-tester/js/RNTesterAppShared" does not tell you that what is missing is a
            // checkout you were meant to make yourself.
            if (moduleName === 'rn-tester' || moduleName.startsWith('rn-tester/')) {
                if (!haveRnTester) {
                    throw new Error(
                        `RNTester's sources are not at ${RN_TESTER}.\n` +
                            'It is not published to npm; it comes from a sparse checkout ' +
                            'of the monorepo at the version this port pins:\n\n' +
                            '  cd .. && git clone --depth 1 --branch v0.86.3 ' +
                            '--filter=blob:none --sparse \\\n' +
                            '      https://github.com/facebook/react-native.git rn-src\n' +
                            '  cd rn-src && git sparse-checkout set packages/rn-tester\n' +
                            '  cd ../react-native-webos && ' +
                            'scripts/make-rntester-list.py ../rn-src\n\n' +
                            'Or set RN_TESTER_PATH to an existing checkout.',
                    );
                }
            }
            return context.resolveRequest(context, moduleName, platform);
        },
    },
};

// withWebOS last, so that its resolveRequest runs first and falls through to the one
// above - which is what makes the rn-tester message reachable.
module.exports = withWebOS(mergeConfig(getDefaultConfig(__dirname), config));
