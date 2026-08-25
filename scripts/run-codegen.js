#!/usr/bin/env node
/**
 * Runs React Native's codegen for the webos platform.
 *
 * RN's own entry point, scripts/generate-codegen-artifacts.js, refuses anything that is
 * not Android or iOS:
 *
 *     const supportedPlatforms = ['android', 'ios'];
 *
 * but that is only the wrapper. @react-native/codegen exposes its generators
 * individually, and five of them emit platform-neutral C++:
 *
 *     descriptors  events  states  props     Fabric component classes
 *     modulesCxx                             TurboModule specs
 *
 * with one wrinkle: the shadow-node generators are bundled only into `componentsAndroid`
 * and `componentsIOS`, with no neutral equivalent, and ComponentDescriptors.h includes
 * ShadowNodes.h. So `componentsAndroid` is used instead of the four neutral bundles - it
 * is a superset of them, and the only Android-specific thing it emits is a handful of
 * .java view-manager delegates, which nothing here compiles. This is the same route
 * react-native-windows and react-native-harmony take.
 *
 * The schema is built with `--platform webos`, which selects `<spec>.webos.js` where a
 * platform-specific spec exists and the neutral one otherwise - the JS half of an
 * out-of-tree platform, as documented at
 * https://reactnative.dev/docs/out-of-tree-platforms.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');
const rnDir = process.env.RN_DIR || path.join(root, 'node_modules', 'react-native');
const codegenDir = path.join(root, 'node_modules', '@react-native', 'codegen');

if (!fs.existsSync(path.join(rnDir, 'ReactCommon'))) {
    console.error(`No React Native at ${rnDir} - run npm install`);
    process.exit(1);
}

const {
    combineSchemasInFileList,
} = require(path.join(codegenDir, 'lib/cli/combine/combine-js-to-schema.js'));
const RNCodegen = require(path.join(codegenDir, 'lib/generators/RNCodegen.js'));

// ReactCommon includes these as react/renderer/components/FBReactNativeSpec/..., so the
// library name is not ours to choose. The CMake target that compiles the result is called
// react_codegen_rncore, because that is the name ReactCommon links.
const LIBRARY_NAME = 'FBReactNativeSpec';
const PLATFORM = 'webos';
const GENERATORS = ['componentsAndroid', 'modulesCxx'];

// RN's Android build points codegen at the whole JS source tree (`jsRootDir = ../src`).
const jsRoot = path.join(rnDir, 'src');
const outputDirectory = path.join(root, 'codegen');

function collectSpecs(dir, found = []) {
    for (const entry of fs.readdirSync(dir, {withFileTypes: true})) {
        const full = path.join(dir, entry.name);
        if (entry.isDirectory()) {
            if (entry.name === '__tests__' || entry.name === 'node_modules') {
                continue;
            }
            collectSpecs(full, found);
        } else if (/Native\w+\.[jt]sx?$/.test(entry.name) || /\.[jt]sx?$/.test(entry.name)) {
            // combine-js-to-schema decides for itself what is a spec; handing it the
            // whole tree and letting it filter is what RN's own build does.
            found.push(full);
        }
    }
    return found;
}

console.log(`schema: ${jsRoot} (platform ${PLATFORM})`);
const files = collectSpecs(jsRoot);
const schema = combineSchemasInFileList(files, PLATFORM, null, LIBRARY_NAME);
const moduleCount = Object.keys(schema.modules || {}).length;
console.log(`schema: ${moduleCount} specs from ${files.length} files`);

if (moduleCount === 0) {
    console.error('schema is empty - nothing would be generated');
    process.exit(1);
}

fs.mkdirSync(outputDirectory, {recursive: true});
fs.writeFileSync(path.join(outputDirectory, 'schema.json'), JSON.stringify(schema, null, 2));

RNCodegen.generate(
    {
        libraryName: LIBRARY_NAME,
        schema,
        outputDirectory,
        packageName: 'com.facebook.react.viewmanagers',
        assumeNonnull: false,
    },
    {generators: GENERATORS},
);

// The component generators write flat, but ReactCommon includes them as
// react/renderer/components/FBReactNativeSpec/<name>.h - and the generated .cpp files use
// that same prefix - so the headers are moved to where everyone looks for them. The
// modulesCxx header stays flat, which is how TurboModule code includes it.
const headerDir = path.join(outputDirectory, 'react', 'renderer', 'components', LIBRARY_NAME);
fs.mkdirSync(headerDir, {recursive: true});
for (const header of ['ComponentDescriptors.h', 'EventEmitters.h', 'Props.h', 'States.h',
                      'ShadowNodes.h']) {
    const flat = path.join(outputDirectory, header);
    if (fs.existsSync(flat)) {
        fs.renameSync(flat, path.join(headerDir, header));
    }
}

// Some modules include it as <FBReactNativeSpec/FBReactNativeSpecJSI.h> and others flat,
// so it exists under both names.
const jsiHeader = LIBRARY_NAME + 'JSI.h';
if (fs.existsSync(path.join(outputDirectory, jsiHeader))) {
    const nestedDir = path.join(outputDirectory, LIBRARY_NAME);
    fs.mkdirSync(nestedDir, {recursive: true});
    fs.copyFileSync(path.join(outputDirectory, jsiHeader), path.join(nestedDir, jsiHeader));
}

let generated = 0;
(function count(dir) {
    for (const entry of fs.readdirSync(dir, {withFileTypes: true})) {
        entry.isDirectory() ? count(path.join(dir, entry.name)) : generated++;
    }
})(outputDirectory);
console.log(`generated ${generated} files in ${outputDirectory}`);
