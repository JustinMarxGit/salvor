# Building Salvor

So far only the engine builds: `salvor-engine`, the TestDisk/PhotoRec core compiled without
its text interface. The Qt app follows in milestone M1, and this page will grow with it.

## Get the source

TestDisk comes in as a git submodule, so clone with it:

```sh
git clone --recurse-submodules https://github.com/JustinMarxGit/salvor.git
```

After a plain clone, run `git submodule update --init` instead.

## Linux

Install the tools and libraries. These are the packages CI uses.

**Arch:**

```sh
sudo pacman -S --needed base-devel git cmake ninja python python-yaml \
  e2fsprogs ntfs-3g libjpeg-turbo zlib util-linux-libs
```

**Debian and Ubuntu** (CI tests Ubuntu 22.04):

```sh
sudo apt install build-essential git cmake ninja-build python3-yaml \
  libext2fs-dev comerr-dev ntfs-3g-dev libjpeg-dev zlib1g-dev uuid-dev
```

CMake must be 3.25 or newer. Ubuntu 22.04 ships 3.22, so there run `pip install cmake` first.

Then configure, build and test:

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The `dev` preset builds in `~/.cache/salvor/build/dev`, outside the source folder, which keeps
build output off the drive holding the source (for example an NTFS drive with no Unix
permissions). The `ci` preset builds in `out/build/ci` inside the checkout instead.

Try it:

```sh
~/.cache/salvor/build/dev/engine/salvor-engine --version
sudo ~/.cache/salvor/build/dev/engine/salvor-engine --list-disks
```

`--list-disks` needs root to open drives. As a normal user it lists nothing.

## Windows

Build natively with [MSYS2](https://www.msys2.org/). In the **MSYS2 UCRT64** shell:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,zlib,libjpeg-turbo,libiconv}
cmake --preset ci
cmake --build --preset ci
ctest --preset ci
```

MSYS2 has no packages for libntfs-3g or libext2fs, so this build can't browse NTFS or ext files
yet. Both will be built from source in CI.

## Optional libraries

CMake finds these by itself and turns the matching TestDisk feature off when one is missing.
The configure output lists what it found.

| Library | What it adds |
|---|---|
| libntfs-3g | NTFS: browse and copy files, find deleted files, Deep scan of free space only |
| libext2fs, com_err | ext2/3/4: browse and copy files, Deep scan of free space only |
| libjpeg | Deep scan checks JPEG photos as it recovers them |
| zlib | Deep scan checks gzip and compressed Flash files |
| libuuid | new GUIDs when writing a GPT partition table |
| iconv | file name conversion on exFAT and NTFS (built into glibc on Linux) |
| libewf | E01 images. Off (`-DSALVOR_WITH_EWF=ON`) until the licence work in the plan is done |

ReiserFS file browsing isn't built: its library, libreiserfs, is unmaintained, and ReiserFS left
Linux in 6.13. Partition search and Deep scan still handle ReiserFS.

## Checks CI runs

**Feature map.** Needs Python 3 with PyYAML.

```sh
python3 -I tools/check_feature_map.py
```

It reads the TestDisk source and checks that every menu entry, `/cmd` keyword and
command-line option has a place in [`feature-map.yaml`](feature-map.yaml) (or a reason it
doesn't), that every PhotoRec format has a category in
[`format-categories.yaml`](format-categories.yaml), and that every place the core would talk to
a terminal is listed in [`ui-sites.yaml`](ui-sites.yaml). When TestDisk adds something, the
check names it. Place it in those files, or for new terminal calls run
`tools/check_feature_map.py --update-ui-sites` and then hook or waive each one.

**config.h parity.** Salvor's CMake build writes its own `config.h`. A missing or different macro
would quietly switch a TestDisk feature off, so CI compares it with the `config.h` that
TestDisk's own autotools build makes on the same system. To run it yourself you also need
autoconf, automake, libtool, gettext (autopoint) and pkg-config.

```sh
stock=$(tools/build_stock_testdisk.sh)     # builds stock TestDisk in ~/.cache/salvor/stock
python3 -I tools/check_config_parity.py ~/.cache/salvor/build/dev/engine/testdisk-config/config.h "$stock"
```
