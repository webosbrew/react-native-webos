#!/bin/bash
# Runs React Native's own C++ test suites on a television.
#
#   scripts/run-tests-on-tv.sh <device>
#
# Each *suite* gets its own process, which is not fussiness: several of React Native's
# fixtures override feature flags in their constructor, and the flag accessor throws if
# anything read a flag first. One binary running several suites therefore fails every
# fixture after the first, with a message about flags rather than about ordering.
set -uo pipefail

device="${1:-up7560}"
here="$(cd "$(dirname "$0")/.." && pwd)"
remote=/media/developer/temp/rnw
suites=(rn-test-mounting rn-test-core rn-test-graphics rn-test-attributedstring rn-test-uimanager)

for binary in "${suites[@]}"; do
    ares-push -d "$device" "$here/build/tests/$binary" "$remote/$binary" >/dev/null 2>&1 ||
        { echo "$binary: not built"; continue; }
done

for binary in "${suites[@]}"; do
    names=$(ares-do -d "$device" --timeout 600000 exec \
        "cd $remote && chmod +x $binary && LD_LIBRARY_PATH=\$PWD/lib ./$binary --gtest_list_tests 2>/dev/null | grep -E '^[A-Za-z].*\.$'" \
        2>/dev/null | tr -d '\r')
    for suite in $names; do
        # Ten minutes: ShadowTreeLifecycleTest is a randomised stress test and takes over
        # two on this hardware, which is longer than the default and not a hang.
        line=$(ares-do -d "$device" --timeout 600000 exec \
            "cd $remote && LD_LIBRARY_PATH=\$PWD/lib ./$binary --gtest_filter='${suite}*' 2>&1 | grep -aE '^\[  (PASSED|FAILED)  \]' | head -2 | tr '\n' ' '" \
            2>/dev/null | tr -d '\r')
        printf '%-34s %s\n' "${suite%.}" "$line"
    done
done
