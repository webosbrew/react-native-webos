// Turn an app's JavaScript into an ipk, using a prebuilt runtime.
//
// Everything native about a React Native app for this platform is in the runtime: the
// binary and its three libraries are the same for every app - rn-example and rn-official
// are byte-identical after strip - so what makes an ipk is a bundle, some assets, and an
// appinfo.json. None of that needs a compiler, which is why this is a Node script and not
// a CMake target: an app installs the platform and runs this.
//
//   npx react-native package-webos --id org.example.app --title "My App"
//
// The bytecode compiler comes from the `hermes-compiler` package react-native already
// depends on, prebuilt for linux64, macOS and win64. `ares-package` from ares-cli (or
// ares-cli-rs) has to be on PATH; it is what actually writes the .ipk.
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const {spawnSync} = require('child_process');
const {warnAboutReactNativeInstall} = require('./check-react-native-install');

const PACKAGE_ROOT = path.join(__dirname, '..');

function fail(message) {
    console.error(`package-webos: ${message}`);
    process.exit(1);
}

function run(command, args, options = {}) {
    const result = spawnSync(command, args, {stdio: 'inherit', ...options});
    if (result.error && result.error.code === 'ENOENT') {
        fail(`${command} is not on PATH`);
    }
    if (result.status !== 0) {
        fail(`${command} exited ${result.status}`);
    }
}

// The runtimes are shipped prebuilt, and they differ along two axes.
//
// Which Hermes:
//   full   libhermesvm.so      can compile JavaScript: the dev server works, so does eval
//   lean   libhermesvmlean.so  bytecode only, and 1.8 MB smaller for it
//
// Which televisions:
//   (none)   webOS 2.2.3 and up, with <Video>
//   compat   webOS 1 and up, without <Video> - one binary carrying both Qt ABIs
//
// Both are decided here rather than at run time, and for the same kind of reason: the two
// VMs have different SONAMEs and the two television variants have different DT_NEEDED
// lists, and DT_NEEDED is written when the binary is linked. `full` is the default -
// it is the one you can still point at Metro, on the televisions almost everyone has.
//
// <Video> is why `compat` is a separate binary rather than a flag. An executable has one
// DT_NEEDED list, it is resolved before the program starts, and webOS 1 ships no
// libQt5Multimedia - so reaching webOS 1 costs <Video> on every set. An app that needs
// video wants `full`; an app that must run on 2014 hardware wants `compat` and gets
// __webosCapabilities.video === false, which js/Video.webos.js turns into an onError
// rather than a blank screen.
const RUNTIME_ALIASES = {
    full: ['runtime', path.join('build', 'runtime')],
    lean: ['runtime-lean', path.join('build', 'runtime-lean')],
    compat: ['runtime-compat', path.join('build', 'runtime-compat')],
    'compat-lean': ['runtime-lean-compat', path.join('build', 'runtime-lean-compat')],
};

// A checkout of this repository has these under build/, because they were just built
// rather than downloaded - which is also how they are tested before being published.
function findRuntime(choice = 'full') {
    const relative = RUNTIME_ALIASES[choice];
    const candidates = relative
        ? relative.map(r => path.join(PACKAGE_ROOT, r))
        : [path.resolve(choice)];

    for (const dir of candidates) {
        if (fs.existsSync(path.join(dir, 'rn-app'))) {
            return dir;
        }
    }
    if (choice === 'lean') {
        fail(
            `no lean runtime found (looked in ${candidates.join(', ')}).\n` +
                '  In a checkout: cmake --build build --target rn-runtime-lean',
        );
    }
    if (choice.startsWith('compat')) {
        fail(
            `no compat runtime found (looked in ${candidates.join(', ')}).\n` +
                '  In a checkout: cmake --build build --target rn-runtime-compat\n' +
                '  It needs -DRN_WEBOS_COMPAT=ON, which is the default.',
        );
    }
    fail(
        `no prebuilt runtime found (looked in ${candidates.join(', ')}).\n` +
            '  In a checkout: cmake --build build --target rn-runtime\n' +
            '  Otherwise this package was installed without one; pass --runtime <dir>.',
    );
}

// hermesc runs on the build machine, so it is picked by host rather than by target.
function findHermesc() {
    const host =
        process.platform === 'darwin'
            ? 'osx-bin'
            : process.platform === 'win32'
              ? 'win64-bin'
              : 'linux64-bin';
    const name = process.platform === 'win32' ? 'hermesc.exe' : 'hermesc';
    try {
        const pkg = require.resolve('hermes-compiler/package.json', {paths: [process.cwd(), PACKAGE_ROOT]});
        const binary = path.join(path.dirname(pkg), 'hermesc', host, name);
        if (fs.existsSync(binary)) {
            return binary;
        }
    } catch {
        // Falls through to the message below.
    }
    return null;
}

