# Building Salvor

Salvor is two programs: `salvor`, the window (Qt 6 and QML, needs Qt 6.8 or newer), and
`salvor-engine`, the TestDisk/PhotoRec core compiled without its text interface. The app runs as
you and starts the engine, with admin rights when you grant them. They talk as described in
[protocol.md](protocol.md). `-DSALVOR_BUILD_APP=OFF` builds only the engine, without Qt.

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
  e2fsprogs ntfs-3g libjpeg-turbo zlib util-linux-libs qt6-base qt6-declarative qt6-tools \
  libsodium faad2 libewf libarchive
```

`qt6-tools` has Qt's `lrelease` and `lupdate`, which build Salvor's translations into the
program and keep them up to date with the code ([translating.md](translating.md)).

libsodium checks the signatures on update feeds ([updates.md](updates.md)). With `minisign`
installed as well, the updater tests also check signatures made by the real tool.

FAAD2 decodes AAC sound, which **Fix a video file** reads to find where each sound frame of
an MP4 or MOV video ends. To build without it, configure with `-DSALVOR_WITH_FAAD=OFF`: such
a build leaves AAC sound out of the copies it makes. With `ffmpeg` installed, the
fix-video tests also play each copy through to check it.

libarchive unpacks RAR files, so that a RAR archive found in pieces is put back together
with each join proven by a file's checksum. To build without it, configure with
`-DSALVOR_WITH_LIBARCHIVE=OFF`: such a build follows a RAR archive only through files
stored as they are and keeps its packed files unchecked. With `bsdtar` (in libarchive's
tools: Arch's `libarchive`, Debian's and Ubuntu's `libarchive-tools`), the RAR tests also
check that the archives they write are read back as RAR.

The engine tests make small disk images and need `sfdisk`, `mkfs.vfat` and `mkfs.ext4`
(`util-linux`, `dosfstools`, `e2fsprogs`); with `mkntfs` (`ntfsprogs`) they also test NTFS on
GPT. With `ewfacquire` (in Arch's `libewf`, Debian's and Ubuntu's `ewf-tools`) they test
EnCase images, and with `mkfs.xfs` (`xfsprogs`) XFS. Tests whose tools are missing are
skipped.

**Debian and Ubuntu** (CI tests Ubuntu 22.04):

```sh
sudo apt install build-essential git cmake ninja-build python3-yaml \
  libext2fs-dev comerr-dev ntfs-3g-dev libjpeg-dev zlib1g-dev uuid-dev \
  qt6-base-dev qt6-declarative-dev qt6-tools-dev qt6-l10n-tools libsodium-dev libfaad-dev \
  libewf-dev libarchive-dev
```

CMake must be 3.25 or newer, and Qt 6.8 or newer: Debian 13 and Ubuntu 25.04 have both. On
older releases, run `pip install cmake aqtinstall`, then
`aqt install-qt linux desktop 6.8.3 linux_gcc_64 --outputdir ~/Qt` and add
`-DCMAKE_PREFIX_PATH=~/Qt/6.8.3/gcc_64` to the configure command. That is what CI does on
Ubuntu 22.04, the base of the AppImage, to check that Qt 6.8 still builds Salvor. The AppImage
itself is built there with Qt 6.11.3.

Ubuntu 22.04's own libarchive (3.6.0) can't unpack one of libarchive's RAR 4 test files, one
packed in several blocks. On 22.04, CI and the AppImage use libarchive 3.8.12 instead, built
from its published source (checked against a pinned SHA-256) by
`packaging/ci/build-libarchive.sh PREFIX WORKDIR`, which also builds `bsdtar` and needs
`curl`, `zlib1g-dev` and `liblzma-dev`. Run that, then `sudo ldconfig`, in place of installing
`libarchive-dev` and `libarchive-tools`.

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
~/.cache/salvor/build/dev/app/salvor              # the window
~/.cache/salvor/build/dev/app/salvor card.img     # open an image straight away
~/.cache/salvor/build/dev/engine/salvor-engine --version
sudo ~/.cache/salvor/build/dev/engine/salvor-engine --list-disks
```

Run from the build folder, the app uses the engine built beside it: the `dev` and `release`
presets turn on `SALVOR_ENGINE_FROM_BUILD` for that. Other builds leave it off, so a package
neither carries its build path nor runs a program from that path. Drives appear once you press
**Allow Salvor to read drives**, which asks for your password through polkit (`pkexec`). As a normal
user, `--list-disks` lists nothing.

## Windows

