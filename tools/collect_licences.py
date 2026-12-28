#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Gathers the licences of the libraries a Salvor download carries.

    python3 -I tools/collect_licences.py appimage --bundle AppDir/usr --qt /opt/qt/6.11.3/gcc_64 \\
        --libarchive WORKDIR/src --out AppDir/usr/share/licenses/salvor
    python3 -I tools/collect_licences.py msys2 --bundle Salvor-…/app-… --out Salvor-…/app-…/licences

The AppImage and the Windows folder carry other people's libraries, whose licences ask for
their notices to travel with them, and for the GPL and LGPL ones, for a way to get their
source. This looks up every library in the bundle and writes, in --out:

    licences.json     what Settings → About → Licences lists (app/src/Licences.cpp)
    <component>.txt   each component: its version, where its source is, its notices
    texts/<name>.txt  the licences those name without repeating them (GPL-2, LGPL-3…)

It fails when it can't tell where a library comes from or has no licence for it, so a new
library can't be shipped without one. Where each is looked up:

    Qt          its own parts list (sbom/*.spdx.json), which also names the third-party code
                inside it, with its copyrights
    ICU         Qt's build brings its own on Linux: packaging/licences/icu-<major>.txt
    libarchive  the AppImage's is built by packaging/ci/build-libarchive.sh: its COPYING
    the rest    the package the file was copied from: dpkg, or pacman in MSYS2 (whose faad2
                and older lz4 have no licence file: packaging/licences/<name>.txt)
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OURS = ROOT / "packaging" / "licences"
COMMON = pathlib.Path("/usr/share/common-licenses")


class Problem(Exception):
    pass


def libraries(bundle):
    """The shared libraries in the bundle, plugins and QML modules included."""
    return sorted(p for p in bundle.rglob("*")
                  if p.is_file() and re.search(r"\.so(\.[\d.]+)?$|\.dll$", p.name, re.I))


def stem(name):
    """libQt6Core.so.6 and libQt6Core.so.6.11.3 are the same library."""
    return re.sub(r"\.so[\d.]*$", ".so", os.path.basename(name))


def run(*command):
    done = subprocess.run(command, capture_output=True, text=True, env={**os.environ, "LC_ALL": "C"})
    return done.stdout if done.returncode == 0 else ""


def ids(expression):
    """The licences an SPDX expression names."""
    return [i for i in re.split(r"\s+(?:AND|OR|WITH)\s+|[()\s]+", expression) if i]


def text_of(licence):
    """"GPL-2.0-or-later" is GPL-2.0-only's text, offered with later versions as well."""
    return re.sub(r"-or-later$", "-only", licence)


# ---- Qt, from its parts list ----------------------------------------------------------------

def field(comment, name):
    found = re.search(rf"^\s*{name}: (.*)$", comment or "", re.M)
    return found.group(1).strip() if found else ""


def qt(prefix, files):
    """Qt's component, for the files that are Qt's, and which those are."""
    mine, modules, version = [], [], ""
    for path in sorted((prefix / "sbom").glob("*.spdx.json")):
        parts = json.loads(path.read_text(encoding="utf-8"))
        names = {stem(f["fileName"]) for f in parts.get("files", [])}
        here = [f for f in files if stem(f.name) in names]
        if here:
            mine += here
            modules.append((path.name.split("-")[0], parts))
            version = re.search(r"-([\d.]+)\.spdx\.json$", path.name).group(1)
    if not mine:
        raise Problem(f"none of the bundle's libraries are in {prefix}/sbom")
    text = [
        "Qt is Copyright (C) The Qt Company Ltd. and other contributors. Salvor uses it under the",
        "GNU Lesser General Public License version 3 (texts/LGPL-3.0-only.txt), which adds to the",
        "GNU General Public License version 3 (texts/GPL-3.0-only.txt). The Qt libraries are files",
        "of their own beside Salvor, so you can replace them with your own build.",
        "",
        "Qt contains the third-party code below, under these licences (texts/<name>.txt).",
    ]
    texts, seen = {"LGPL-3.0-only", "GPL-3.0-only"}, set()
    for module, parts in modules:
        extracted = {e["licenseId"]: e["extractedText"] for e in parts.get("hasExtractedLicensingInfos", [])}
        for p in parts["packages"]:
            # Bootstrap is linked into Qt's build tools, which aren't in the bundle.
            if "_Attribution_" not in p["name"] or p["name"].startswith("Bootstrap"):
                continue
            title = field(p.get("comment"), "Name") or p["name"].split("_Attribution_")[1]
            licence = p["licenseConcluded"]
            copyright_text = (p.get("copyrightText") or "").strip()
            if (title, copyright_text) in seen:
                continue
            seen.add((title, copyright_text))
            release = p.get("versionInfo", "")
            text += ["", "-" * 80, title + (f" {release}" if release not in ("", "unknown") else "") + f" (in {module})",
                     field(p.get("comment"), "Qt usage"), f"Licence: {licence}", "",
                     copyright_text]
            for i in ids(licence):
                if i in extracted:
                    text += ["", extracted[i].strip()]
                else:
                    texts.add(text_of(i))
    return {"name": "Qt", "version": version, "licence": "LGPL-3.0-only",
            "source": f"https://download.qt.io/archive/qt/{version.rsplit('.', 1)[0]}/{version}/",
            "files": mine, "text": "\n".join(text), "texts": texts}, set(mine)


# ---- the two built apart from Ubuntu's packages ---------------------------------------------

def icu(files):
    major = {re.search(r"\.so\.(\d+)", f.name).group(1) for f in files}
    if len(major) != 1:
        raise Problem(f"ICU libraries of more than one version: {sorted(major)}")
    major = major.pop()
    notice = OURS / f"icu-{major}.txt"
    if not notice.exists():
        raise Problem(f"Qt now brings ICU {major}: add its LICENSE as {notice.relative_to(ROOT)}, "
                      f"from https://github.com/unicode-org/icu (icu4c/LICENSE)")
    return {"name": "ICU", "version": major, "licence": "Unicode licence",
            "source": f"https://github.com/unicode-org/icu/releases (ICU {major})",
            "files": files, "text": notice.read_text(encoding="utf-8"), "texts": set()}


def libarchive(source, files):
    version = re.search(r"^version=(\S+)", (ROOT / "packaging/ci/build-libarchive.sh").read_text(), re.M).group(1)
    return {"name": "libarchive", "version": version, "licence": "BSD-2-Clause",
            "source": f"https://github.com/libarchive/libarchive/releases/tag/v{version}",
            "files": files, "text": (source / "COPYING").read_text(encoding="utf-8"), "texts": set()}


# ---- the rest, from the package each came from ----------------------------------------------

def debian(files):
    packages = {}
    for f in files:
        owners = sorted({line.split(":")[0] for line in run("dpkg", "-S", f"*/{f.name}").splitlines()
                         if line.endswith("/" + f.name)})
        if len(owners) != 1:
            raise Problem(f"{f.name}: " + (f"in {', '.join(owners)}" if owners else "no package has it"))
        packages.setdefault(owners[0], []).append(f)
    out = []
    for package, mine in packages.items():
        notice = pathlib.Path("/usr/share/doc") / package / "copyright"
        if not notice.exists():
            raise Problem(f"{package} ({mine[0].name}) has no {notice}")
        text = notice.read_text(encoding="utf-8", errors="replace")
        version, source, source_version = run(
            "dpkg-query", "-W", "-f", r"${Version}\n${source:Package}\n${source:Version}\n", package).split("\n")[:3]
        # What it names without repeating: Debian keeps one copy for every package.
        texts = {t.rstrip(".") for t in re.findall(r"/usr/share/common-licenses/([\w.+-]+)", text)}
        short = sorted(set(re.findall(r"^License: *(\S.*)$", text, re.M)), key=str.lower)
        out.append({"name": package, "version": version, "licence": ", ".join(short) if len(short) <= 3 else "",
                    "source": f"https://launchpad.net/ubuntu/+source/{source}/{source_version}",
                    "files": mine, "text": text, "texts": texts})
    return out


