// Platform registration, per https://reactnative.dev/docs/out-of-tree-platforms
//
// This is the half of an out-of-tree platform that React Native documents: it is what
// makes Metro resolve `.webos.js` files and `--platform webos` mean something. The other
// half - the C++ platform layer - is in cmake/ and cpp/, and is documented in docs/.
//
// RN 0.86 registers platforms as entries in a `platforms` map (see
// node_modules/react-native/react-native.config.js, where android and ios are added the
// same way), with the project/dependency config coming from a CLI platform package.
// Neither is implemented yet, hence the empty objects: Metro resolution works, the CLI's
// build/run commands do not.
module.exports = {
    platforms: {
        webos: {
            projectConfig: () => null,
            dependencyConfig: () => null,
        },
    },
};
