#!/bin/bash
# One turn of the comparison loop: rebuild one side, run it on the television, capture it.
#
#   ./cycle.sh rn     [-d device] [-o out.png]     this port's controls
#   ./cycle.sh enact  [-d device] [-o out.png]     Limestone's own
#
# Then:  python3 measure.py rn.png enact.png
#
# WHY BOTH ON THE SAME SET. The point is a diff table, and a table is only meaningful if
# every other variable is held: same panel, same scaling, same capture path, same moment in
# the app's life. A desktop screenshot of one side against a photograph of the other measures
# the difference between two capture paths, not between two toolkits.
#
# THE DEVICE IS THE CALLER'S. -d takes an ares device NAME, never an address: ares holds each
# set's host, port, user and key, and a raw ssh gets the `prisoner` sets wrong.
set -euo pipefail

SIDE="${1:-}"
shift || true
DEVICE="${ARES_DEVICE:-}"
OUT=""
while [ $# -gt 0 ]; do
    case "$1" in
        -d) DEVICE="$2"; shift 2;;
        -o) OUT="$2"; shift 2;;
        *) echo "unknown argument: $1" >&2; exit 2;;
    esac
done

if [ "$SIDE" != "rn" ] && [ "$SIDE" != "enact" ]; then
    echo "usage: cycle.sh rn|enact [-d device] [-o out.png]" >&2
    exit 2
fi
if [ -z "$DEVICE" ]; then
    echo "no device: pass -d <name> or set ARES_DEVICE. ares-setup-device -F lists them." >&2
    exit 2
fi

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
WORK="${COMPARE_WORK:-$HERE/.work}"
mkdir -p "$WORK"
: "${OUT:=$WORK/$SIDE.png}"

if [ "$SIDE" = "rn" ]; then
    # The bundle is replaced in place rather than the app reinstalled: an install is slow and
    # this loop is run many times. bundle.webos.hbc is moved aside if present, because the
    # runtime prefers the bytecode and would keep running the old one.
    APP="/media/developer/apps/usr/palm/applications/org.webosbrew.rn.example"
    ( cd "$REPO" && npx react-native bundle --platform webos \
        --entry-file examples/defaults/compare/index.js --dev false \
        --bundle-output "$WORK/compare.webos.js" --assets-dest "$WORK/compare-assets" ) >/dev/null
    ares-push -d "$DEVICE" "$WORK/compare.webos.js" "$APP/" >/dev/null
    ares-shell -d "$DEVICE" -r \
        "cd $APP && mv -f bundle.webos.hbc bundle.webos.hbc.keep 2>/dev/null; \
         mv -f compare.webos.js bundle.webos.js" >/dev/null
    ares-do -d "$DEVICE" close org.webosbrew.rn.example >/dev/null 2>&1 || true
    sleep 2
    ares-do -d "$DEVICE" launch org.webosbrew.rn.example >/dev/null
else
    # Limestone's side is a scaffolded Enact app - see README.md for creating it once. Only
    # its App.js and appinfo.json live in this repository; the scaffold and its 107 MB of
    # node_modules do not.
    ENACT="${ENACT_APP:-$WORK/enact-app}"
    if [ ! -d "$ENACT/node_modules" ]; then
        echo "no Enact app at $ENACT - see README.md, or set ENACT_APP" >&2
        exit 1
    fi
    ( cd "$ENACT" && ./node_modules/.bin/enact pack --production ) >/dev/null
    cp "$REPO/assets/icon.png" "$ENACT/dist/icon.png"
    cp "$HERE/enact/appinfo.json" "$ENACT/dist/"
    rm -f "$ENACT"/*.ipk
    ( cd "$ENACT" && ares-package dist -o . ) >/dev/null
    ares-install -d "$DEVICE" "$ENACT"/org.webosbrew.enact.sample_*_all.ipk >/dev/null
    ares-do -d "$DEVICE" launch org.webosbrew.enact.sample >/dev/null
fi

# Long enough for the app to have drawn. A shorter wait catches a blank frame, and a blank
# frame measures as "control missing" rather than as an error.
sleep 13
# ares-do rather than luna://com.webos.service.capture: that service does not exist on webOS
# 3.4.0, and this gives a full-resolution PNG rather than a 960x540 JPEG. measure.py derives
# the scale from the image, so either works, but this one works everywhere.
ares-do -d "$DEVICE" screenshot "$OUT" >/dev/null
echo "captured $OUT"
