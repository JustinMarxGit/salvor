# Updates

Salvor checks for new versions itself, and the AppImage and Windows copies install them
themselves. This page says how that works and why it can be trusted. The code is in
`app/src/updater/`; its tests are `tests/app/tst_updater.cpp`.

## What the user sees

- Once a day Salvor downloads a small file, the **feed**, that names the newest version on
  its channel. It looks 15 seconds after it starts and then every hour, and checks when the
  last check was more than a day ago. Settings → Updates → *Check now* checks at once, and
  the daily check can be turned off there.
- **Channels:** *Releases* (`stable`) or *Test builds* (`test`). A test build follows test
  builds until told otherwise. The test feed also names a release when it is newer than the
  latest test build, so nobody on test builds is left behind.
- A newer version shows a strip under the title bar: *What's new*, *Download*, *Later*.
  Nothing is downloaded or installed until the user says so. *Later* hides the strip until a
  newer version comes out; Settings → Updates still offers it.
- Once downloaded and checked: *Restart now*. The new version starts; when it is running
  properly the old one closes. If it doesn't start properly, the old version is put back
  and the strip says so.
- Nothing about the user or their drives is sent. The request carries Salvor's version in
  its User-Agent (`Salvor/0.1.0`); GitHub sees the IP address, as for any download.
- **Another version** (Settings → Updates, AppImage and Windows copies): *Show the
  versions* reads GitHub's list of releases
  (`https://api.github.com/repos/<owner>/<repo>/releases`) and shows those that carry this
  kind of copy's file and its `.minisig`; a stable copy sees releases only. *Install* or
  *Go back* (after a warning) downloads one. *Install from a file…* takes a release file the
  user downloaded, with its `.minisig` beside it. Either way the file then waits for
  *Restart now*. Going back sets `dismissed` to the version left, so the older copy
  doesn't put up a strip for it straight away. Only an AppImage can go back: the Windows
  launcher always starts the newest `app-<version>` folder, so Windows copies are told to
  uninstall and install the older version from its release page.

## How each kind of copy updates

| Copy | How Salvor knows | Update |
|---|---|---|
| AppImage | the AppImage runtime sets `APPIMAGE`, and Salvor runs inside its mount | replaces the AppImage file; rollback below |
| Windows portable | `app-<version>\` folders beside the launcher, and a `salvor.ini` | unpacks the new version's folder beside the old one; Windows below |
| Windows installed | `app-<version>\` folders beside the launcher, and the uninstaller | runs the new installer, which adds the new version's folder; Windows below |
| Package manager | built with `-DSALVOR_UPDATER=packaged` | Salvor only tells the user; the package manager updates it |
| Anything else | (a build folder, an unzipped test build) | Salvor tells the user and links the release page |

### AppImage

The new AppImage is downloaded beside the running one, hidden (`.Salvor-0.2.0-x86_64.AppImage`,
arriving as `….part`), so it lands on the drive it will run from. *Restart now* then:

1. checks the downloaded file's size and SHA-256 again;
2. renames the running AppImage to `.<name>.previous` and the new one to the old name, so
   menus and shortcuts keep working (both are `rename(2)`, which is atomic);
3. starts the new AppImage with `--update-pipe <socket>` and waits up to 90 seconds;
4. when the new version reports **healthy**, deletes `.previous` and closes;
5. if it reports a problem, closes, or says nothing in time, stops it, renames `.previous`
   back, and remembers that version as failed, so it isn't offered again on its own.

Nothing that points into the old AppImage's mount (`APPDIR`) is passed to the new one: that
mount goes away when the old copy closes.

### Windows

A Windows copy is a folder with a small launcher, `salvor.exe`, and one folder per
version beside it:

```
Salvor\
  salvor.exe          the launcher (app/launcher/launcher.c)
  app-0.1.0\          Salvor 0.1.0: salvor.exe, salvor-engine.exe, Qt's files
  app-0.2.0\          Salvor 0.2.0, added by an update
  salvor.ini          portable copies only: settings, kept beside the program
