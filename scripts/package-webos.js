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
//
// Where that stops: a JavaScript-only app. A native module - or any third-party package
// carrying one - is not something this script can add, because there is no compiler here
// and nothing to compile into. `react_codegen_rncore` is generated from JavaScript specs
// (cmake/codegen.cmake) and the component registry is a link-time closure, so a new native
// component means relinking the runtime itself: this repository, and the NDK with it.
//
// --component names the root the runtime starts, and it is the one flag an app cannot
// leave at its default: it is written into appinfo.json as `rnComponent` (app/main.cpp
// reads it) and it has to match what the bundle passed to AppRegistry.registerComponent.
// The default is this repository's own example, so an app that registers under its own
// name and omits the flag starts nothing - js/setup.js catches that and says which names
// the bundle actually registered.
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const zlib = require('zlib');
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

function copyTree(from, to, skip = new Set()) {
    fs.mkdirSync(to, {recursive: true});
    for (const entry of fs.readdirSync(from, {withFileTypes: true})) {
        if (skip.has(entry.name)) continue;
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

// The fonts an app ships, and where React Native's own tooling already puts them.
//
// `npx react-native-asset` reads an `assets` array out of the app's react-native.config.js
// and copies every font it finds under those directories into each platform's app - into
// the bundle on iOS, into assets/fonts on Android. The convention that grew around it is
// ./assets/fonts, which is what an app has if it has never configured anything, so both are
// read here: the convention always, and whatever the app told react-native-asset as well.
// Following that rather than inventing a webOS-specific layout is the whole point - an app
// ships its fonts once and three platforms find them.
//
// They land FLAT in <appdir>/fonts, which is what platform/FontRegistry.cpp scans, and
// deliberately not inside the assets/ tree beside them. Metro writes its own tree as
// `assets/<path from the project root>`, so an app with an image under ./assets already
// produces <appdir>/assets/assets/...; putting the font directory in there too would make
// the one path the runtime has to be sure of something Metro can collide with.
function fontsIn(directory) {
    const found = [];
    for (const entry of fs.readdirSync(directory, {withFileTypes: true})) {
        const full = path.join(directory, entry.name);
        if (entry.isDirectory()) {
            // Recursive, because react-native-asset is: an app may sort its fonts into
            // per-family subdirectories and still expect all of them to be linked.
            found.push(...fontsIn(full));
        } else if (/\.(ttf|otf|ttc)$/i.test(entry.name)) {
            found.push(full);
        }
    }
    return found;
}

function stageFonts(projectRoot, stage) {
    const directories = ['assets/fonts'];
    const configPath = path.join(projectRoot, 'react-native.config.js');
    if (fs.existsSync(configPath)) {
        try {
            const configured = require(configPath).assets;
            if (Array.isArray(configured)) {
                directories.push(...configured);
            }
        } catch (error) {
            // Not fatal. The config may be ESM, or may require a dependency that is not
            // installed; either way the convention above still holds and an app that has
            // its fonts in the usual place is packaged correctly without it.
            console.warn(`package-webos: could not read react-native.config.js: ${error.message}`);
        }
    }

    const staged = new Map();
    for (const directory of new Set(directories)) {
        const from = path.resolve(projectRoot, directory);
        if (!fs.existsSync(from) || !fs.statSync(from).isDirectory()) {
            continue;
        }
        for (const font of fontsIn(from)) {
            const name = path.basename(font);
            // The filename IS one of the two names a fontFamily can resolve to - Android's
            // spelling, and the one react-native-vector-icons uses on Android - so two
            // files that flatten to one name are two fonts claiming one identity. First
            // wins, and the loser is named, because the alternative is an app whose icons
            // silently come out of the wrong font.
            if (staged.has(name) && staged.get(name) !== font) {
                console.warn(`package-webos: two fonts named ${name}; keeping ${staged.get(name)}`);
                continue;
            }
            staged.set(name, font);
        }
    }

    if (staged.size === 0) {
        return 0;
    }
    const fontsDir = path.join(stage, 'fonts');
    fs.mkdirSync(fontsDir, {recursive: true});
    for (const [name, font] of staged) {
        fs.copyFileSync(font, path.join(fontsDir, name));
    }
    return staged.size;
}

// Everything below here exists so that two runs of this script over identical sources
// produce a byte-identical ipk - which matters because an ipk is what a user installs, and
// "did the artefact I am about to publish come from the source I think it did" is only
// answerable if the answer is a hash.
//
// Two things stood in the way. The first was hermesc being handed the absolute path of the
// mkdtempSync stage, which it writes into the bytecode's string table; that is fixed at the
// call site by running it with cwd set to the stage and a bare filename. The second is
// ares-package, and it cannot be fixed at the call site: it stamps wall-clock time into
// three separate places, and honours no SOURCE_DATE_EPOCH.
//
//   ar member headers      mtime of debian-binary, control.tar.gz, data.tar.gz
//   control.tar            the control file is generated in memory, so its tar mtime is now
//   data.tar               the leading usr/, usr/palm/ ... entries are synthesised, so is
//                          their mtime; the real files carry their staged mtime, which is
//                          also now, because they were copied a second ago
//
// So the ipk is rewritten after the fact. Only timestamps change - every payload byte, the
// member order, and the tar header layout are left exactly as ares-package wrote them.
// 2010-01-01T00:00:00Z, and it must not be zero.
//
// The obvious default for this is 0, and it is wrong: webosbrew-ipk-verify rejects the
// result outright - "Every file in this package is dated 1970-01-01, and TVs refuse to
// install a package like this" - which was found by running the verifier this repository's
// own publish workflow runs, on an ipk built this way. So the constant has to be a
// plausible date rather than the beginning of time. The particular value is arbitrary;
// what matters is that it is fixed, and that it is not the epoch.
const DEFAULT_EPOCH = 1262304000;

const SOURCE_DATE_EPOCH = (() => {
    // The reproducible-builds convention, so a release that wants a real date can set one.
    // The fallback is a constant rather than the current time on purpose: a build that is
    // only reproducible when you remember to export a variable is not reproducible.
    //
    // `> 0` rather than `>= 0`, which is a deliberate departure from the specification:
    // SOURCE_DATE_EPOCH=0 is a legal value that would produce an ipk no television will
    // install, so it falls back here instead of being honoured into a broken package.
    const raw = Number(process.env.SOURCE_DATE_EPOCH);
    return Number.isFinite(raw) && raw > 0 ? Math.floor(raw) : DEFAULT_EPOCH;
})();

// ar header fields are ASCII, left-aligned, space-padded to a fixed width - unlike tar's,
// which are NUL-terminated octal. The two formats sit inside one file, hence two writers.
function writeArField(header, offset, width, text) {
    header.fill(0x20, offset, offset + width);
    header.write(text, offset, 'ascii');
}

// Walk a tar stream block by block and restamp every member. The checksum has to be
// recomputed, since it covers the mtime field: it is defined as the sum of all 512
// header bytes with the checksum field itself read as eight spaces.
//
// The two field layouts are ares-package's own rather than POSIX's - it writes mtime as
// %011o\0 and the checksum as %07o\0, where POSIX would use %011o and %06o\0<space> - and
// they are reproduced exactly. GNU tar and opkg both parse either, and matching what the
// packager wrote keeps this a pure timestamp rewrite instead of a reformat.
function restampTar(tar, epoch) {
    const stamp = epoch.toString(8).padStart(11, '0');
    let off = 0;
    while (off + 512 <= tar.length) {
        // A zero byte where a name should be is the end-of-archive marker, not a member.
        if (tar[off] === 0) break;
        const size = parseInt(tar.toString('ascii', off + 124, off + 136).replace(/\0.*$/, '').trim() || '0', 8);
        tar.write(stamp + '\0', off + 136, 'ascii');
        tar.fill(0x20, off + 148, off + 156);
        let sum = 0;
        for (let i = off; i < off + 512; i++) sum += tar[i];
        tar.write(sum.toString(8).padStart(7, '0') + '\0', off + 148, 'ascii');
        // Header block, then the payload rounded up to whole blocks.
        off += 512 + Math.ceil(size / 512) * 512;
    }
    return tar;
}

function restampIpk(file, epoch) {
    const buf = fs.readFileSync(file);
    // "!<arch>\n", then 60-byte headers: name 0, mtime 16, uid 28, gid 34, mode 40,
    // size 48, "`\n" 58. Members are padded to an even length with a newline that is not
    // counted in the size field.
    const parts = [buf.subarray(0, 8)];
    let off = 8;
    while (off + 60 <= buf.length) {
        const header = Buffer.from(buf.subarray(off, off + 60));
        const name = buf.toString('ascii', off, off + 16).trim();
        const size = parseInt(buf.toString('ascii', off + 48, off + 58).trim(), 10);
        let data = buf.subarray(off + 60, off + 60 + size);
        if (name.endsWith('.tar.gz')) {
            // Node's zlib rather than ares-package's, which is a deliberate trade: the
            // gzip stream is re-derived by a compressor whose output depends on the Node
            // version. Two runs on one machine match, which is what is being asked for
            // here; across Node majors the payload still matches, the framing may not.
            // gzipSync writes mtime 0 into the gzip header itself, so that field - a
            // fourth place a timestamp could have leaked in - is handled for free.
            data = zlib.gzipSync(restampTar(zlib.gunzipSync(data), epoch), {level: 9});
        }
        writeArField(header, 16, 12, String(epoch));
        // Recompression changes the length, so the size field cannot be left alone.
        writeArField(header, 48, 10, String(data.length));
        parts.push(header, data);
        if (data.length % 2) parts.push(Buffer.from('\n'));
        off += 60 + size + (size % 2);
    }
    fs.writeFileSync(file, Buffer.concat(parts));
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
        // Everything the runtime stages EXCEPT its include/ directory. Those headers are
        // the SDK half of the native-module contract - what a module author compiles
        // against - and a television has no compiler. /media/developer is small enough
        // that one set was found at 97% full with 17.9 MB free, so shipping something with
        // no reader on the device is not a rounding error to be waved through.
        copyTree(runtimeDir, stage, new Set(['include']));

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
            //
            // Bare filenames, with cwd set to the stage directory, because hermesc writes
            // the input path it was given into the bytecode's string table - it is the
            // file name a stack trace reports. `stage` is an mkdtempSync name with six
            // random characters in it, so handing over the absolute path made two runs of
            // this script over identical sources produce .hbc that differed in exactly
            // those characters, and with them the ipk's SHA-256. That is the whole of the
            // build's irreproducibility on the JavaScript side: Metro is deterministic and
            // so is hermesc, given the same argument. Relative in, relative recorded.
            run(hermesc, ['-w', '-emit-binary', '-O', '-out', path.basename(bytecode), path.basename(sourceBundle)], {
                cwd: stage,
            });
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

        // After the bundle, because Metro's --assets-dest has just written into the stage
        // and this must not be what created <stage>/fonts if there is nothing to put in it.
        const fontCount = stageFonts(process.cwd(), stage);
        if (fontCount > 0) {
            console.log(`fonts    ${fontCount} file(s)`);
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

        // The licences of what the runtime redistributes, shipped with the runtime.
        //
        // Not a formality and not a courtesy: folly is Apache-2.0 and statically linked
        // into rn-app, and Apache-2.0 4(a) says a copy of the licence goes to whoever
        // receives the work. The person who receives this work is whoever installs the
        // ipk, so the file has to be in the ipk - a NOTICE that only exists in the GitHub
        // repository discharges nothing. glog and double-conversion (BSD-3) want their
        // notices reproduced "in binary form" for the same reason, and the two GCC
        // runtime libraries in lib/ are GPL-3 with the Runtime Library Exception, which
        // is the one item in there that is not permissive at all.
        //
        // Missing rather than fatal if it is absent: this is also run out of a checkout
        // mid-development, and refusing to build an ipk over a missing text file would be
        // a poor trade. A published package always has it - package.json's `files` names
        // it - and the warning says so.
        const notice = path.join(PACKAGE_ROOT, 'NOTICE');
        if (fs.existsSync(notice)) {
            fs.copyFileSync(notice, path.join(stage, 'NOTICE'));
        } else {
            console.warn(
                'package-webos: no NOTICE beside this script, so the ipk will not carry ' +
                    'the licences of what the runtime redistributes.',
            );
        }

        fs.mkdirSync(outDir, {recursive: true});
        // SOURCE_DATE_EPOCH is handed to ares-package rather than only used by the restamp
        // below. Newer ares-package HONOURS it - measured: with it set, two runs two seconds
        // apart produce an identical SHA-256; without it they differ - so where the tool
        // supports it the ipk is already deterministic when it lands, and restampIpk rewrites
        // the same values it finds, which costs nothing and changes nothing.
        //
        // The restamp is not redundant yet. That support is unreleased at the time of writing
        // (v0.7.0, 2026-09-01, does not carry it), so anyone on a released ares-package still
        // needs it, and so does CI. Drop restampIpk when a release carries the support and the
        // consumer path can rely on it - not before, because the failure mode is silent: the
        // package still builds, it just stops being reproducible.
        run('ares-package', [stage, '-o', outDir, '--force-arch', 'arm'],
            {env: {...process.env, SOURCE_DATE_EPOCH: String(SOURCE_DATE_EPOCH)}});

        const ipk = path.join(outDir, `${id}_${version}_arm.ipk`);
        if (fs.existsSync(ipk)) {
            // See the comment above restampIpk: without this the same sources give a
            // different SHA-256 every run, purely from the clock.
            restampIpk(ipk, SOURCE_DATE_EPOCH);
            console.log(`\n${ipk}  ${(fs.statSync(ipk).size / 1048576).toFixed(2)} MB`);
        }
    } finally {
        fs.rmSync(stage, {recursive: true, force: true});
    }
}

module.exports = {packageApp};
