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

## How each kind of copy updates

| Copy | How Salvor knows | Update |
|---|---|---|
| AppImage | the AppImage runtime sets `APPIMAGE`, and Salvor runs inside its mount | replaces the AppImage file; rollback below |
| Windows portable | `app-<version>\` folders beside the launcher, and a `salvor.ini` | coming with the launcher (next part of M1) |
| Windows installed | `app-<version>\` folders beside the launcher, and the uninstaller | coming with the installer (next part of M1) |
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

### The health report

A version started by an update connects to the socket (a named pipe on Windows) at once and
writes one line at a time:

| Line | Meaning |
|---|---|
| `hello <version>` | it has started |
| `healthy` | its window has drawn a frame and its engine has answered the handshake |
| `unhealthy <why>` | something it needs didn't work (for now: the engine) |

The Windows launcher will listen for the same lines (`app/src/updater/UpdateHealth.cpp`).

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
  version older than itself.
- **Never onto a drive being recovered.** The download and the AppImage swap are refused when
  the folder is on the drive open in Salvor, including through LUKS, LVM or RAID
  (`SameDrive.cpp` follows sysfs on Linux and volume extents on Windows).
- **Signed in one place.** Feeds are signed only by the release workflow, in a protected
  GitHub environment that holds the secret key (`docs/releasing.md`, with the release
  workflow).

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
minisign -G -p main.pub -s main.key        # the main key: its secret goes to the release workflow
minisign -G -p backup.pub -s backup.key    # the backup: keep it offline (a USB stick in a drawer)
```

Put the second line of each `.pub` file (it starts with `RW`) into
`packaging/update-keys.txt`, main first.

## What Salvor remembers

In its settings (`salvor.ini` for a portable copy), under `updates/`: `channel`,
`autoCheck`, `lastChecked`, `newestSeen/<channel>`, `dismissed` (the version *Later* was
pressed for) and `failedVersion` (the version that didn't start).

## Trying it without a release

`SALVOR_DEV_UPDATE=available` (or `downloading`, `ready`, `installing`, `rolledback`,
`failed`, `disabled`) shows that state for a made-up version 9.9.0, with throwaway settings;
see [building.md](building.md). The tests run the whole path (feed, download, hand-over and
rollback) against releases kept in a folder.