```

The launcher starts the newest `app-<version>\salvor.exe` and passes its command line on.
Shortcuts, the Start menu and a pinned taskbar icon all point at the launcher, so they
keep working when an update adds a folder; Salvor's windows tell the taskbar so
(`app/src/WindowsShell.cpp`). The launcher skips the version recorded as failed (below)
while an older one is there.

**Portable** (the zip): the update is the new version's zip, downloaded into `updates\` in
the Salvor folder. *Restart now*:

1. checks the zip's size and SHA-256 again;
2. unpacks it with Windows' own `tar.exe` and moves its `app-<version>\` into the Salvor
   folder. If the release has a different launcher, the running one is renamed to
   `salvor.exe.old` (Windows allows that; the next launch deletes it) and the new one
   takes its place;
3. starts the new version with `--update-pipe <pipe>` and waits up to 90 seconds, as for
   the AppImage;
4. when it reports **healthy**, closes. The old version's folder stays until a later
   start tidies up: the folder of the version before this one is kept, older ones go;
5. if it reports a problem, closes, or says nothing in time, stops it, removes its folder
   and records it as failed.

**Installed** (the setup program): the update is the new installer, downloaded into the
user's own app data (`%LOCALAPPDATA%\Salvor\Salvor\updates`). *Restart now* holds the file
open so it can't be changed, checks it again, and runs it with `/SILENT`; Windows asks
for administrator permission. The installer adds the new `app-<version>\` under Program
Files and leaves the running one alone; then the same hand-over as above. A failed
version's folder can't be removed without permission, so it stays, skipped by the
launcher, until the next installer removes it.

**Failed versions:** `updates/failedVersions` in Salvor's settings, the last eight,
separated by spaces: `salvor.ini` for a portable copy, otherwise the registry,
`HKEY_CURRENT_USER\Software\Salvor\Salvor\updates`. The launcher reads them from the same
place and skips them all, so two failed updates in a row still leave the last good version
running. A version that later starts properly is taken off the list.

### The health report

A version started by an update connects to the socket (a named pipe on Windows) at once and
writes one line at a time:

| Line | Meaning |
|---|---|
| `hello <version>` | it has started |
| `healthy` | its window has drawn a frame and its engine has answered the handshake |
| `unhealthy <why>` | something it needs didn't work (for now: the engine) |

The pipe is made so only the same user can connect (`app/src/updater/UpdateHealth.cpp`
writes; `Updater.cpp` listens).

## Why it can be trusted

- **Signed feed.** Each feed is signed with [minisign](https://jedisct1.github.io/minisign/)
  (Ed25519). The public keys are compiled into Salvor from
  [`packaging/update-keys.txt`](../packaging/update-keys.txt): nothing at run time (a file,
  an environment variable) can add one. Two keys are listed, the main key and an offline
  backup, so a lost or leaked main key can be replaced without stranding anyone. A build
  without keys can't check for updates and says so in Settings → Updates.
- **Pinned downloads.** The signed feed gives each download's name, size and SHA-256, and its
  address must be exactly `https://github.com/JustinMarxGit/salvor/releases/download/v<version>/<name>`:
  a release of this project, nothing that climbs out of it. More bytes than the feed says
  stop the download; a different hash deletes it.
- **No going back.** A feed older than the newest one Salvor has seen on that channel is
  refused, so an old feed served again can't hold back a fix. Salvor never installs a
  version older than itself, unless the user picks one under *Another version* and
  confirms.
- **Chosen versions are signed too.** GitHub's list isn't signed, so Salvor trusts nothing
  in it but the size limit. A chosen file is checked against its own `.minisig` with the
  same keys, and the signature's trusted comment, `salvor <version> <file name>` (written by
  the release workflow), must name exactly the version chosen and this kind of copy's file
  name. A signed file for another version or another kind of copy, renamed, is refused.
  The signature and the SHA-256 are worked out over the same bytes, and the file is
  checked again just before it is installed.
- **Never onto a drive being recovered.** The download and the AppImage swap are refused when
  the folder is on the drive open in Salvor, including through LUKS, LVM or RAID
  (`SameDrive.cpp` follows sysfs on Linux and volume extents on Windows).
