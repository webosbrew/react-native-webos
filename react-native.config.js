// Platform registration, per https://reactnative.dev/docs/out-of-tree-platforms
//
// This is the half of an out-of-tree platform that React Native documents: it is what
// makes Metro resolve `.webos.js` files and `--platform webos` mean something. The other
// half - the C++ platform layer - is in cmake/ and platform/, documented where it lives.
//
// RN 0.86 registers platforms as entries in a `platforms` map (see
// node_modules/react-native/react-native.config.js, where android and ios are added the
// same way), with the project/dependency config coming from a CLI platform package.
// Neither is implemented yet, hence the empty objects: Metro resolution works, the CLI's
// run/build commands do not.
//
// `commands` is read by the CLI from every dependency, which is how an app that has only
// installed this package gets `npx react-native package-webos`.
const {packageApp} = require('./scripts/package-webos');

module.exports = {
    platforms: {
        webos: {
            projectConfig: () => null,
            dependencyConfig: () => null,
        },
    },
    commands: [
        {
            name: 'package-webos',
            description: 'Package this app as a webOS ipk, using the prebuilt runtime',
            options: [
                {name: '--id <string>', description: 'webOS application id, e.g. org.example.app'},
                {name: '--title <string>', description: 'Title shown on the television'},
                {name: '--entry <path>', description: 'JavaScript entry file [index.js]'},
                {name: '--out <dir>', description: 'Where to write the ipk [dist]'},
                {name: '--version <string>', description: 'Application version [1.0.0]'},
                {name: '--icon <path>', description: 'Icon png; white artwork on transparency'},
                {name: '--color <string>', description: 'Tile and icon background [#1f6feb]'},
                {
                    name: '--lifecycle <number>',
                    description: "webOS native lifecycle interface version [2]",
                },
                {
                    name: '--runtime <full|lean|compat|compat-lean|dir>',
                    description:
                        'full [default] runs a dev-server bundle and eval; lean is ' +
                        'bytecode-only and 1.8 MB smaller',
                },
                {
                    // Without this entry the CLI rejects --component outright ("unknown
                    // option"), and packageApp's `component` parameter - added by 72d2a5b
                    // along with app/main.cpp's rnComponent lookup - is unreachable from
                    // the only interface a consumer has. An app that registered its root
                    // under its own name then packaged "successfully" with the example's
                    // name in appinfo.json, and showed a black screen with an Invariant
                    // Violation blaming Metro's working directory. Issue #56.
                    name: '--component <string>',
                    description:
                        'Name passed to AppRegistry.registerComponent [WebOSExample]',
                },
                {
                    // Repeatable, hence the `parse` accumulator: commander hands the
                    // previous value to it, and without one the last --module would be the
                    // only one. `default: []` is what the first call accumulates onto.
                    //
                    // The same directory `rn-host --modules` is pointed at, deliberately: a
                    // module verified on the desktop and a module put into an ipk should not
                    // be two different paths to type.
                    name: '--module <path>',
                    description:
                        'A native module to ship: a .so with its sidecar .json beside it, ' +
                        'or a directory of them. Repeatable.',
                    parse: (value, previous) => (previous || []).concat([value]),
                    // A FUNCTION returning the empty list, not the empty list. The CLI
                    // validates every option's `default` against boolean|number|string|
                    // function and rejects the whole config file for an array - "Config
                    // Validation Error: commands[0].options[10].default must be one of
                    // [boolean, number, string, function]" - which stops `react-native`
                    // running at all, not just this command. It calls a function default
                    // with the project config, so this is the same value by the one route
                    // the schema allows.
                    default: () => [],
                },
                {name: '--dev', description: 'Bundle in development mode'},
            ],
            func: (argv, config, args) => packageApp(args),
        },
    ],
};
