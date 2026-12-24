#!/usr/bin/env python3
"""Checks a Linux install of Salvor, as a distro package would lay it out.

    DESTDIR=/tmp/stage cmake --install build
    python3 -I tools/check_install.py /tmp/stage [--prefix /usr]

Every file a package needs is there and passes its own validator (desktop-file-validate,
appstreamcli, xmllint against polkit's DTD, groff); the polkit policy names the engine
this install placed; the installed app finds that engine (salvor --engine-path) and the
engine starts. Needs those validators installed; CI's Arch job has them.
"""
import argparse
import gzip
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

APP_ID = "io.github.justinmarxgit.salvor"
POLKIT_DTD = Path("/usr/share/polkit-1/policyconfig-1.dtd")
problems = []


def problem(text):
    problems.append(text)
    print(f"  ✘ {text}")


def ok(text):
    print(f"  ✔ {text}")


def run(args, **kw):
    return subprocess.run(args, capture_output=True, text=True, **kw)


def tool(name):
    path = shutil.which(name)
    if not path:
        problem(f"{name} isn't installed, so this check can't run")
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("destdir", type=Path)
    ap.add_argument("--prefix", default="/usr")
    args = ap.parse_args()
    dest = args.destdir.resolve()
    root = dest / args.prefix.lstrip("/")

    def staged(path):
        return dest / str(path).lstrip("/")

    print("Files")
    expected = [
        "bin/salvor",
        "share/applications/salvor.desktop",
        f"share/metainfo/{APP_ID}.metainfo.xml",
        f"share/polkit-1/actions/{APP_ID}.policy",
        "share/icons/hicolor/scalable/apps/salvor.svg",
    ] + [f"share/icons/hicolor/{s}x{s}/apps/salvor.png" for s in (16, 24, 32, 48, 64, 128, 256, 512)]
    for rel in expected:
        if (root / rel).is_file():
            ok(rel)
        else:
            problem(f"{rel} is missing")
    # Packages compress man pages (makepkg, dh_compress, rpm).
    man = next((p for p in (root / "share/man/man1/salvor.1", root / "share/man/man1/salvor.1.gz") if p.is_file()), None)
    ok(str(man.relative_to(root))) if man else problem("share/man/man1/salvor.1 is missing")
    for path in root.rglob("*"):
        if (path.is_file() and path.suffix in {".xml", ".policy", ".1", ".desktop"}
                and "@SALVOR_" in path.read_text(encoding="utf-8", errors="replace")):
            problem(f"{path.relative_to(root)} still has a placeholder the build should have filled in")

    print("Polkit policy")
    policy = root / f"share/polkit-1/actions/{APP_ID}.policy"
    engine = None
    if policy.is_file():
        if (xmllint := tool("xmllint")) and POLKIT_DTD.is_file():
            r = run([xmllint, "--noout", "--dtdvalid", str(POLKIT_DTD), str(policy)])
            (ok("valid against polkit's DTD") if r.returncode == 0
             else problem(f"not valid against polkit's DTD:\n{r.stderr.strip()}"))
        elif not POLKIT_DTD.is_file():
            problem(f"{POLKIT_DTD} is missing (polkit isn't installed), so the policy can't be checked")
        tree = ET.parse(policy)
        actions = tree.findall("action")
        if len(actions) != 1:
            problem(f"expected one action, found {len(actions)}")
        for action in actions:
            paths = [a.text for a in action.findall("annotate")
                     if a.get("key") == "org.freedesktop.policykit.exec.path"]
            if len(paths) != 1:
                problem("the action needs exactly one org.freedesktop.policykit.exec.path")
                continue
            engine = paths[0]
            if engine != os.path.normpath(engine) or not engine.startswith("/"):
                problem(f"exec.path {engine} must be absolute and clean: pkexec compares it as text")
            elif os.access(staged(engine), os.X_OK):
                ok(f"exec.path is the installed engine, {engine}")
            else:
                problem(f"exec.path {engine} isn't an installed program")
            defaults = {d.tag: d.text for d in action.find("defaults")}
            if set(defaults.values()) == {"auth_admin"}:
                ok("asks for an administrator's password every time (auth_admin)")
            else:
                problem(f"defaults must all be auth_admin, not {defaults}")

    print("Desktop file")
    desktop = root / "share/applications/salvor.desktop"
    if desktop.is_file() and (dfv := tool("desktop-file-validate")):
        r = run([dfv, str(desktop)])
        out = (r.stdout + r.stderr).strip()
        ok("desktop-file-validate passes") if r.returncode == 0 and not out else problem(f"desktop-file-validate:\n{out}")

    print("AppStream")
    metainfo = root / f"share/metainfo/{APP_ID}.metainfo.xml"
    if metainfo.is_file() and (asc := tool("appstreamcli")):
        r = run([asc, "validate", "--no-net", "--pedantic", "--explain", str(metainfo)])
        ok("appstreamcli validate passes") if r.returncode == 0 else problem(f"appstreamcli validate:\n{r.stdout}{r.stderr}")
        if args.prefix == "/usr":
            # The installed tree as software centres read it: the desktop file and icon it names.
            r = run([asc, "validate-tree", "--no-net", "--pedantic", str(dest)])
            ok("appstreamcli validate-tree passes") if r.returncode == 0 else problem(f"appstreamcli validate-tree:\n{r.stdout}{r.stderr}")
        releases = ET.parse(metainfo).findall("releases/release")
        ok(f"{len(releases)} releases, newest {releases[0].get('version')}") if releases else problem("no releases listed")

    print("Man page")
    if man and (groff := tool("groff")):
        page = (gzip.decompress(man.read_bytes()) if man.suffix == ".gz" else man.read_bytes()).decode("utf-8")
        r = run([groff, "-man", "-ww", "-z"], input=page)
        ok("groff reads it without warnings") if r.returncode == 0 and not r.stderr.strip() else problem(f"groff:\n{r.stderr}")
        if engine and engine not in page:
            problem(f"the man page doesn't name the installed engine, {engine}")

    print("The installed app and engine")
    app = root / "bin/salvor"
    if app.is_file() and engine:
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        env.pop("SALVOR_ENGINE", None)
        r = run([str(app), "--engine-path"], env=env)
        found = r.stdout.strip()
        if r.returncode == 0 and Path(found) == staged(engine):
            ok(f"salvor finds {engine}")
        else:
            problem(f"salvor --engine-path gave {found or 'nothing'} (exit {r.returncode}), not {staged(engine)}"
                    f"{': ' + r.stderr.strip() if r.stderr.strip() else ''}")
        if os.access(staged(engine), os.X_OK):
            r = run([str(staged(engine)), "--version"])
            (ok(f"the engine starts: {r.stdout.splitlines()[0] if r.stdout else ''}") if r.returncode == 0
             else problem(f"the engine didn't start: {r.stderr}"))

    if problems:
        print(f"\n{len(problems)} problem(s)")
        return 1
    print("\nThe install is complete")
    return 0


if __name__ == "__main__":
    sys.exit(main())