- **Signed in one place.** Feeds are signed only by the release workflow, in a protected
  GitHub environment that holds the secret key and waits for approval
  ([releasing.md](releasing.md)). The feeds are made by `tools/make_update_feed.py`; CI makes
  one with a throwaway key on every push and checks it with Salvor's own feed reader.

## The feed

`feeds/<channel>.json`, served as assets of the GitHub release tagged `feeds`:

```json
{
  "feed": "{\"format\":1,\"channel\":\"stable\",\"version\":\"0.2.0\",...}",
  "minisig": "untrusted comment: ...\nRUT...\ntrusted comment: salvor feed stable 0.2.0\n..."
}
```

`feed` is the signed text itself, kept as a string so its bytes are exactly the ones signed.
Inside it:

```json
{
  "format": 1,
  "channel": "stable",
  "version": "0.2.0",
  "date": "2026-12-20T10:00:00Z",
  "notes": "https://github.com/JustinMarxGit/salvor/releases/tag/v0.2.0",
  "assets": {
    "linux-x86_64-appimage": {
      "name": "Salvor-0.2.0-x86_64.AppImage",
      "url": "https://github.com/JustinMarxGit/salvor/releases/download/v0.2.0/Salvor-0.2.0-x86_64.AppImage",
      "size": 151234567,
      "sha256": "64 lowercase hex digits"
    },
    "windows-x64-portable": { "...": "..." },
    "windows-x64-setup": { "...": "..." }
  }
}
```

A feed with a higher `format` is refused with "download the new version from the website",
so the format can change later without old copies misreading it.

## Build settings

| CMake setting | Default | |
|---|---|---|
| `SALVOR_UPDATER` | `self` | `packaged` for distribution packages, `off` for no updater at all |
| `SALVOR_UPDATE_FEED_URL` | `https://github.com/JustinMarxGit/salvor/releases/download/feeds/{channel}.json` | |
| `SALVOR_RELEASES_URL` | `https://github.com/JustinMarxGit/salvor/releases/download/` | every download must start with this |
| `SALVOR_UPDATE_KEYS` | `packaging/update-keys.txt` | |

A fork that publishes its own releases sets all three addresses and lists its own keys.

## Making the keys

Run once, on your own computer, before the first tagged build. The secret key never goes
into the repository.

```sh
minisign -G -E -W -p main.pub -s main.key     # the main key: its secret goes to the release workflow
minisign -G -E -p backup.pub -s backup.key    # the backup: asks for a password; keep it offline
```

`-E` asks for Ed25519 keys, which Salvor checks with libsodium. minisign 2.0 and newer
otherwise make post-quantum SLH-DSA keys, which Salvor can't read yet; minisign 0.12 and
older make Ed25519 keys anyway and don't know `-E`, so leave it out there.

`-W` leaves the main key without a password, because the release workflow signs with it
unattended. GitHub keeps it as a secret of the protected `release` environment; once it is
there, delete `main.key` from your computer (`shred -u main.key`). The backup key keeps its
password and stays offline, on a USB stick in a drawer: it is only needed if the main key
is lost or leaked ([releasing.md](releasing.md)).

Put the second line of each `.pub` file (it starts with `RW`) into
`packaging/update-keys.txt`, main first.

## What Salvor remembers

In its settings (`salvor.ini` for a portable copy), under `updates/`: `channel`,
`autoCheck`, `lastChecked`, `newestSeen/<channel>`, `dismissed` (the version *Later* was
pressed for) and `failedVersions` (the versions that didn't start).

## Trying it without a release

`SALVOR_DEV_UPDATE=available` (or `downloading`, `ready`, `installing`, `rolledback`,
`failed`, `disabled`) shows that state for a made-up version 9.9.0, with throwaway settings;
see [building.md](building.md). `versions` (an AppImage) or `versions-windows` (a portable
copy) shows a made-up list under *Another version*, and `SALVOR_DEV_UPDATE_PENDING=<version>`
the question asked before going back. The tests run the whole path (feed, download, hand-over and
rollback) against releases kept in a folder.
