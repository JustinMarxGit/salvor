#!/bin/sh
# Builds stock TestDisk/PhotoRec with upstream's own autotools, from the exact commit
# the submodule points at, outside the source tree. Configured like salvor-engine:
# no ncurses, no Qt, no libreiserfs; libewf only with --with-ewf (salvor-engine has it
# on Linux, not on Windows).
#
# Used for the config.h parity check (tools/check_config_parity.py) and, later, the
# differential tests: the same disk images through the stock tools and salvor-engine.
#
# Usage: tools/build_stock_testdisk.sh [OUT_DIR [--with-ewf]]
#        OUT_DIR defaults to ~/.cache/salvor/stock
# Prints the path of the generated config.h.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-${XDG_CACHE_HOME:-$HOME/.cache}/salvor/stock}
ewf=--without-ewf
if [ "${2:-}" = "--with-ewf" ]; then
  ewf=--with-ewf
fi

rm -rf "$out"
mkdir -p "$out/src"
git -C "$root/third_party/testdisk" archive HEAD | tar -x -C "$out/src"
cd "$out/src"

export LC_ALL=C
# -f: upstream's config/config.rpath is older than current gettext's, and autopoint
# refuses to replace it without force. This tree is a throwaway copy.
autoreconf -fi >"$out/autoreconf.log" 2>&1 || { tail -20 "$out/autoreconf.log"; exit 1; }
./configure --without-ncurses --disable-qt "$ewf" --without-reiserfs \
  >"$out/configure.log" 2>&1 || { tail -20 "$out/configure.log"; exit 1; }
make -j"$(nproc 2>/dev/null || echo 2)" >"$out/make.log" 2>&1 || { tail -30 "$out/make.log"; exit 1; }

echo "$out/src/config.h"
