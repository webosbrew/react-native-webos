#!/bin/bash
# Package the prebuilt runtimes for a release.
#
# They cannot be built in CI: that needs the openlgtv buildroot NDK and a cross-built
# Hermes, neither of which a hosted runner has. So they are built by whoever has them,
# once per release, attached to the GitHub release, and unpacked into the npm tarball by
# .github/workflows/publish.yml.
#
# Both go in one archive, because an app chooses between them at package time and a
# package that shipped only one would silently not offer the choice:
#
#   cmake -B build -DRN_WEBOS_HERMES_LEAN=OFF && cmake --build build --target rn-runtime
#   cmake -B build -DRN_WEBOS_HERMES_LEAN=ON  && cmake --build build --target rn-runtime
#   scripts/pack-runtime.sh
#   gh release upload v<version> dist/runtime-<version>.tar.gz
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$here/build}"
version="$(node -p "require('$here/package.json').version")"
out="$here/dist"

for variant in runtime runtime-lean; do
    [ -x "$build/$variant/rn-app" ] || {
        echo "No $build/$variant/rn-app." >&2
        echo "Build both: -DRN_WEBOS_HERMES_LEAN=OFF then ON, target rn-runtime." >&2
        exit 1
    }
done

# The two must not be the same binary: if the lean configure did not take, this ships two
# copies of the full runtime under different names and nobody notices until an app is 1.8
# MB larger than it should be.
if cmp -s "$build/runtime/rn-app" "$build/runtime-lean/rn-app"; then
    echo "runtime and runtime-lean hold the same binary - did the lean configure take?" >&2
    exit 1
fi

mkdir -p "$out"
archive="$out/runtime-$version.tar.gz"
tar czf "$archive" -C "$build" runtime runtime-lean

echo "$archive"
printf '  runtime      %s  %s\n' "$(du -sh "$build/runtime" | cut -f1)" \
    "$(readlink -f "$build/runtime/lib/"libhermesvm*.so | xargs -n1 basename)"
printf '  runtime-lean %s  %s\n' "$(du -sh "$build/runtime-lean" | cut -f1)" \
    "$(readlink -f "$build/runtime-lean/lib/"libhermesvm*.so | xargs -n1 basename)"
printf '  packed       %s\n' "$(du -h "$archive" | cut -f1)"
