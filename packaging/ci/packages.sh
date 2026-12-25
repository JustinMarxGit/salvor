#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds a distro package of Salvor in a clean container, then installs it in another
# and checks it starts. Used by .github/workflows/distro-packages.yml:
#
#   packaging/ci/packages.sh build DISTRO      in a container with build tools
#   packaging/ci/packages.sh install DISTRO    in a fresh container of the same distro
#
# DISTRO: arch, arch-bin, fedora, opensuse or debian. Run from the checkout, with
# dist/ holding the source tarball (tools/make_source_tarball.sh), the AppImage for
# arch-bin, and dist/packaging from tools/make_distro_files.py. Packages go to
# dist/out/DISTRO, the window's pictures to dist/out/DISTRO/screenshots.
set -euo pipefail

step=${1:?usage: packages.sh build|install DISTRO}
distro=${2:?usage: packages.sh build|install DISTRO}
work=$PWD
out="$work/dist/out/$distro"
tarball=$(ls "$work"/dist/salvor-*.tar.gz)

build_arch() {
    local dir=$1 source=$2
    pacman -Syu --noconfirm --needed base-devel
    # shellcheck disable=SC1090
    (source "$dir/PKGBUILD"; pacman -S --noconfirm --needed "${depends[@]}" "${makedepends[@]}")
    useradd -m builder
    cp -r "$dir" /home/builder/pkg
    # Already here, so makepkg doesn't download it.
    cp "$source" /home/builder/pkg/
    chown -R builder /home/builder/pkg
    # makepkg won't run as root.
    su builder -c 'cd ~/pkg && makepkg --noconfirm'
    mkdir -p "$out"
    find /home/builder/pkg -maxdepth 1 -name '*.pkg.tar.zst' ! -name '*-debug-*' -exec cp {} "$out/" \;
}

build_rpm() {
    local spec="$work/dist/packaging/rpm/salvor.spec" top=/root/rpmbuild
    mkdir -p "$top/SOURCES"
    cp "$tarball" "$top/SOURCES/"
    if command -v dnf >/dev/null; then
        dnf -y install rpm-build 'dnf-command(builddep)'
        dnf -y builddep "$spec"
    else
        zypper -n install rpm-build
        local needs=()
        mapfile -t needs < <(rpmspec -q --buildrequires "$spec")
        zypper -n install "${needs[@]}"
    fi
    rpmbuild --define "_topdir $top" -bb "$spec"
    mkdir -p "$out"
    find "$top/RPMS" -name 'salvor-[0-9]*.rpm' -exec cp {} "$out/" \;
}

build_debian() {
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    apt-get install -y --no-install-recommends build-essential devscripts equivs
    local version src
    version=$(basename "$tarball" .tar.gz)
    version=${version#salvor-}
    mkdir -p /build
    cp "$tarball" "/build/salvor_${version//-/\~}.orig.tar.gz"
    tar xzf "$tarball" -C /build
    src="/build/salvor-$version"
    cp -r "$work/dist/packaging/debian" "$src/debian"
    (cd "$src" && mk-build-deps -i -r -t 'apt-get -y --no-install-recommends' debian/control)
    (cd "$src" && dpkg-buildpackage -b -us -uc)
    mkdir -p "$out"
    find /build -maxdepth 1 -name 'salvor_*.deb' -exec cp {} "$out/" \;
}

install_package() {
    case $distro in
    arch)
        pacman -Syu --noconfirm
        pacman -U --noconfirm "$out"/*.pkg.tar.zst
        ;;
    arch-bin)
        pacman -Syu --noconfirm
        pacman -U --noconfirm "$out"/*.pkg.tar.zst
        # The AppImage's Qt has only the X11 display plugin.
        pacman -S --noconfirm --needed xorg-server-xvfb xorg-xauth
        ;;
    fedora) dnf -y install "$out"/*.rpm ;;
    opensuse) zypper -n --no-gpg-checks install --allow-unsigned-rpm "$out"/*.rpm ;;
    debian)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update
        apt-get install -y "$out"/*.deb
        ;;
    esac
}

# Does the installed Salvor start? Its engine, TestDisk's and PhotoRec's command lines,
# the polkit policy for the engine it starts, the window, and Qt's own folder picker
# (QtQuick.Dialogs, which a missing QML module would break).
smoke_test() {
    local tmp shots run
    tmp=$(mktemp -d)
    shots="$out/screenshots"
    mkdir -p "$shots"
    export XDG_CONFIG_HOME="$tmp/config" XDG_DATA_HOME="$tmp/data" XDG_CACHE_HOME="$tmp/cache"
    export QT_QUICK_BACKEND=software
    if [ "$distro" = arch-bin ]; then
        run=(xvfb-run -a -s "-screen 0 1280x900x24")
    else
        export QT_QPA_PLATFORM=offscreen
        run=()
    fi

    "${run[@]}" salvor --version
    local engine
    engine=$("${run[@]}" salvor --engine-path)
    echo "The app starts $engine"
    "$engine" --version | tee "$tmp/version"
    if grep -E '(ext2fs|ntfs|jpeg|zlib|archive) none' "$tmp/version"; then
        echo "The engine was built without a library it needs" >&2
        exit 1
    fi
    "$engine" testdisk /version | grep TestDisk
    "$engine" photorec /version | grep PhotoRec
    grep -F ">$engine</annotate>" /usr/share/polkit-1/actions/io.github.justinmarxgit.salvor.policy
    command -v pkexec

    SALVOR_SCREENSHOT="$shots/window.png" SALVOR_SCREENSHOT_DELAY=1500 "${run[@]}" salvor
    test -s "$shots/window.png"
    SALVOR_DEV_PANEL=settings:deep-scan:pick SALVOR_SCREENSHOT="$shots/picker.png" "${run[@]}" salvor
    test -s "$shots/picker-2.png"
    echo "Salvor's $distro package installs and starts"
}

case "$step:$distro" in
build:arch) build_arch "$work/dist/packaging/arch/salvor" "$tarball" ;;
build:arch-bin) build_arch "$work/dist/packaging/arch/salvor-bin" "$(ls "$work"/dist/Salvor-*-x86_64.AppImage)" ;;
build:fedora | build:opensuse) build_rpm ;;
build:debian) build_debian ;;
install:*)
    install_package
    smoke_test
    ;;
*)
    echo "packages.sh: unknown step or distro: $step $distro" >&2
    exit 2
    ;;
esac
