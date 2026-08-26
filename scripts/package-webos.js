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

// The runtime is shipped inside the package as runtime/. A checkout of this repository
// has it in build/ instead, because it was just built rather than downloaded - which is
// also how it is tested before it is published.
function findRuntime(explicit) {
    const candidates = explicit
        ? [explicit]
        : [path.join(PACKAGE_ROOT, 'runtime'), path.join(PACKAGE_ROOT, 'build', 'runtime')];
    for (const dir of candidates) {
        if (fs.existsSync(path.join(dir, 'rn-app'))) {
            return dir;
        }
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
        runtime,
        lifecycle = '2',
        dev = false,
    } = argv;

    if (!id) fail('--id is required (the webOS application id)');
    if (!title) fail('--title is required');
    if (!fs.existsSync(entry)) fail(`no entry file at ${entry}`);

    const runtimeDir = findRuntime(runtime);
    const outDir = path.resolve(out);
    const stage = fs.mkdtempSync(path.join(os.tmpdir(), 'webos-ipk-'));

    try {
        console.log(`runtime  ${runtimeDir}`);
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
            run(hermesc, ['-emit-binary', '-O', '-out', bytecode, sourceBundle]);
            // The application reads the .hbc whenever it is there, so the source it was
            // compiled from would be shipped and never read.
            fs.rmSync(sourceBundle);
            console.log(`bytecode ${(fs.statSync(bytecode).size / 1024).toFixed(0)} KB`);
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
