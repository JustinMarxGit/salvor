#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Puts a release's PKGBUILDs on the AUR: salvor (from source) and salvor-bin (the
# AppImage's files). Run by release.yml for a release (never a test build), in an Arch
# container, after the GitHub release is published, since both PKGBUILDs download from it.
#
#   packaging/ci/publish-aur.sh DIR [--dry-run]
#
# DIR is tools/make_distro_files.py's output. AUR_SSH_KEY must hold the private key of an
# SSH key added to the AUR account that maintains both packages (docs/releasing.md). With
# --dry-run nothing is sent: each package's commit is made in an empty repository and
# shown, which the Test build runs to check the PKGBUILDs and .SRCINFO.
set -euo pipefail

dir=${1:?usage: publish-aur.sh DIR [--dry-run]}
dry=${2:-}
dir=$(cd "$dir" && pwd)
version=$(sed -n 's/^_version=//p' "$dir/arch/salvor/PKGBUILD")

# The AUR's host key, as https://aur.archlinux.org lists it (SHA256:RFzBCUItH9LZS0cKB5UE6ceAYhBD5C8GeOBip8Z11+4).
known_host='aur.archlinux.org ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIEuBKrPzbawxA/k2g6NcyV5jmqwJ2s+zpgZGZ7tpLIcN'

pacman -Syu --noconfirm --needed base-devel git openssh
# makepkg won't run as root, not even to write .SRCINFO.
id builder >/dev/null 2>&1 || useradd -m builder
work=$(mktemp -d)
chown builder "$work"

if [ "$dry" != --dry-run ]; then
    if [ -z "${AUR_SSH_KEY:-}" ]; then
        echo "AUR_SSH_KEY is empty" >&2
        exit 1
    fi
    umask 077
    printf '%s\n' "$AUR_SSH_KEY" >"$work/key"
    printf '%s\n' "$known_host" >"$work/known_hosts"
    umask 022
    chown builder "$work/key" "$work/known_hosts"
    export GIT_SSH_COMMAND="ssh -i $work/key -o IdentitiesOnly=yes -o UserKnownHostsFile=$work/known_hosts -o StrictHostKeyChecking=yes"
fi

for pkg in salvor salvor-bin; do
    src="$dir/arch/$pkg"
    if [ ! -f "$src/PKGBUILD" ]; then
        echo "No $pkg PKGBUILD in $dir/arch (salvor-bin needs make_distro_files.py --appimage)" >&2
        [ "$dry" = --dry-run ] && continue
        exit 1
    fi
    repo="$work/$pkg"
    if [ "$dry" = --dry-run ]; then
        su builder -c "git init -q -b master '$repo'"
    else
        # A package the AUR doesn't have yet comes as an empty repository; the push makes it.
        su builder -c "GIT_SSH_COMMAND='$GIT_SSH_COMMAND' git clone -q 'ssh://aur@aur.archlinux.org/$pkg.git' '$repo'"
    fi
    find "$repo" -mindepth 1 -maxdepth 1 ! -name .git -exec rm -r -- {} +
    cp "$src"/* "$repo/"
    chown -R builder "$repo"
    su builder -c "cd '$repo' && makepkg --printsrcinfo > .SRCINFO"
    su builder -c "cd '$repo' && git add -A"
    if [ "$dry" != --dry-run ] && su builder -c "cd '$repo' && git diff --cached --quiet"; then
        echo "$pkg: the AUR already has these files (a re-run)"
        continue
    fi
    su builder -c "cd '$repo' && git -c user.name='Salvor release workflow' \
        -c user.email='salvor@packages.invalid' commit -q -m 'Salvor $version'"
    if [ "$dry" = --dry-run ]; then
        echo "== $pkg: the commit the release would push"
        su builder -c "cd '$repo' && git show --stat --format='%s' HEAD && cat .SRCINFO"
    else
        su builder -c "cd '$repo' && GIT_SSH_COMMAND='$GIT_SSH_COMMAND' git push -q origin HEAD:master"
        echo "$pkg $version is on the AUR: https://aur.archlinux.org/packages/$pkg"
    fi
done
