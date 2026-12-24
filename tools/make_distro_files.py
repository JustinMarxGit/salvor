#!/usr/bin/env python3
"""Writes the distro packaging for one version of Salvor, from packaging/'s templates.

    python3 -I tools/make_distro_files.py --source salvor-0.2.0.tar.gz \\
        [--appimage Salvor-0.2.0-x86_64.AppImage] --out DIR

DIR gets:
    arch/salvor/PKGBUILD                  AUR, from source (the tarball's checksum)
    arch/salvor-bin/PKGBUILD + policy     AUR, the AppImage's files (only with --appimage)
    rpm/salvor.spec                       Fedora, openSUSE
    debian/                               Debian, Ubuntu (with a changelog for the version)
    obs/                                  the openSUSE Build Service: the spec, the PKGBUILD,
                                          and salvor.dsc + debian.tar.xz for its Debian builds
                                          (the tarball goes beside them)

The version comes from the tarball's name (tools/make_source_tarball.sh makes it). A test
version (0.2.0-test.3) becomes 0.2.0test.3 for pacman and 0.2.0~test.3 for rpm and dpkg,
so each sorts it before 0.2.0.
"""
import argparse
import email.utils
import hashlib
import re
import shutil
import sys
import tarfile
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PACKAGING = ROOT / "packaging"
APP_ID = "io.github.justinmarxgit.salvor"
# Where salvor-bin puts the AppImage's engine: the policy names it for pkexec.
BIN_ENGINE = "/opt/salvor/usr/bin/salvor-engine"
# Debian's changelog needs a maintainer with an address.
MAINTAINER = "Salvor project <salvor@packages.invalid>"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fill(template, values):
    text = template.read_text(encoding="utf-8")
    for key, value in values.items():
        text = text.replace(f"@{key}@", value)
    if left := re.findall(r"@[A-Z0-9_]+@", text):
        sys.exit(f"{template}: nothing to fill in for {', '.join(sorted(set(left)))}")
    return text


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    print(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--source", type=Path, required=True, help="salvor-<version>.tar.gz")
    ap.add_argument("--appimage", type=Path, help="Salvor-<version>-x86_64.AppImage, for salvor-bin")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    m = re.fullmatch(r"salvor-(\d+\.\d+\.\d+(?:-test\.\d+)?)\.tar\.gz", args.source.name)
    if not m:
        sys.exit(f"{args.source.name}: expected salvor-<version>.tar.gz, as tools/make_source_tarball.sh names it")
    version = m.group(1)
    tilde = version.replace("-", "~")
    values = {"VERSION": version, "RPM_VERSION": tilde, "SOURCE_SHA256": sha256(args.source)}
    out = args.out

    write(out / "arch/salvor/PKGBUILD", fill(PACKAGING / "arch/salvor/PKGBUILD.in", values))

    if args.appimage:
        want = f"Salvor-{version}-x86_64.AppImage"
        if args.appimage.name != want:
            sys.exit(f"{args.appimage.name}: expected {want}, the name salvor-bin downloads")
        policy = fill(PACKAGING / f"linux/{APP_ID}.policy.in", {"SALVOR_ENGINE_FULL_PATH": BIN_ENGINE})
        write(out / f"arch/salvor-bin/{APP_ID}.policy", policy)
        bin_values = dict(values, APPIMAGE_SHA256=sha256(args.appimage),
                          POLICY_SHA256=hashlib.sha256(policy.encode()).hexdigest())
        write(out / "arch/salvor-bin/PKGBUILD", fill(PACKAGING / "arch/salvor-bin/PKGBUILD.in", bin_values))

    write(out / "rpm/salvor.spec", fill(PACKAGING / "rpm/salvor.spec.in", values))

    debian = out / "debian"
    if debian.exists():
        shutil.rmtree(debian)
    # Contents only: the checkout may be on a drive without Unix permissions.
    for path in sorted((PACKAGING / "debian").rglob("*")):
        if path.is_file():
            target = debian / path.relative_to(PACKAGING / "debian")
            target.parent.mkdir(mode=0o755, parents=True, exist_ok=True)
            shutil.copyfile(path, target)
            target.chmod(0o755 if path.name == "rules" else 0o644)
    # The commit's date, which the tarball keeps, so the same tarball gives the same changelog.
    with tarfile.open(args.source) as tar:
        when = datetime.fromtimestamp(tar.getmember(f"salvor-{version}/SOURCE_COMMIT").mtime, timezone.utc)
    channel = "experimental" if "test" in version else "unstable"
    write(debian / "changelog",
          f"salvor ({tilde}-1) {channel}; urgency=medium\n\n"
          f"  * Salvor {version}: https://github.com/JustinMarxGit/salvor/releases/tag/v{version}\n\n"
          f" -- {MAINTAINER}  {email.utils.format_datetime(when)}\n")

    obs(out, version, tilde, args.source.name, when)
    return 0


def obs(out, version, tilde, tarball, when):
    """The Build Service's files: it builds rpm, Arch and Debian packages from one folder.
    For Debian it unpacks debian.tar.xz into the source (its "debtransform"), as the
    .dsc's DEBTRANSFORM-TAR line says."""
    folder = out / "obs"
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True)
    shutil.copyfile(out / "rpm/salvor.spec", folder / "salvor.spec")
    shutil.copyfile(out / "arch/salvor/PKGBUILD", folder / "PKGBUILD")

    control = (out / "debian/control").read_text(encoding="utf-8")
    m = re.search(r"^Build-Depends:\s*\n((?:[ \t].*\n)+)", control, re.M)
    if not m:
        sys.exit("packaging/debian/control: no Build-Depends")
    build_depends = ", ".join(d.strip().rstrip(",") for d in m.group(1).splitlines() if d.strip())
    write(folder / "salvor.dsc",
          "Format: 1.0\n"
          "Source: salvor\n"
          "Binary: salvor\n"
          "Architecture: any\n"
          f"Version: {tilde}-1\n"
          f"Maintainer: {MAINTAINER}\n"
          "Homepage: https://github.com/JustinMarxGit/salvor\n"
          f"Build-Depends: {build_depends}\n"
          f"DEBTRANSFORM-TAR: {tarball}\n")

    # The same files give the same archive: sorted, owned by root, dated by the commit.
    def tidy(info):
        info.uid = info.gid = 0
        info.uname = info.gname = "root"
        info.mtime = int(when.timestamp())
        return info
    # Without debian/source/format: debtransform makes a format 1.0 source package, and
    # 3.0 (quilt) would ask for an orig tarball named as Debian names them.
    with tarfile.open(folder / "debian.tar.xz", "w:xz", format=tarfile.PAX_FORMAT) as tar:
        for path in [out / "debian"] + sorted((out / "debian").rglob("*")):
            if path.relative_to(out / "debian").parts[:1] != ("source",):
                tar.add(path, arcname=str(path.relative_to(out)), recursive=False, filter=tidy)
    print(folder / "debian.tar.xz")


if __name__ == "__main__":
    sys.exit(main())
