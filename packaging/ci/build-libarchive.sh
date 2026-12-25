#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds libarchive for the AppImage, and for the Ubuntu 22.04 CI job, which tests what the
# AppImage carries. Ubuntu 22.04's own (3.6.0 with fixes backported) can't unpack a RAR 4
# file packed in several LZSS blocks, and the AppImage takes the libarchive it is built
# with, so a current release is built from its published source, with only what reading
# RAR needs (and bsdtar, which the tests read archives back with). Needs zlib and liblzma
# (Debian and Ubuntu: zlib1g-dev, liblzma-dev).
#
#   packaging/ci/build-libarchive.sh PREFIX WORKDIR
#
# WORKDIR must not hold src/ or build/ yet.
set -euo pipefail

version=3.8.12
sha256=6f7a14d9988277aa115ef9b6c83a4aaae8e0ff0aa5861ed1e743dbd81f4d7454

prefix=${1:?usage: build-libarchive.sh PREFIX WORKDIR}
work=${2:?usage: build-libarchive.sh PREFIX WORKDIR}
if [ -e "$work/src" ] || [ -e "$work/build" ]; then
    echo "$work already holds src/ or build/" >&2
    exit 1
fi
mkdir -p "$work/src"
curl -fsSL -o "$work/libarchive.tar.gz" \
    "https://github.com/libarchive/libarchive/releases/download/v$version/libarchive-$version.tar.gz"
echo "$sha256  $work/libarchive.tar.gz" | sha256sum -c -
tar -xzf "$work/libarchive.tar.gz" -C "$work/src" --strip-components=1

# RAR is read by libarchive's own code: no crypto libraries, no ACLs. zlib and liblzma
# are for bsdtar, which reads back the 7z archives the tests make (LZMA and LZMA2).
cmake -S "$work/src" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON \
    -DENABLE_TEST=OFF -DENABLE_TAR=ON -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_CNG=OFF -DENABLE_LIBB2=OFF \
    -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_LZMA=ON -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF \
    -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF \
    -DENABLE_LIBGCC=OFF -DENABLE_ACL=OFF -DENABLE_XATTR=OFF
cmake --build "$work/build"
cmake --install "$work/build"
echo "libarchive $version installed in $prefix"