Build natively with [MSYS2](https://www.msys2.org/). In the **MSYS2 UCRT64** shell:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,zlib,libjpeg-turbo,libiconv,libsodium,faad2,libarchive,qt6-base,qt6-declarative,qt6-tools}
cmake --preset ci
cmake --build --preset ci
ctest --preset ci
```

MSYS2 has no packages for libntfs-3g or libext2fs, so this build can't browse NTFS or ext files
yet. Both will be built from source in CI.

Outside the MSYS2 shell the program needs its DLLs, plugins and QML modules beside it, plus
[`packaging/windows/qt.conf`](../packaging/windows/qt.conf), which tells Qt where they are. The
packages workflow (`.github/workflows/packages.yml`) shows the steps: the launcher
(`salvor-launcher.exe`, renamed `salvor.exe`) on top, the app in `app-<version>\`,
`windeployqt6`, then the remaining MSYS2 DLLs found with `ldd`. The installer is built from
that folder with Inno Setup ([`packaging/windows/salvor.iss`](../packaging/windows/salvor.iss)):

```sh
ISCC /DSalvorVersion=0.1.0 /DPayload=C:\path\to\Salvor-0.1.0-windows-x64 /Ooutput packaging\windows\salvor.iss
```

## Installing, for distro packages

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBEXECDIR=lib -DSALVOR_UPDATER=packaged
cmake --build build
DESTDIR="$PWD/stage" cmake --install build
```

`-DCMAKE_INSTALL_LIBEXECDIR=lib` is Arch's layout; leave it out where the distro uses
`/usr/libexec`. `SALVOR_UPDATER=packaged` makes the app leave updating to the package
manager: it still says when a new version is out, but doesn't replace its own files.

| Installed file | What it's for |
|---|---|
| `bin/salvor` | the app |
| `<libexecdir>/salvor/salvor-engine` | the engine. The app starts it, so it isn't on the PATH |
| `share/applications/salvor.desktop` | the app's entry in desktop menus |
| `share/icons/hicolor/*/apps/salvor.*` | its icon, in eight sizes and as an SVG |
| `share/metainfo/io.github.justinmarxgit.salvor.metainfo.xml` | its entry in software centres. The build lists the releases from `CHANGELOG.md` |
| `share/man/man1/salvor.1` | the man page |
| `share/polkit-1/actions/io.github.justinmarxgit.salvor.policy` | the admin prompt: "Salvor needs admin access to read your drives". Its `exec.path` is this install's engine |

pkexec uses that policy only when the app starts exactly the engine named in it, so the
build writes in the full path from `CMAKE_INSTALL_PREFIX` and `CMAKE_INSTALL_LIBEXECDIR`:
configure with the prefix the package installs to. Without the policy (the AppImage, or a
build that isn't installed), polkit shows its generic prompt instead.

### Source tarball and packaging files

GitHub's own source downloads leave out `third_party/testdisk`, so packages build from
Salvor's source tarball instead:

```sh
tools/make_source_tarball.sh dist                 # dist/salvor-<version>.tar.gz
python3 -I tools/make_distro_files.py --source dist/salvor-*.tar.gz \
  [--appimage dist/Salvor-<version>-x86_64.AppImage] --out dist/packaging
```

The tarball holds the TestDisk commit Salvor records for its submodule, and
`SOURCE_COMMIT`, which gives builds from it the commit in their build ID. The same commit
gives the same file. `make_distro_files.py` fills in the version and checksums in
`packaging/`'s templates:

| Written | For |
|---|---|
| `arch/salvor/PKGBUILD` | the AUR's `salvor`, built from the tarball |
| `arch/salvor-bin/PKGBUILD` | the AUR's `salvor-bin`: the AppImage's files in `/opt/salvor`, with a polkit policy for the engine there (only with `--appimage`) |
| `rpm/salvor.spec` | Fedora and openSUSE |
| `debian/` | Debian 13 and Ubuntu 25.04 or later (Qt 6.8 or newer) |
| `obs/` | the openSUSE Build Service: the spec, the PKGBUILD, and `salvor.dsc` with `debian.tar.xz` for its Debian builds |

A test version, `0.2.0-test.3`, becomes `0.2.0test.3` for pacman and `0.2.0~test.3` for rpm
and dpkg, which each sort before `0.2.0`. The Test build builds every package in a clean
container, installs it in a fresh one and starts it there
([`distro-packages.yml`](../.github/workflows/distro-packages.yml),
`packaging/ci/packages.sh`). Debian's files name `salvor@packages.invalid` as the
maintainer until the project has an address for it.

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
| libewf | EnCase (E01) images. On by default on Linux, where a missing libewf stops the configure (`-DSALVOR_WITH_EWF=OFF` builds without it); off on Windows, where MSYS2 has no libewf yet |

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

**What a package installs.** Needs `appstreamcli`, `desktop-file-validate`, `xmllint`, `groff`
and polkit (for its DTD).

```sh
python3 -I tools/check_install.py "$PWD/stage"     # after the install above
```

Every file in the table above is there and passes its own validator, the policy names the
installed engine, the installed app finds that engine, and the engine starts.

**Search index.** Ctrl K search reads `app/resources/search-index.json`, which is generated from
the feature map. After changing `feature-map.yaml`, regenerate it; CI fails if it's out of date.

```sh
python3 -I tools/make_search_index.py
```

## Screenshots

For reviewing the design in light and dark without clicking through by hand, the app can save
a picture of its window and quit. It renders without a screen when run with the offscreen
platform:

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
  SALVOR_SCREENSHOT=overview.png SALVOR_DEV_THEME=dark \
  ~/.cache/salvor/build/dev/app/salvor card.img
```

| Variable | |
|---|---|
| `SALVOR_SCREENSHOT` | Save the window to this PNG file once it has settled, then quit. Other windows open then, such as Qt's own folder picker, are saved beside it as `<name>-2.png`, `<name>-3.png`, ... |
| `SALVOR_SCREENSHOT_DELAY` | How long to wait first, in milliseconds (default 3000). |
| `SALVOR_DEV_THEME` | `light` or `dark`, whatever the setting says. |
| `SALVOR_DEV_TAB` | The tab to show for the drive or image named on the command line, e.g. `partitions`. |
| `SALVOR_DEV_PANEL` | `activity`, `help`, or `settings:<category>`, e.g. `settings:about`; `settings:deep-scan:pick` also opens the save folder's picker; `settings:about:licences[:<name>]` opens the licences, at that one; `identify:<folder>` runs Identify files on a folder; `commandline` opens Help → Command-line tools; `table:<type>` opens the drive's Change partition table type with a type picked, e.g. `table:none`. |
| `SALVOR_DEV_SEARCH` | Type this into the search box. |
| `SALVOR_DEV_UPDATE` | Show an update state for a made-up version 9.9.0: `available`, `downloading`, `ready`, `installing`, `rolledback`, `failed` or `disabled`; or `versions` / `versions-windows` for a made-up list under Settings → Updates → Another version (an AppImage / a portable copy). Uses throwaway settings. |
| `SALVOR_DEV_UPDATE_PENDING` | With `versions`: ask about going back to this version, as if its Go back button had been pressed. |
| `SALVOR_DEV_UPDATE_CHOSEN` | With `versions+downloading` or `versions+ready`: show, under the list, what this chosen version is doing. |
| `SALVOR_DEV_PARTITION` | Pick this partition (its number on the map) once the drive or image is open. |
| `SALVOR_DEV_SIZE` | The window's size, e.g. `1280x1600` for a long page. |
| `SALVOR_DEV_DEEPSCAN_FOLDER` | Where searches keep their lists (`<folder>/searches`, instead of Salvor's cache), and the folder a Deep scan that saves every file saves into. It must be on a drive, not in memory: Salvor refuses a tmpfs folder such as `/tmp` on many Linux systems. |
| `SALVOR_DEV_DEEPSCAN_START` | `1` starts the scan as soon as it can. |
| `SALVOR_DEV_GUIDE` | The guided recovery at a step: `<step>[:<situation>[:<kinds>]]`, with the image on the command line as its drive. Steps `situation`, `drive`, `kinds`, `search`; situations and kinds as in `app/qml/guide/guide.mjs`, e.g. `search:deleted:photos,video`. With `SALVOR_DEV_DEEPSCAN_START=1` the search runs and the guide moves on to the files found. |
| `SALVOR_DEV_FOUND` | Steps for the found-files list once it has files, separated by `;`: `select:<row>`, `choose:<row>`, `rename:<row>:<new name>` (without the extension), `show:<row>` (a copy in the details pane), `ask` (Save, as the button does), `pick` (the save dialog's folder picker) or `save:<folder>` (save the chosen files there without asking). E.g. `rename:0:Holiday at the lake;choose:2;ask`. |

A screenshot run reads your settings as usual but throws away whatever it changes, so a
development aid never becomes your own setting. For runs that don't depend on your settings,
point `XDG_CONFIG_HOME` at a scratch folder; point `XDG_DATA_HOME` at one too, so the run
doesn't add to your own log, and `XDG_CACHE_HOME`, so its searches stay out of your own
(or set `SALVOR_DEV_DEEPSCAN_FOLDER`). Keep all three on a drive, not in `/tmp`.