def msys2(bundle, files):
    prefix = os.environ.get("MINGW_PREFIX", "/ucrt64")
    package_prefix = os.environ.get("MINGW_PACKAGE_PREFIX", "mingw-w64-ucrt-x86_64")
    packages = {}
    for f in files:
        # Where windeployqt took it from: DLLs from bin, QML modules and plugins from Qt's.
        inner = f.relative_to(bundle)
        folder = "bin" if len(inner.parts) == 1 else "share/qt6" if inner.parts[0] == "qml" else "share/qt6/plugins"
        owner = run("pacman", "-Qoq", f"{prefix}/{folder}/{inner.as_posix()}").strip()
        if not owner:
            raise Problem(f"{inner}: no MSYS2 package has {prefix}/{folder}/{inner.as_posix()}")
        packages.setdefault(owner, []).append(f)
    # Windows' path of an MSYS2 one, for a Python that doesn't know /ucrt64.
    root = pathlib.Path(run("cygpath", "-m", "/").strip() or "/")
    out, missing = [], []
    for package, mine in packages.items():
        info = dict(re.findall(r"^(\S[\w ]*?) *: (.*)$", run("pacman", "-Qi", package), re.M))
        inside = [n for n in run("pacman", "-Qlq", package).splitlines() if not n.endswith("/")]
        # ICU keeps its own beside its data (share/icu/<version>/LICENSE).
        notices = [root / n.lstrip("/") for n in
                   [n for n in inside if "/share/licenses/" in n]
                   or [n for n in inside if re.search(r"/(LICENSE|COPYING)(\.\w+)?$", n)]]
        licence = info.get("Licenses", "").replace("spdx:", "")
        name = package.removeprefix(package_prefix + "-")
        # A package that leaves its licence out (faad2, lz4 before 1.12): ours, from its source.
        if not notices and (OURS / f"{name}.txt").exists():
            notices = [OURS / f"{name}.txt"]
        if not notices:
            missing.append(f"{package} {info.get('Version', '')} ({mine[0].name}, {licence}) has no licence file: "
                           f"add its source's as {(OURS / name).relative_to(ROOT)}.txt")
            continue
        text = []
        for n in sorted(notices):
            text += ["-" * 80, n.name, "", n.read_text(encoding="utf-8", errors="replace"), ""]
        out.append({"name": name, "version": info.get("Version", ""), "licence": licence if len(licence) < 80 else "",
                    "source": f"https://packages.msys2.org/packages/{package}",
                    "files": mine, "text": "\n".join(text), "texts": set()})
    if missing:
        raise Problem("\n  ".join(missing))
    return out


