#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Sends a release to the openSUSE Build Service, which builds it for each distro the
# project has set up (docs/releasing.md) and serves them as repositories people add once:
# the spec for Fedora and openSUSE, the PKGBUILD for Arch, salvor.dsc with debian.tar.xz
# for Debian and Ubuntu. Run by release.yml for a release (never a test build), in an
# Arch container.
#
#   packaging/ci/publish-obs.sh DIR TARBALL
#
# DIR is tools/make_distro_files.py's output, TARBALL the release's source tarball. Needs
# OBS_USER, OBS_PASSWORD and OBS_PROJECT (the project, such as home:name:salvor).
set -euo pipefail

dir=$(cd "${1:?usage: publish-obs.sh DIR TARBALL}" && pwd)
tarball=$(realpath "${2:?usage: publish-obs.sh DIR TARBALL}")
version=$(sed -n 's/^_version=//p' "$dir/arch/salvor/PKGBUILD")
for name in OBS_USER OBS_PASSWORD OBS_PROJECT; do
    if [ -z "${!name:-}" ]; then
        echo "$name is empty" >&2
        exit 1
    fi
done

pacman -Syu --noconfirm --needed osc
work=$(mktemp -d)
umask 077
cat >"$work/oscrc" <<EOF
[general]
apiurl = https://api.opensuse.org

[https://api.opensuse.org]
user = $OBS_USER
pass = $OBS_PASSWORD
credentials_mgr_class = osc.credentials.PlaintextConfigFileCredentialsManager
EOF
umask 022
export OSC_CONFIG="$work/oscrc"
cd "$work"

# The first release makes the package in the project.
if ! osc meta pkg "$OBS_PROJECT" salvor >/dev/null 2>&1; then
    printf '<package name="salvor" project="%s">\n  <title>Salvor</title>\n  <description>Recover lost partitions and deleted files: TestDisk and PhotoRec in a window.</description>\n  <url>https://github.com/JustinMarxGit/salvor</url>\n</package>\n' \
        "$OBS_PROJECT" >"$work/meta.xml"
    osc meta pkg "$OBS_PROJECT" salvor -F "$work/meta.xml"
fi
osc checkout "$OBS_PROJECT" salvor
cd "$OBS_PROJECT/salvor"
# The last release's files go; files whose names start with _ are the project's own settings.
find . -maxdepth 1 -type f ! -name '_*' -delete
cp "$dir"/obs/* "$tarball" .
osc addremove
osc commit -m "Salvor $version"
echo "Salvor $version is on the Build Service: https://build.opensuse.org/package/show/$OBS_PROJECT/salvor"
