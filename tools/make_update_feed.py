#!/usr/bin/env python3
"""Makes Salvor's signed update feeds (docs/updates.md). The release workflow runs it;
CI runs it with a throwaway key, so a feed it makes is checked by Salvor's own code.

    make_update_feed.py make --channel stable --version 0.2.0 --secret-key main.key \\
        --asset linux-x86_64-appimage=dist/Salvor-0.2.0-x86_64.AppImage \\
        --asset windows-x64-portable=dist/Salvor-0.2.0-windows-x64-portable.zip \\
        --asset windows-x64-setup=dist/Salvor-0.2.0-windows-x64-setup.exe \\
        --out feeds/stable.json [--sign-assets] [--date 2026-12-20T10:00:00Z]

        Writes the feed: {"feed": "<the signed text>", "minisig": "<its signature>"}.
        With --sign-assets, also writes <asset>.minisig beside each asset.

    make_update_feed.py version feeds/test.json
        Prints the version a feed names (without checking its signature).

    make_update_feed.py newer 0.3.0-test.1 0.2.0
        Exits 0 if the first version is newer than the second, 1 if not.

Signing needs minisign and a secret key without a password (minisign -G -E -W), which
the release workflow gets from its protected environment.
"""
import argparse
import datetime
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RELEASES_URL = "https://github.com/JustinMarxGit/salvor/releases/download/"
KINDS = ("linux-x86_64-appimage", "windows-x64-portable", "windows-x64-setup")
VERSION = re.compile(
    r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)"
    r"(?:-((?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*))?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$")
FILE_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._+-]*$")


def parse_version(text):
    m = VERSION.match(text)
    if not m:
        raise SystemExit(f"not a version: {text!r}")
    pre = m.group(4).split(".") if m.group(4) else []
    return (int(m.group(1)), int(m.group(2)), int(m.group(3))), pre


def compare_versions(a, b):
    """-1, 0 or 1, as semantic versioning orders them (Salvor's Version.cpp does the same)."""
    (core_a, pre_a), (core_b, pre_b) = parse_version(a), parse_version(b)
    if core_a != core_b:
        return -1 if core_a < core_b else 1
    if not pre_a or not pre_b:
        return (len(pre_b) > 0) - (len(pre_a) > 0)  # a release after its own pre-releases
    for x, y in zip(pre_a, pre_b):
        if x == y:
            continue
        if x.isdigit() and y.isdigit():
            return -1 if int(x) < int(y) else 1
        if x.isdigit() != y.isdigit():
            return -1 if x.isdigit() else 1
        return -1 if x < y else 1
    return (len(pre_a) > len(pre_b)) - (len(pre_a) < len(pre_b))


def minisign_major():
    out = subprocess.run(["minisign", "-v"], capture_output=True, text=True, check=True).stdout
    m = re.search(r"(\d+)\.", out)
    return int(m.group(1)) if m else 0


def sign(path, secret_key, comment):
    """Signs path into path.minisig with an Ed25519 key, and returns the signature."""
    # minisign 2 signs with post-quantum keys unless told -E; Salvor checks Ed25519.
    ed25519 = ["-E"] if minisign_major() >= 2 else []
    subprocess.run(["minisign", "-S", *ed25519, "-s", str(secret_key), "-m", str(path), "-t", comment],
                   check=True, stdin=subprocess.DEVNULL)
    return Path(str(path) + ".minisig").read_text(encoding="utf-8")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def make(args):
    parse_version(args.version)
    if args.channel not in ("stable", "test"):
        raise SystemExit("--channel is stable or test")
    if args.channel == "stable" and "-" in args.version.split("+")[0]:
        raise SystemExit(f"{args.version} is a test build; it can't go on the stable channel")
    if not args.releases_url.startswith("https://") and not args.releases_url.startswith("file://"):
        raise SystemExit("--releases-url must be https:// (file:// for tests)")
    releases = args.releases_url if args.releases_url.endswith("/") else args.releases_url + "/"
    assets = {}
    files = []
    for item in args.asset:
        kind, _, file = item.partition("=")
        path = Path(file)
        if kind not in KINDS:
            raise SystemExit(f"unknown asset kind {kind!r}; expected one of {', '.join(KINDS)}")
        if kind in assets:
            raise SystemExit(f"{kind} given twice")
        if not FILE_NAME.match(path.name):
            raise SystemExit(f"{path.name!r} isn't a file name Salvor accepts")
        files.append(path)
        assets[kind] = {
            "name": path.name,
            "url": f"{releases}v{args.version}/{path.name}",
            "size": path.stat().st_size,
            "sha256": sha256(path),
        }
    if not assets:
        raise SystemExit("give at least one --asset")
    date = args.date or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    feed = {
        "format": 1,
        "channel": args.channel,
        "version": args.version,
        "date": date,
        "notes": f"https://github.com/JustinMarxGit/salvor/releases/tag/v{args.version}",
        "assets": assets,
    }
    payload = json.dumps(feed, separators=(",", ":"), sort_keys=False)
    with tempfile.TemporaryDirectory() as tmp:
        text = Path(tmp) / "feed.json"
        text.write_text(payload, encoding="utf-8", newline="")
        signature = sign(text, args.secret_key, f"salvor feed {args.channel} {args.version}")
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({"feed": payload, "minisig": signature}, indent=2) + "\n", encoding="utf-8")
    if args.sign_assets:
        for path in files:
            sign(path, args.secret_key, f"salvor {args.version} {path.name}")
    print(f"{out}: {args.channel} {args.version}, {', '.join(assets)}")


def version(args):
    envelope = json.loads(Path(args.feed).read_text(encoding="utf-8"))
    print(json.loads(envelope["feed"])["version"])


def newer(args):
    sys.exit(0 if compare_versions(args.a, args.b) > 0 else 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    m = commands.add_parser("make", help="make and sign a feed")
    m.add_argument("--channel", required=True)
    m.add_argument("--version", required=True)
    m.add_argument("--secret-key", required=True)
    m.add_argument("--asset", action="append", default=[], metavar="KIND=FILE")
    m.add_argument("--out", required=True)
    m.add_argument("--date")
    m.add_argument("--releases-url", default=RELEASES_URL)
    m.add_argument("--sign-assets", action="store_true")
    m.set_defaults(run=make)
    v = commands.add_parser("version", help="print the version a feed names")
    v.add_argument("feed")
    v.set_defaults(run=version)
    n = commands.add_parser("newer", help="exit 0 if A is newer than B")
    n.add_argument("a")
    n.add_argument("b")
    n.set_defaults(run=newer)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
