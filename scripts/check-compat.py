#!/usr/bin/env python3
"""Verify a compat ipk: one binary, two Qt ABIs, one of them dormant on any given set.

webosbrew-ipk-verify reports, per firmware, every symbol the package needs that the set
does not export. For an ordinary build the answer has to be "none". A compat binary
cannot say that: it carries a code path for webOS 1's qreal=float Qt and one for the
qreal=double Qt of everything since, and on any given television one of those is
unreachable code whose calls will never be made. Those symbols are reported, and they are
fine.

Two of the three checks below need nothing but the ipk, which is what lets them run in CI
against a published runtime, where the build tree that produced it is long gone. The third
needs the sealed halves and so runs where they exist. Passing --half is what turns it on;
without it this says so rather than quietly checking less.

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
import os
import re
import subprocess
import sys


class CheckError(Exception):
    """Something stopped the check from happening, as opposed to the check failing."""


def undefined_symbols(nm: str, obj: str) -> set:
    out = subprocess.run([nm, "--undefined-only", obj], capture_output=True, text=True,
                         check=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.strip()}


def findings(verifier: str, ipk: str, releases: str):
    """(firmware, kind, detail, lazy) for everything the verifier reports.

    Raises rather than returning nothing if the verifier did not actually look. A checker
    that reports success because it could not run is worse than no checker, and this one
    did exactly that once: the ipk path had not been expanded by the shell, the verifier
    said "Failed to open *.ipk", nothing matched the patterns below, and the answer came
    back OK.
    """
    if not os.path.isfile(ipk):
        raise CheckError(f"no such ipk: {ipk}")
    done = subprocess.run([verifier, "-S", "-d", "-r", releases, ipk],
                          capture_output=True, text=True)
    if done.returncode != 0:
        raise CheckError(
            f"{verifier} exited {done.returncode} on {ipk}:\n"
            + (done.stderr or done.stdout).strip())

    firmware = None
    seen_any_firmware = False
    for line in done.stdout.splitlines():
        heading = re.match(r"#+ On Firmware (\S+),\s*(\S+)", line)
        if heading:
            firmware = f"{heading.group(1)} ({heading.group(2).rstrip(',')})"
            seen_any_firmware = True
            continue
        symbol = re.match(r"\* Symbol (\S+) is undefined(?: \(bound (lazily)\))?", line)
        if symbol:
            yield firmware, "symbol", symbol.group(1), symbol.group(2) == "lazily"
            continue
        library = re.match(r"\* Library (\S+) is missing", line)
        if library:
            yield firmware, "library", library.group(1), False

    # "All OK" is the verifier saying it looked and found nothing; no headings AND no
    # "All OK" means it did not look at all - an empty release range, or output this no
    # longer understands.
    if not seen_any_firmware and "All OK" not in done.stdout:
        raise CheckError(
            f"{verifier} reported nothing for releases {releases!r} - no firmware was "
            f"checked. Its output was:\n" + done.stdout.strip())


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--verifier", default="webosbrew-ipk-verify")
    # Only needed with --half: reading the sealed objects is the one thing that uses it.
    p.add_argument("--nm", default="nm")
    p.add_argument("--ipk", required=True)
    # Each half: the releases it is FOR, and the sealed object whose undefined symbols say
    # what it needs. Two values rather than one joined by "=", because a release expression
    # is ">=2".
    p.add_argument("--half", action="append", nargs=2, metavar=("RELEASES", "OBJECT"),
                   default=[])
    # Which releases to look at when the halves are not available to name them.
    p.add_argument("--releases", action="append", default=[],
                   help="a release expression to check; repeatable. Implied by --half.")
    args = p.parse_args()

    halves = {releases: undefined_symbols(args.nm, obj) for releases, obj in args.half}
    ranges = list(halves) or args.releases
    if len(ranges) < 2:
        print("check-compat: give two --half, or two --releases", file=sys.stderr)
        return 2
    if not halves:
        print("  (no --half given: checking for missing libraries and eager binding only,")
        print("   not which half needs what - that needs the sealed objects)")

    problems = []
    for releases in ranges:
        live = halves.get(releases)
        dormant = set().union(*(s for r, s in halves.items() if r != releases)) if halves else set()
        allowed = (dormant - live) if live is not None else None
        for firmware, kind, detail, lazy in findings(args.verifier, args.ipk, releases):
            if kind == "library":
                problems.append(f"{firmware}: library {detail} is missing - DT_NEEDED is "
                                f"resolved before main(), so nothing would start")
            elif not lazy:
                problems.append(f"{firmware}: {detail} is bound eagerly, so it is resolved "
                                f"at load whether or not anything calls it")
            elif allowed is not None and detail not in allowed:
                problems.append(f"{firmware}: {detail} is needed by the half that RUNS "
                                f"there, not only by the dormant one")

    if problems:
        print("Compat ipk verification failed:")
        for problem in sorted(set(problems)):
            print(f"  {problem}")
        return 1

    for releases in ranges:
        live = halves.get(releases)
        if live is None:
            print(f"  {releases}: OK - nothing missing at load")
            continue
        dormant = set().union(*(s for r, s in halves.items() if r != releases))
        print(f"  {releases}: OK - {len(dormant - live)} symbol(s) of the dormant half "
              f"unresolved and never called")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except CheckError as error:
        print(f"check-compat: {error}", file=sys.stderr)
        sys.exit(2)