# ---- writing them ---------------------------------------------------------------------------

def find_text(name):
    for path in (OURS / "texts" / f"{name}.txt", COMMON / name):
        if path.exists():
            return path
    raise Problem(f"the licence {name} is named but its text isn't in {OURS.relative_to(ROOT)}/texts")


def write(out, components):
    if out.exists():
        raise Problem(f"{out} is already there")
    (out / "texts").mkdir(parents=True)
    listed = []
    for c in sorted(components, key=lambda c: c["name"].lower()):
        file = re.sub(r"[^\w.+-]", "-", c["name"]) + ".txt"
        files = sorted({f.name for f in c["files"]}, key=str.lower)
        head = [f"{c['name']} {c['version']}".strip()]
        if c["licence"]:
            head.append(f"Licence: {c['licence']}")
        head += [f"Source:  {c['source']}"]
        if c["texts"]:
            head.append("Texts:   " + ", ".join(f"texts/{t}.txt" for t in sorted(c["texts"])))
        head += ["", "-" * 80, ""]
        tail = ["", "-" * 80, "Its files in this copy of Salvor:", *(f"  {f}" for f in files)]
        (out / file).write_text("\n".join(head + [c["text"].strip()] + tail) + "\n", encoding="utf-8")
        listed.append({"name": c["name"], "version": c["version"], "licence": c["licence"], "file": file})
    texts = sorted(set().union(*(c["texts"] for c in components)))
    for name in texts:
        shutil.copyfile(find_text(name), out / "texts" / f"{name}.txt")
    (out / "licences.json").write_text(json.dumps(
        {"components": listed, "texts": [{"name": t, "file": f"texts/{t}.txt"} for t in texts]},
        indent=1) + "\n", encoding="utf-8")
    return texts


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("kind", choices=("appimage", "msys2"))
    parser.add_argument("--bundle", type=pathlib.Path, required=True)
    parser.add_argument("--out", type=pathlib.Path, required=True)
    parser.add_argument("--qt", type=pathlib.Path, help="Qt's folder (appimage)")
    parser.add_argument("--libarchive", type=pathlib.Path, help="libarchive's source folder (appimage)")
    args = parser.parse_args()
    files = libraries(args.bundle)
    if not files:
        raise Problem(f"no libraries in {args.bundle}")
    if args.kind == "msys2":
        components = msys2(args.bundle, files)
    else:
        if not args.qt or not args.libarchive:
            parser.error("appimage needs --qt and --libarchive")
        component, mine = qt(args.qt, files)
        components, rest = [component], [f for f in files if f not in mine]
        for pattern, make in ((r"libicu", icu), (r"libarchive\.", lambda f: libarchive(args.libarchive, f))):
            some = [f for f in rest if re.match(pattern, f.name)]
            if some:
                components.append(make(some))
                rest = [f for f in rest if f not in some]
        components += debian(rest)
    texts = write(args.out, components)
    print(f"{len(files)} libraries from {len(components)} components, {len(texts)} licence texts:")
    for c in sorted(components, key=lambda c: c["name"].lower()):
        print(f"  {c['name']} {c['version']}: {len(c['files'])} ({c['licence'] or 'see its text'})")


if __name__ == "__main__":
    try:
        main()
    except Problem as problem:
        sys.exit(f"error: {problem}")
