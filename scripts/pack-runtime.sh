#!/bin/bash
# Package the prebuilt runtimes for a release.
#
# They cannot be built in CI: that needs the openlgtv buildroot NDK and a cross-built
# Hermes, neither of which a hosted runner has. So they are built by whoever has them,
# once per release, attached to the GitHub release, and unpacked into the npm tarball by
# .github/workflows/publish.yml.
#
# All four go in one archive, because an app chooses between them at package time and a
# package that shipped only some would silently not offer the choice. Two axes: which
# Hermes (full or lean) and which televisions (webOS 2.2.3 up with <Video>, or webOS 1 up
# without). The compat pair comes out of the same configure as its sibling, so it is two
# configures rather than four:
#
#   cmake -B build -DRN_WEBOS_HERMES_LEAN=OFF
#   cmake --build build --target rn-runtime rn-runtime-compat
#   cmake -B build -DRN_WEBOS_HERMES_LEAN=ON
#   cmake --build build --target rn-runtime rn-runtime-compat
#   scripts/pack-runtime.sh
#   gh release upload v<version> dist/runtime-<version>.tar.gz
set -euo pipefail

here="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$here/build}"
version="$(node -p "require('$here/package.json').version")"
out="$here/dist"

variants=(runtime runtime-lean runtime-compat runtime-lean-compat)

for variant in "${variants[@]}"; do
    [ -x "$build/$variant/rn-app" ] || {
        echo "No $build/$variant/rn-app." >&2
        echo "Build all four: -DRN_WEBOS_HERMES_LEAN=OFF then ON, and each time" >&2
        echo "  cmake --build $build --target rn-runtime rn-runtime-compat" >&2
        exit 1
    }
done

# No two of them may be the same binary. If the lean configure did not take, this ships two
# copies of the full runtime under different names and nobody notices until an app is 1.8 MB
# larger than it should be; if a compat one is a copy of its sibling, an app that asked to
# reach webOS 1 gets a binary that cannot start there.
for a in "${variants[@]}"; do
    for b in "${variants[@]}"; do
        [ "$a" \< "$b" ] || continue
        if cmp -s "$build/$a/rn-app" "$build/$b/rn-app"; then
            echo "$a and $b hold the same binary - did both configures take?" >&2
            exit 1
        fi
    done
done

# Each one has to be able to start on the televisions it claims, and that is decided by its
# DT_NEEDED and its dynamic symbols - both readable here, against LG's own firmware dumps.
# Checked before packing rather than after publishing, because a release cannot be taken
# back. publish.yml runs the same check again on what actually arrives; this one is so that
# a bad runtime never leaves the machine that built it.
#
# The runtime is not an ipk, so it is assembled into one exactly as an app would be - which
# also means this exercises scripts/package-webos.js, the path every consumer uses and the
# one that shipped without libatomic.so.1 for as long as it existed.
if ! command -v webosbrew-ipk-verify > /dev/null; then
    echo "warning: no webosbrew-ipk-verify, packing unchecked." >&2
    echo "         install webosbrew-toolbox-ipk-verify and webosbrew-toolbox-fw-symbols." >&2
else
    check="$(mktemp -d)"
    trap 'rm -rf "$check"' EXIT
    for variant in "${variants[@]}"; do
        node -e "require('$here/scripts/package-webos.js').packageApp({
            id: 'org.webosbrew.rn.packcheck', title: 'check', entry: '$here/example/index.js',
            runtime: '$build/$variant', out: '$check/$variant'})" > /dev/null
        case "$variant" in
            *compat*)
                # Both ABIs in one binary, so the dormant half is reported missing on every
                # set and that is correct - see scripts/check-compat.py.
                python3 "$here/scripts/check-compat.py" --ipk "$check/$variant"/*.ipk \
                    --releases '>=2' --releases '<2' | sed "s/^/  $variant /"
                ;;
            *)
                if ! webosbrew-ipk-verify -S -d -r '>=2' "$check/$variant"/*.ipk \
                        | grep -q 'All OK'; then
                    echo "$variant does not verify against webOS 2.2.3 and up:" >&2
                    webosbrew-ipk-verify -S -d -r '>=2' "$check/$variant"/*.ipk >&2
                    exit 1
                fi
                echo "  $variant  >=2: All OK"
                ;;
        esac
    done
fi

mkdir -p "$out"
archive="$out/runtime-$version.tar.gz"
tar czf "$archive" -C "$build" "${variants[@]}"

echo "$archive"
for variant in "${variants[@]}"; do
    printf '  %-20s %6s  %s\n' "$variant" "$(du -sh "$build/$variant" | cut -f1)" \
        "$(readlink -f "$build/$variant/lib/"libhermesvm*.so | xargs -n1 basename)"
done
printf '  packed       %s\n' "$(du -h "$archive" | cut -f1)"
