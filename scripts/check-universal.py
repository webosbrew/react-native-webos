#!/usr/bin/env python3
"""Verify a universal ipk: one binary, two Qt ABIs, one of them dormant on any given set.

webosbrew-ipk-verify reports, per firmware, every symbol the package needs that the set
does not export. For an ordinary build the answer has to be "none". A universal binary
cannot say that: it carries a code path for webOS 1's qreal=float Qt and one for the
qreal=double Qt of everything since, and on any given television one of those is
unreachable code whose calls will never be made. Those symbols are reported, and they are
fine.

What is NOT fine, and what this checks:

  * a missing LIBRARY - DT_NEEDED is resolved before any code runs, so the process would
    not start at all;
  * an eagerly bound symbol - data, or a function whose address is taken, relocated at
    load for the same reason and with the same result;
  * a lazily bound symbol that the half which DOES run there references, which would be a
    real missing dependency wearing the other half's clothes.

The third is the one worth having a script for. The allowance is not a list anyone wrote
down: it is computed from the sealed halves themselves - what the dormant half references
and the live half does not.
"""
import argparse
import re
import subprocess
import sys


def undefined_symbols(nm: str, obj: str) -> set:
    out = subprocess.run([nm, "--undefined-only", obj], capture_output=True, text=True,
                         check=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.strip()}


def findings(verifier: str, ipk: str, releases: str):
    """(firmware, kind, detail, lazy) for everything the verifier reports."""
    out = subprocess.run([verifier, "-S", "-d", "-r", releases, ipk],
                         capture_output=True, text=True).stdout
    firmware = "?"
    for line in out.splitlines():
        heading = re.match(r"#+ On Firmware (\S+),\s*(\S+)", line)
        if heading:
            firmware = f"{heading.group(1)} ({heading.group(2).rstrip(',')})"
            continue
        symbol = re.match(r"\* Symbol (\S+) is undefined(?: \(bound (lazily)\))?", line)
        if symbol:
            yield firmware, "symbol", symbol.group(1), symbol.group(2) == "lazily"
            continue
        library = re.match(r"\* Library (\S+) is missing", line)
        if library:
            yield firmware, "library", library.group(1), False


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--verifier", default="webosbrew-ipk-verify")
    p.add_argument("--nm", required=True)
    p.add_argument("--ipk", required=True)
    # Each half: the releases it is FOR, and the sealed object whose undefined symbols say
    # what it needs. Two values rather than one joined by "=", because a release expression
    # is ">=2".
    p.add_argument("--half", action="append", nargs=2, metavar=("RELEASES", "OBJECT"),
                   required=True)
    args = p.parse_args()

    halves = {}
    for releases, obj in args.half:
        halves[releases] = undefined_symbols(args.nm, obj)
    if len(halves) < 2:
        print("check-universal: need at least two halves", file=sys.stderr)
        return 2

    problems = []
    for releases, live in halves.items():
        dormant = set().union(*(s for r, s in halves.items() if r != releases))
        allowed = dormant - live
        for firmware, kind, detail, lazy in findings(args.verifier, args.ipk, releases):
            if kind == "library":
                problems.append(f"{firmware}: library {detail} is missing - DT_NEEDED is "
                                f"resolved before main(), so nothing would start")
            elif not lazy:
                problems.append(f"{firmware}: {detail} is bound eagerly, so it is resolved "
                                f"at load whether or not anything calls it")
            elif detail not in allowed:
                problems.append(f"{firmware}: {detail} is needed by the half that RUNS "
                                f"there, not only by the dormant one")

    if problems:
        print("Universal ipk verification failed:")
        for problem in sorted(set(problems)):
            print(f"  {problem}")
        return 1

    for releases, live in halves.items():
        dormant = set().union(*(s for r, s in halves.items() if r != releases))
        print(f"  {releases}: OK - {len(dormant - live)} symbol(s) of the dormant half "
              f"unresolved and never called")
    return 0


if __name__ == "__main__":
    sys.exit(main())
