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

    make_update_feed.py sign --version 0.2.0 --secret-key main.key dist/salvor-0.2.0.tar.gz
        Writes <file>.minisig for a release file the feed doesn't name, such as the source
        tarball, with the comment make gives the files it names.

    make_update_feed.py version feeds/test.json
        Prints the version a feed names (without checking its signature).

    make_update_feed.py newer 0.3.0-test.1 0.2.0
        Exits 0 if the first version is newer than the second, 1 if not.

    make_update_feed.py keys packaging/update-keys.txt [--at-least 2]
        Prints the ID of each key the file lists, main first. Fails if a line that isn't a
        comment isn't an Ed25519 minisign public key (the build would skip it unnoticed),
        or if there are fewer keys than --at-least.

    make_update_feed.py check --keys packaging/update-keys.txt --files dist feeds/stable.json
        Before anything is published: each feed and each file it names (in --files, with its
        .minisig) must be signed by a listed key, with the comment make gives it, and each
        file must have the size and SHA-256 the feed gives. --also FILE checks a file the
        feeds don't name (signed with sign) the same way.

Signing needs minisign and a secret key without a password (minisign -G -E -W), which
the release workflow gets from its protected environment.
"""
import argparse
import base64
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
# The lines app/CMakeLists.txt compiles in as keys; it skips any other line.
KEY_LINE = re.compile(r"^RW[A-Za-z0-9+/]+=*$")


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


def sign(path, secret_key, comment):
    """Signs path into path.minisig, and returns the signature."""
    signature = Path(str(path) + ".minisig")
    signature.unlink(missing_ok=True)
    subprocess.run(["minisign", "-S", "-s", str(secret_key), "-m", str(path), "-t", comment],
                   check=True, stdin=subprocess.DEVNULL)
    # minisign 2 writes .minisig2 for a post-quantum key, which Salvor can't check.
    if not signature.exists():
        raise SystemExit("minisign made no .minisig: the secret key must be Ed25519 (minisign -G -E)")
    return signature.read_text(encoding="utf-8")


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


def sign_files(args):
    for name in args.files:
        sign(Path(name), args.secret_key, f"salvor {args.version} {Path(name).name}")
        print(f"{name}.minisig")


def version(args):
    envelope = json.loads(Path(args.feed).read_text(encoding="utf-8"))
    print(json.loads(envelope["feed"])["version"])


def newer(args):
    sys.exit(0 if compare_versions(args.a, args.b) > 0 else 1)


def key_id(raw):
    """A key's or a signature's key ID, written as minisign writes it."""
    return raw[2:10][::-1].hex().upper()


def read_keys(path):
    """The keys a keys file lists, {key ID: key line}, in the file's order (main first)."""
    listed = {}
    for number, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        raw = b""
        if KEY_LINE.match(line):
            try:
                raw = base64.b64decode(line, validate=True)
            except ValueError:
                pass
        if len(raw) != 42 or raw[:2] != b"Ed":
            raise SystemExit(f"{path}:{number} isn't an Ed25519 minisign public key "
                             "(the line starting with RW in a .pub file made with minisign -G -E)")
        listed[key_id(raw)] = line
    return listed


def keys(args):
    listed = read_keys(args.file)
    for number, kid in enumerate(listed):
        print(f"{'main' if number == 0 else 'backup'} key {kid}")
    if len(listed) < args.at_least:
        raise SystemExit(f"{args.file} lists {len(listed)} key(s), not {args.at_least}: the main key and the "
                         "backup (docs/updates.md, Making the keys)")


def verify(path, listed, comment, name=None):
    """Checks path.minisig as Salvor would, and returns the ID of the listed key that made it.
    Errors call the file name, or path."""
    name = name or str(path)
    signature = Path(str(path) + ".minisig")
    lines = signature.read_text(encoding="utf-8").splitlines() if signature.exists() else []
    raw = b""
    if len(lines) == 4:  # untrusted comment, signature, trusted comment, global signature
        try:
            raw = base64.b64decode(lines[1], validate=True)
        except ValueError:
            pass
    if len(raw) != 74:
        raise SystemExit(f"{name}: the signature is missing or isn't a minisign signature")
    signer = key_id(raw)
    if signer not in listed:
        raise SystemExit(f"{name} is signed with key {signer}, which the keys file doesn't list. "
                         "Is MINISIGN_SECRET_KEY the main key's secret?")
    result = subprocess.run(["minisign", "-V", "-Q", "-P", listed[signer], "-x", str(signature), "-m", str(path)],
                            capture_output=True, text=True, stdin=subprocess.DEVNULL)
    if result.returncode != 0:
        raise SystemExit(f"{name}: minisign refused the signature, so the file, the signature or its "
                         "trusted comment changed after signing")
    if result.stdout.strip() != comment:
        raise SystemExit(f"{name}: the signed comment is {result.stdout.strip()!r}, not {comment!r}")
    return signer


def check(args):
    listed = read_keys(args.keys)
    if not listed:
        raise SystemExit(f"{args.keys} lists no keys")
    for feed_file in args.feeds:
        envelope = json.loads(Path(feed_file).read_text(encoding="utf-8"))
        feed = json.loads(envelope["feed"])
        with tempfile.TemporaryDirectory() as tmp:
            text = Path(tmp) / "feed.json"
            text.write_text(envelope["feed"], encoding="utf-8", newline="")
            Path(str(text) + ".minisig").write_text(envelope["minisig"], encoding="utf-8", newline="")
            signer = verify(text, listed, f"salvor feed {feed['channel']} {feed['version']}", feed_file)
        print(f"{feed_file}: {feed['channel']} {feed['version']}, signed with key {signer}")
        for asset in feed["assets"].values():
            path = Path(args.files) / asset["name"]
            if not path.is_file() or path.stat().st_size != asset["size"] or sha256(path) != asset["sha256"]:
                raise SystemExit(f"{path} is missing, or isn't the file {feed_file} names (size or SHA-256)")
            signer = verify(path, listed, f"salvor {feed['version']} {asset['name']}")
            print(f"  {asset['name']}: signed with key {signer}")
    for name in args.also:
        path = Path(name)
        signer = verify(path, listed, f"salvor {feed['version']} {path.name}")
        print(f"{path.name}: signed with key {signer}")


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
    s = commands.add_parser("sign", help="sign release files the feed doesn't name")
    s.add_argument("--version", required=True)
    s.add_argument("--secret-key", required=True)
    s.add_argument("files", nargs="+")
    s.set_defaults(run=sign_files)
    v = commands.add_parser("version", help="print the version a feed names")
    v.add_argument("feed")
    v.set_defaults(run=version)
    n = commands.add_parser("newer", help="exit 0 if A is newer than B")
    n.add_argument("a")
    n.add_argument("b")
    n.set_defaults(run=newer)
    k = commands.add_parser("keys", help="print the IDs of the keys a keys file lists")
    k.add_argument("file")
    k.add_argument("--at-least", type=int, default=0)
    k.set_defaults(run=keys)
    c = commands.add_parser("check", help="check feeds and their files against a keys file")
    c.add_argument("--keys", required=True)
    c.add_argument("--files", required=True, help="the folder holding the files the feeds name")
    c.add_argument("--also", action="append", default=[], metavar="FILE",
                   help="a release file the feeds don't name, signed with sign")
    c.add_argument("feeds", nargs="+")
    c.set_defaults(run=check)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
