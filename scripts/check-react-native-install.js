// Whether there is exactly one React Native, and whether it is the one this platform needs.
//
// Both failures this catches are silent, and one of them is total.
//
// TWO COPIES. react-native-tvos depends on @react-native-tvos/virtualized-lists, which
// peer-depends on STOCK react-native at an exact version - something the fork installed
// under the same name can never satisfy, because a prerelease does not match a plain
// version. npm resolves that the way it resolves any unsatisfiable peer: it installs a
// second react-native nested inside the first. Both then load, React Native's view-config
// registry exists twice, and <Text> registers RCTText into one copy while the renderer
// looks it up in the other. Every bundle dies on its first line of text with
//
//   View config getter callback for component `RCTText` must be a function
//   (received `undefined`).
//
// which names nothing that is actually wrong. It cost an afternoon to find once, and it
// will cost every consumer the same afternoon, because the fix is a package.json entry
// nobody would think to add.
//
// THE WRONG FORK. The TV props - nextFocusUp, hasTVPreferredFocus, trapFocus* - exist only
// on react-native-tvos. cmake/flags.cmake refuses to configure a native build without
// them, but a JavaScript-only consumer using a prebuilt runtime never runs CMake, and
// would find out by writing nextFocusUp and watching nothing happen.
//
// Warnings rather than errors on purpose. This runs from Metro's config and from the
// packager, and neither is a place to refuse to work over something inspected heuristically
// from a directory tree - a monorepo or a pnpm layout can be unusual and still correct.
'use strict';

const fs = require('fs');
const path = require('path');

const EXPECTED_FORK = 'react-native-tvos';

function readPackage(file) {
    try {
        const parsed = JSON.parse(fs.readFileSync(file, 'utf8'));
        return {name: parsed.name, version: parsed.version};
    } catch {
        return null;
    }
}

// Only the places npm actually puts a duplicate, rather than a walk of the whole tree:
// nested inside react-native itself (which is where this one lands), and nested inside any
// direct dependency. Deep enough to catch the real failure, shallow enough that it costs
// nothing on a large install.
function nestedCopies(projectRoot) {
    const modules = path.join(projectRoot, 'node_modules');
    const found = [];
    const look = dir => {
        const candidate = path.join(dir, 'node_modules', 'react-native', 'package.json');
        if (fs.existsSync(candidate)) {
            const pkg = readPackage(candidate);
            if (pkg) {
                found.push({path: path.dirname(candidate), ...pkg});
            }
        }
    };
    let entries = [];
    try {
        entries = fs.readdirSync(modules, {withFileTypes: true});
    } catch {
        return found;
    }
    for (const entry of entries) {
        if (!entry.isDirectory()) continue;
        if (entry.name.startsWith('@')) {
            let scoped = [];
            try {
                scoped = fs.readdirSync(path.join(modules, entry.name), {withFileTypes: true});
            } catch {
                continue;
            }
            for (const inner of scoped) {
                if (inner.isDirectory()) look(path.join(modules, entry.name, inner.name));
            }
        } else {
            look(path.join(modules, entry.name));
        }
    }
    return found;
}

// Returns an array of human-readable problems; empty means nothing to say.
function checkReactNativeInstall(projectRoot = process.cwd()) {
    const problems = [];
    const topFile = path.join(projectRoot, 'node_modules', 'react-native', 'package.json');
    const top = readPackage(topFile);
    if (top == null) {
        // No react-native at all is somebody else's error, and a clearer one than any
        // message here would be.
        return problems;
    }

    const duplicates = nestedCopies(projectRoot).filter(
        copy => copy.name !== top.name || copy.version !== top.version,
    );
    if (duplicates.length > 0) {
        const list = duplicates
            .map(d => `      ${path.relative(projectRoot, d.path)}  (${d.name} ${d.version})`)
            .join('\n');
        problems.push(
            `Two React Natives are installed, and an app with two cannot start.\n` +
                `    top level: node_modules/react-native  (${top.name} ${top.version})\n` +
                `    also:\n${list}\n` +
                `\n` +
                `  React Native's view-config registry ends up existing twice, so <Text>\n` +
                `  registers RCTText into one copy while the renderer looks it up in the\n` +
                `  other. The app dies on its first line of text with "View config getter\n` +
                `  callback for component \`RCTText\` must be a function (received\n` +
                `  \`undefined\`)", which points at nothing that is wrong.\n` +
                `\n` +
                `  Add this to package.json:\n` +
                `\n` +
                `    "overrides": {\n` +
                `      "react-native": "npm:${EXPECTED_FORK}@${top.version}",\n` +
                `      "@react-native-tvos/virtualized-lists": {\n` +
                `        "react-native": "npm:${EXPECTED_FORK}@${top.version}"\n` +
                `      }\n` +
                `    }\n` +
                `\n` +
                `  then DELETE node_modules and the lockfile and install again. npm does\n` +
                `  not prune a nested copy it has already placed, so an ordinary\n` +
                `  "npm install" will leave this exactly as it is.`,
        );
    }

    if (top.name !== EXPECTED_FORK) {
        problems.push(
            `react-native is "${top.name}", not ${EXPECTED_FORK}.\n` +
                `  The TV focus props - nextFocusUp and its siblings, hasTVPreferredFocus,\n` +
                `  trapFocus* - exist only on the fork, and setting one here does nothing at\n` +
                `  all rather than failing. Install it under the react-native name:\n` +
                `\n` +
                `    "react-native": "npm:${EXPECTED_FORK}@<version>"`,
        );
    }

    return problems;
}

// Printed once per process: Metro's config is evaluated more than once in some setups, and
// the same wall of text three times reads as noise rather than as a problem.
let alreadyWarned = false;

function warnAboutReactNativeInstall(projectRoot = process.cwd()) {
    if (alreadyWarned) return;
    const problems = checkReactNativeInstall(projectRoot);
    if (problems.length === 0) return;
    alreadyWarned = true;
    for (const problem of problems) {
        console.warn(`\n[react-native-webos] ${problem}\n`);
    }
}

module.exports = {checkReactNativeInstall, warnAboutReactNativeInstall};
