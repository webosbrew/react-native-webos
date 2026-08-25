#!/bin/bash
# Collects the shared libraries an app has to carry, into a lib/ directory.
#
# libstdc++ is not optional: the NDK's GCC 14 emits calls tagged GLIBCXX_3.4.29 and .31
# (std::to_chars(double), _M_replace_cold), while the newest a TV has is 6.0.25 on
# webOS 6. The loader checks version tags eagerly, so without this the app does not start
# at all - "version `GLIBCXX_3.4.29' not found". Shipping the newer one is safe in the
# other direction: it is backward compatible, so the TV's own Qt keeps working against it.
set -euo pipefail

sdk="${WEBOS_SDK:-/opt/arm-webos-linux-gnueabi_sdk-buildroot}"
out="${1:?usage: ship-libs.sh <app-dir>}/lib"
mkdir -p "$out"

cp "$sdk/arm-webos-linux-gnueabi/lib/libstdc++.so.6.0.33" "$out/libstdc++.so.6"
echo "libstdc++.so.6  <- $(basename "$sdk")/arm-webos-linux-gnueabi/lib/libstdc++.so.6.0.33"

here="$(cd "$(dirname "$0")/.." && pwd)"
for lib in "$here/hermes/build-webos/lib/libhermesvm.so"; do
    [ -f "$lib" ] && cp "$lib" "$out/" && echo "$(basename "$lib")"
done
echo
echo "Link the app with -Wl,-rpath,'\$ORIGIN/lib' so these are found."
