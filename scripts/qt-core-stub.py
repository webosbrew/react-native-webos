#!/usr/bin/env python3
"""Emit a link-only stub for one firmware library, for a build that CMake does not own.

qt5/CMakeLists.txt does this for the application: it reads LG's symbol dumps and assembles
a shared object exporting exactly the names one generation of television exports, so that
linking IS the compatibility check - call something newer and the build fails naming the
mangled symbol rather than the set failing to start.

Hermes is built by scripts/build-hermes.sh, outside that CMake project entirely, and since
platform_unicode became Qt-backed it needs the same treatment. Linking the NDK's real
libQt5Core.so.5.15.14 instead was tried first and is wrong twice over:

  * it can bind a symbol that arrived after the oldest set - the whole reason the stubs
    exist; and
  * the NDK's library carries glibc-style symbol VERSIONS, so every reference comes out as
    `_ZNK7QLocale7toUpperERK7QString@Qt_5`. webosbrew-ipk-verify then reports all of them
    undefined on every firmware, because the dumps record the bare names - and on webOS 1,
    whose Qt 5.0 has no version definitions at all, the reference genuinely is a different
    thing from what the library exports. qt5/CMakeLists.txt strips the tags for exactly
    this reason: "an unversioned reference binds to the default version on the sets that
    have one - the only form that works on both".

The INTERSECTION of the firmwares given, not the union, and that is the one place this
differs from qt5/CMakeLists.txt. That file emits a union because a compat build compiles
the Qt layer once per ABI and each half only ever runs on the sets it was built for, so a
symbol that exists on one generation and not the other is fine. libhermesvm.so is built
ONCE and shipped to every set, so nothing it binds may be missing anywhere. Intersecting
turns that into a link error naming the symbol, which is the failure that can be read.

Usage:
    qt-core-stub.py --data DIR --cache DIR --firmware FW [--firmware FW ...] \
                    --soname libQt5Core.so.5 --out stub.S
"""
import argparse
import json
import os
import sys
import urllib.request

# Where to fetch a dump from when the toolbox is not installed, and the same URL
# qt5/CMakeLists.txt uses. Anyone running the -verify targets already has the local copy;
# nobody should have to install the toolbox merely to BUILD, and build.yml's libs job in
# particular runs `npm run hermes` before it sets the toolbox up at all.
FALLBACK_URL = "https://raw.githubusercontent.com/webosbrew/dev-toolbox-cli/main/common/data"


def dump_file(data_dir: str, cache_dir: str, firmware: str, name: str) -> str:
    local = os.path.join(data_dir, firmware, name)
    if os.path.exists(local):
        return local
    cached = os.path.join(cache_dir, firmware, name)
    if not os.path.exists(cached):
        os.makedirs(os.path.dirname(cached), exist_ok=True)
        url = f"{FALLBACK_URL}/{firmware}/{name}"
        print(f"qt-core-stub: fetching {firmware}/{name}", file=sys.stderr)
        try:
            with urllib.request.urlopen(url) as response, open(cached, "wb") as handle:
                handle.write(response.read())
        except Exception as problem:
            if os.path.exists(cached):
                os.remove(cached)
            raise SystemExit(f"qt-core-stub: could not fetch {url}: {problem}")
    return cached


def symbols(data_dir: str, cache_dir: str, firmware: str, soname: str) -> set:
    """Every symbol `soname` exports on `firmware`, with version tags stripped.

    index.json maps SONAME to the dump file, which is what keeps Qt's version number out
    of here: libQt5Core.so.5 is libQt5Core.so.5.0.0.json on webOS 1 and .5.12.3.json on
    webOS 6.4, and only the dump knows which.
    """
    with open(dump_file(data_dir, cache_dir, firmware, "index.json")) as handle:
        index = json.load(handle)
    if soname not in index:
        raise SystemExit(f"qt-core-stub: {firmware} has no {soname}")
    with open(dump_file(data_dir, cache_dir, firmware, index[soname])) as handle:
        dump = json.load(handle)
    return {name.split("@", 1)[0] for name in dump["symbols"]}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--data", required=True, help="firmware dumps, as installed by the toolbox")
    parser.add_argument("--cache", required=True, help="where to put dumps fetched instead")
    parser.add_argument("--firmware", action="append", required=True, help="repeatable")
    parser.add_argument("--soname", required=True)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    common = None
    for firmware in args.firmware:
        here = symbols(args.data, args.cache, firmware, args.soname)
        common = here if common is None else (common & here)

    # Assembly rather than C, and every symbol typed %object rather than %function, for the
    # reason qt5/CMakeLists.txt gives: a C++ library exports data as well as code, and a
    # data symbol exported as a function resolves to its PLT entry - so Qt would walk a jump
    # instruction thinking it was a QMetaObject. Typing everything %object is the safe
    # direction, since calls still route through the PLT via their own relocations.
    lines = [".data", "dummy_data:", ".space 4"]
    for name in sorted(common):
        lines += [f".globl {name}", f".set {name}, dummy_data", f".type {name}, %object"]

    with open(args.out, "w") as handle:
        handle.write("\n".join(lines) + "\n")
    print(f"qt-core-stub: {len(common)} symbols common to "
          f"{len(args.firmware)} firmware(s) -> {args.out}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
