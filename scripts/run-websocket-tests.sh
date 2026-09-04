#!/bin/bash
# Runs the Autobahn Testsuite against this platform's WebSocket, on a television.
#
#   scripts/run-websocket-tests.sh <device>
#
# Autobahn is the standard RFC 6455 conformance suite. It drives the *client*: for each
# case it serves a scripted sequence of frames and expects them echoed back, including a
# great deal of deliberate malformation - bad UTF-8, reserved bits, fragmented control
# frames, close codes that are not allowed. A hand-written implementation is usually wrong
# in ways only a peer like this one finds.
#
# The test app runs through React Native's WebSocket rather than against the C++ directly,
# so what is measured is the path an app actually uses.
set -uo pipefail

device="${1:-up7560}"
here="$(cd "$(dirname "$0")/.." && pwd)"
appdir=/media/developer/apps/usr/palm/applications/org.webosbrew.rn.example
image=crossbario/autobahn-testsuite
reports="$here/tests/websocket/reports"

tv_host=$(python3 - "$device" <<'PY'
import json, sys
devices = json.load(open(f"{__import__('os').path.expanduser('~')}/.webos/ose/novacom-devices.json"))
print(next((d['host'] for d in devices if d.get('name') == sys.argv[1]), ''))
PY
)
[ -n "$tv_host" ] || { echo "no such device: $device"; exit 1; }

mkdir -p "$reports"
echo "==> starting the Autobahn fuzzing server"
docker rm -f autobahn-fuzzingserver >/dev/null 2>&1
docker run -d --name autobahn-fuzzingserver -p 9001:9001 \
    -v "$here/tests/websocket/fuzzingserver.json:/config/fuzzingserver.json" \
    -v "$reports:/reports" \
    "$image" wstest -m fuzzingserver -s /config/fuzzingserver.json >/dev/null || exit 1
sleep 5

# The television cannot open a connection back to this machine when it is a WSL2 VM - the
# VM sits behind a NAT the set has no route into - so the port is forwarded over a
# connection opened in the direction that does work: the TV dials nothing, and -R carries
# 9001 back down the ssh session this machine opened.
echo "==> forwarding port 9001 to the TV"
ssh -f -N -o StrictHostKeyChecking=no -o ExitOnForwardFailure=yes \
    -R 9001:127.0.0.1:9001 "root@$tv_host" || exit 1

echo "==> building the test bundle"
npx react-native bundle --platform webos --dev false \
    --entry-file tests/websocket/autobahn.js \
    --bundle-output /tmp/autobahn.bundle.js >/dev/null 2>&1 || exit 1

# Pushed over the installed app's bundle rather than packaged, so the sample in the
# repository is left alone.
ares-push -d "$device" /tmp/autobahn.bundle.js "$appdir/bundle.webos.js" >/dev/null 2>&1
ares-do -d "$device" exec 'pkill -f rn-example' >/dev/null 2>&1
sleep 2

echo "==> running the suite (this takes a few minutes)"
ares-do -d "$device" launch org.webosbrew.rn.example >/dev/null 2>&1

for _ in $(seq 1 60); do
    sleep 10
    if [ -f "$reports/index.json" ]; then
        break
    fi
done

echo
if [ -f "$reports/index.json" ]; then
    python3 - "$reports/index.json" <<'PY'
import json, sys, collections
report = json.load(open(sys.argv[1]))
for agent, cases in report.items():
    tally = collections.Counter(case['behavior'] for case in cases.values())
    print(f"{agent}: " + ", ".join(f"{count} {name.lower()}" for name, count in sorted(tally.items())))
    bad = [name for name, case in sorted(cases.items())
           if case['behavior'] not in ('OK', 'INFORMATIONAL', 'NON-STRICT')]
    if bad:
        print("  failed: " + ", ".join(bad[:40]))
PY
    echo
    echo "full report: $reports/index.html"
else
    echo "no report was written - check that the app reached the fuzzing server"
fi

docker rm -f autobahn-fuzzingserver >/dev/null 2>&1
