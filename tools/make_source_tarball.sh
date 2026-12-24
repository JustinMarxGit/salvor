#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# The full source of the commit checked out, TestDisk included:
#
#   tools/make_source_tarball.sh OUTDIR    →  OUTDIR/salvor-<VERSION>.tar.gz
#
# GitHub's own "Source code" downloads leave out the third_party/testdisk submodule, so
# nothing builds from them; distro packages build from this one. It holds the commit
# Salvor's git checkout has recorded for the submodule (not whatever is checked out
# there), and SOURCE_COMMIT, from which the build takes the commit for its build ID.
# The same commit gives the same file, byte for byte.
set -eu

out=${1:?usage: tools/make_source_tarball.sh OUTDIR}
root=$(git -C "$(dirname "$0")/.." rev-parse --show-toplevel)
version=$(cat "$root/VERSION")
name="salvor-$version"
commit=$(git -C "$root" rev-parse HEAD)
when=$(git -C "$root" log -1 --format=%ct HEAD)
testdisk=$(git -C "$root" rev-parse HEAD:third_party/testdisk)

work=$(mktemp -d "${TMPDIR:-/tmp}/salvor-tarball.XXXXXX")
trap 'rm -r -- "${work:?}"' EXIT

git -C "$root" archive --format=tar --prefix="$name/" HEAD >"$work/salvor.tar"
git -C "$root/third_party/testdisk" archive --format=tar --prefix="$name/third_party/testdisk/" "$testdisk" \
    >"$work/testdisk.tar"
tar --concatenate --file="$work/salvor.tar" "$work/testdisk.tar"

mkdir "$work/$name"
printf '%s\n' "$commit" >"$work/$name/SOURCE_COMMIT"
tar --append --file="$work/salvor.tar" -C "$work" --owner=0 --group=0 --numeric-owner \
    --mtime="@$when" "$name/SOURCE_COMMIT"

mkdir -p "$out"
gzip -n -9 <"$work/salvor.tar" >"$out/$name.tar.gz"
echo "$out/$name.tar.gz"
