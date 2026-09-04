#!/bin/bash
# The two things this repository's copy of React Native needs done to it after an install.
#
# 1. TAKE -Werror OUT OF REACT NATIVE'S CMAKE FLAGS.
#
# reactnative_FLAGS carries -Werror, calibrated for clang - React Native is developed and
# CI'd with it and compiles clean there. GCC has opinions about the same headers that are
# not this port's to fix: changes-meaning in ConcreteShadowNode.h, pessimizing-move in
# react/bridging, subobject-linkage in jsinspector-modern.
#
# It has to be done to the file. target_compile_reactnative_options applies the flags PER
# TARGET, which lands after anything add_compile_options() set on the directory, so a
# -Wno-error from this port never wins; and every ReactCommon module includes this file
# itself, so overriding the function from a parent scope does not stick either.
#
# 2. APPLY patches/ TO THE JAVASCRIPT PACKAGES, where a defect is in the fork's own code and
# cannot be answered by metro-config.js. Redirecting a module is this platform's first
# choice and covers the cases where React Native has no webos branch at all; it is the wrong
# tool for a file that is correct apart from one line, because answering for it would mean
# vendoring two thousand lines of somebody else's component and re-vendoring them at every
# upgrade. Each patch's header says what it fixes and why it is not fixed elsewhere.
#
# Applied on the terms scripts/build-hermes.sh applies its own on: check first, treat an
# already-applied patch as success so running this twice is not an error, and fail loudly
# when a patch stops applying rather than leaving a half-patched tree behind.
#
# Run from `prepare`, which npm runs after an install IN THIS REPOSITORY and not when this
# package is installed as somebody's dependency - where patching their React Native would
# be an unpleasant surprise, and where nothing is compiled anyway. Before that hook existed
# this lived only in `npm run third-party`, so any npm install silently undid it and the
# next clean build failed with a wall of warnings-as-errors that look like broken headers.
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
flags="$here/node_modules/react-native/ReactCommon/cmake-utils/react-native-flags.cmake"

# Not an error when absent: `npm install --ignore-scripts`, or a consumer install where
# react-native is a peer dependency and may not be here at all. Same for the package below,
# which is why neither absence exits the script - the other half still has work to do.
if [ -f "$flags" ] && grep -q '^\s*-Werror$' "$flags"; then
    sed -i '/^\s*-Werror$/d' "$flags"
    echo "patched out -Werror in $flags"
fi

# `patch` rather than the `git apply` build-hermes.sh uses, and the difference is not
# preference. node_modules lives INSIDE this repository's work tree, and git apply run from
# a subdirectory reads the paths in a patch as repository-root-relative: it decides
# `Lists/VirtualizedList.js` is not under the prefix it was given, prints "Skipped patch",
# and exits 0. Both the check and the apply then succeed having done nothing, which is the
# one failure mode a patching step must not have: this printed "applied ..." while leaving
# the file untouched, and only a grep for the added line found it out. `patch` has no
# repository semantics to get wrong, tells forward from already-applied by exit status, and
# is as portable as the shell running it.
#
# --dry-run first for both questions so that a patch which has stopped applying leaves no
# .orig or .rej litter in somebody's node_modules.
apply_patches() {
    local dir="$1" pattern="$2" patch_file
    [ -d "$dir" ] || return 0
    for patch_file in "$here"/patches/$pattern; do
        [ -e "$patch_file" ] || continue
        if patch -p1 --dry-run --reverse -d "$dir" < "$patch_file" >/dev/null 2>&1; then
            :  # already applied, which is what an npm install that did not rewrite the package leaves
        elif patch -p1 --dry-run --forward -d "$dir" < "$patch_file" >/dev/null 2>&1; then
            patch -p1 --forward -d "$dir" < "$patch_file" >/dev/null
            echo "applied $(basename "$patch_file") in $dir"
        else
            echo "$(basename "$patch_file") does not apply in $dir - check it is still needed" >&2
            exit 1
        fi
    done
}

apply_patches "$here/node_modules/@react-native-tvos/virtualized-lists" 'virtualized-lists-*.patch'
