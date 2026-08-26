#!/bin/bash
# Package the prebuilt runtime for a release.
#
# The runtime cannot be built in CI: it needs the openlgtv buildroot NDK and a cross-built
# Hermes, neither of which a hosted runner has. So it is built by whoever has them, once
# per release, attached to the GitHub release, and unpacked into the npm tarball by
# .github/workflows/publish.yml.
#
#   cmake --build build --target rn-runtime
#   scripts/pack-runtime.sh
#   gh release upload v<version> dist/runtime-<version>.tar.gz
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
runtime="${1:-$here/build/runtime}"
version="$(node -p "require('$here/package.json').version")"
out="$here/dist"

[ -x "$runtime/rn-app" ] || {
    echo "No runtime at $runtime - run: cmake --build build --target rn-runtime" >&2
    exit 1
}

mkdir -p "$out"
archive="$out/runtime-$version.tar.gz"
tar czf "$archive" -C "$runtime" .

echo "$archive"
tar tzf "$archive" | sed 's/^/  /'
echo
printf 'unpacked %s, packed %s\n' \
    "$(du -sh "$runtime" | cut -f1)" "$(du -h "$archive" | cut -f1)"
