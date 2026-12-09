#!/usr/bin/env python3
"""Compare the config.h Salvor's CMake build generates with the one TestDisk's own
autotools build generates on the same machine and options.

A macro that is missing or different silently changes what the TestDisk core does
(e.g. a missing HAVE_LIBNTFS3G turns NTFS file browsing off), so CI fails on any
difference that isn't listed in IGNORED with a reason.

Usage: check_config_parity.py CMAKE_CONFIG_H AUTOTOOLS_CONFIG_H
"""
import re
import sys

# Macros that may differ, and why.
IGNORED = {
    # configure.ac defines it unconditionally; Salvor's config.h keeps a value the
    # build already set and leaves it out of unoptimised builds.
    "_FORTIFY_SOURCE": "set per build type",
}

DEFINE = re.compile(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s+(.*?))?\s*$")


def read_defines(path):
    """#define lines, skipping autoconf's Apple universal-build branch
    (#if defined AC_APPLE_UNIVERSAL_BUILD), which never applies to our builds."""
    defines = {}
    depth = 0
    skip_depth = None
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            stripped = line.strip()
            if stripped.startswith("#"):
                directive = stripped[1:].strip()
                if directive.startswith(("if ", "ifdef", "ifndef")):
                    depth += 1
                    if skip_depth is None and "AC_APPLE_UNIVERSAL_BUILD" in directive:
                        skip_depth = depth
                    continue
                if directive.startswith(("else", "elif")):
                    if skip_depth == depth:
                        skip_depth = None
                    continue
                if directive.startswith("endif"):
                    if skip_depth == depth:
                        skip_depth = None
                    depth -= 1
                    continue
            if skip_depth is not None:
                continue
            match = DEFINE.match(line)
            if match:
                defines[match.group(1)] = (match.group(2) or "").strip()
    return defines


def main(argv):
    if len(argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    ours = read_defines(argv[1])
    theirs = read_defines(argv[2])
    ours.pop("SALVOR_TESTDISK_CONFIG_H", None)  # our include guard

    problems = []
    for name in sorted(set(ours) | set(theirs)):
        if name in IGNORED:
            continue
        if name not in ours:
            problems.append(f"missing in CMake:    {name} {theirs[name]}")
        elif name not in theirs:
            problems.append(f"extra in CMake:      {name} {ours[name]}")
        elif ours[name] != theirs[name]:
            problems.append(f"different value:     {name}: CMake {ours[name]!r}, autotools {theirs[name]!r}")

    if problems:
        print(f"config.h parity: {len(problems)} difference(s)")
        for problem in problems:
            print("  " + problem)
        return 1
    print(f"config.h parity: {len(theirs)} macros match")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
