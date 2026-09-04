#!/bin/bash
# Take -Werror out of React Native's CMake flags.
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
# Run from `prepare`, which npm runs after an install IN THIS REPOSITORY and not when this
# package is installed as somebody's dependency - where patching their React Native would
# be an unpleasant surprise, and where nothing is compiled anyway. Before that hook existed
# this lived only in `npm run third-party`, so any npm install silently undid it and the
# next clean build failed with a wall of warnings-as-errors that look like broken headers.
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
flags="$here/node_modules/react-native/ReactCommon/cmake-utils/react-native-flags.cmake"

# Not an error when absent: `npm install --ignore-scripts`, or a consumer install where
# react-native is a peer dependency and may not be here at all.
[ -f "$flags" ] || exit 0

if grep -q '^\s*-Werror$' "$flags"; then
    sed -i '/^\s*-Werror$/d' "$flags"
    echo "patched out -Werror in $flags"
fi