function copyTree(from, to) {
    fs.mkdirSync(to, {recursive: true});
    for (const entry of fs.readdirSync(from, {withFileTypes: true})) {
        const src = path.join(from, entry.name);
        const dst = path.join(to, entry.name);
        if (entry.isDirectory()) {
            copyTree(src, dst);
        } else {
            // Dereferenced deliberately: an ipk archive cannot carry a symlink, so a
            // library staged as one would arrive on the television as nothing at all.
            fs.copyFileSync(src, dst);
            fs.chmodSync(dst, fs.statSync(src).mode);
        }
    }
}

function packageApp(argv) {
    const {
        id,
        title,
        entry = 'index.js',
        out = 'dist',
        version = '1.0.0',
        color = '#1f6feb',
        icon,
        runtime = 'full',
        lifecycle = '2',
        // Whatever the entry file passed to AppRegistry.registerComponent. The old
        // hardcoded name is the default so apps packaged before this keep working.
        component = 'WebOSExample',
        dev = false,
    } = argv;

    // Again here rather than only in metro-config: this is the last moment before an ipk
    // exists, and an ipk built over a duplicated react-native installs fine, launches fine
    // and shows a blank screen on the television - the worst place to find out.
    warnAboutReactNativeInstall(process.cwd());

    if (!id) fail('--id is required (the webOS application id)');
    if (!title) fail('--title is required');
    if (!fs.existsSync(entry)) fail(`no entry file at ${entry}`);

    const runtimeDir = findRuntime(runtime);
    const outDir = path.resolve(out);
    const stage = fs.mkdtempSync(path.join(os.tmpdir(), 'webos-ipk-'));

    try {
        const notes = [];
        if (runtime.includes('lean')) notes.push('bytecode only');
        if (runtime.startsWith('compat')) notes.push('webOS 1 and up, no <Video>');
        console.log(`runtime  ${runtimeDir}${notes.length ? `  (${notes.join(', ')})` : ''}`);
        copyTree(runtimeDir, stage);

        // Metro writes the assets tree relative to --assets-dest, and <Image> resolves by
        // that path at runtime, so it has to land in the application directory itself.
        const sourceBundle = path.join(stage, 'bundle.webos.js');
        run(process.execPath, [
            require.resolve('react-native/cli.js', {paths: [process.cwd()]}),
            'bundle',
            '--platform', 'webos',
            '--entry-file', entry,
            '--dev', dev ? 'true' : 'false',
            '--bundle-output', sourceBundle,
            '--assets-dest', stage,
        ]);

        const hermesc = findHermesc();
        if (hermesc) {
            const bytecode = path.join(stage, 'bundle.webos.hbc');
            // -w because a Metro bundle is one enormous minified line, and hermesc
            // prints the offending line under every warning - so a single "variable was
            // not declared" buries the output under 800 KB of JavaScript.
            run(hermesc, ['-w', '-emit-binary', '-O', '-out', bytecode, sourceBundle]);
            // The application reads the .hbc whenever it is there, so the source it was
            // compiled from would be shipped and never read.
            fs.rmSync(sourceBundle);
            console.log(`bytecode ${(fs.statSync(bytecode).size / 1024).toFixed(0)} KB`);
        } else if (runtime.includes('lean')) {
            // The full runtime falls back to reading the .js; this one cannot compile
            // anything, so a source bundle would install and then fail to start.
            fail(
                'no hermesc found, and the lean runtime can only run bytecode.\n' +
                    '  Install hermes-compiler, or package with the full runtime.',
            );
        } else {
            console.warn(
                'package-webos: no hermesc found, packaging the source bundle instead - ' +
                    'the first frame will be about five times slower.',
            );
        }

        fs.writeFileSync(
            path.join(stage, 'appinfo.json'),
            JSON.stringify(
                {
                    id,
                    version,
                    vendor: 'webosbrew',
                    type: 'native',
                    main: 'rn-app',
                    title,
                    icon: 'icon.png',
                    iconColor: color,
                    noSplashOnLaunch: true,
                    nativeLifeCycleInterfaceVersion: Number(lifecycle),
                    bgColor: color,
                    // The name the app registered with AppRegistry.registerComponent. The
                    // runtime reads it from here, so an app picks its own rather than
                    // having to use the name of one of this platform's examples.
                    rnComponent: component,
                },
                null,
                2,
            ) + '\n',
        );

        fs.copyFileSync(
            icon ? path.resolve(icon) : path.join(PACKAGE_ROOT, 'assets', 'icon.png'),
            path.join(stage, 'icon.png'),
        );

        fs.mkdirSync(outDir, {recursive: true});
        run('ares-package', [stage, '-o', outDir, '--force-arch', 'arm']);

        const ipk = path.join(outDir, `${id}_${version}_arm.ipk`);
        if (fs.existsSync(ipk)) {
            console.log(`\n${ipk}  ${(fs.statSync(ipk).size / 1048576).toFixed(2)} MB`);
        }
    } finally {
        fs.rmSync(stage, {recursive: true, force: true});
    }
}

module.exports = {packageApp};
