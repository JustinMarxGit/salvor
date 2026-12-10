# Releasing

Pushing a version tag publishes Salvor: the release workflow
([`.github/workflows/release.yml`](../.github/workflows/release.yml)) builds the downloads,
waits for your approval, signs them, makes the GitHub release, and updates the signed feed
that every copy of Salvor checks. How copies then update is in [updates.md](updates.md).

| Tag | What it is | Who is offered it |
|---|---|---|
| `v0.2.0` | a release | everyone; copies on test builds too, unless they have a newer test build |
| `v0.2.0-test.1` | a test build | only copies set to *Test builds* (Settings → Updates) |

## Once, before the first tag

1. **Make the keys** on your own computer ([updates.md, Making the keys](updates.md#making-the-keys)),
   put both public keys in [`packaging/update-keys.txt`](../packaging/update-keys.txt), main
   first, and commit. The release workflow refuses to run with fewer than two keys: copies
   built without keys could never update.
2. **The `release` environment** (GitHub → the repository's Settings → Environments → New
   environment, named `release`):
   - *Required reviewers*: yourself. Each release then waits for you to press *Approve*
     before anything is signed.
   - *Deployment branches and tags*: *Selected branches and tags*, add the tag rule `v*`.
     Only a version tag can reach the key.
   - *Environment secrets*: `MINISIGN_SECRET_KEY`, holding the whole of `main.key` (both
     lines). Then delete `main.key` from your computer.
3. **Protect the tags** (Settings → Rules → Rulesets → New ruleset → New tag ruleset): target
   `v*`; turn on *Restrict creations*, *Restrict updates* and *Restrict deletions*; add
   yourself (Repository admin) to the bypass list. Nobody else can then make or move a
   version tag.
4. **Make the repository public** before the first test tag. Copies download updates without
   signing in to GitHub, which only works for a public repository; Actions minutes are also
   free there.

## Each release

1. In [`CHANGELOG.md`](../CHANGELOG.md), rename *Unreleased* to the version and date, for
   example `## 0.2.0-test.1 (2026-12-20)`. That section becomes the release notes.
2. Put the same version in [`VERSION`](../VERSION), commit both, push, and wait for CI to pass.
3. Tag the commit and push the tag:

   ```sh
   git tag -a v0.2.0-test.1 -m "Salvor 0.2.0-test.1"
   git push origin v0.2.0-test.1
   ```

4. Actions → *Release*: the tag is checked against `VERSION`, then the AppImage, the
   portable zip and the installer are built and tried (each starts and shows its window; the
   installer also installs and uninstalls). When they pass, the run waits for you:
   *Review deployments* → `release` → *Approve and deploy*.
5. The publish job signs every file (`.minisig` beside each), makes the release `v<version>`
   with them, and only then replaces the channel's feed on the `feeds` release.
6. Check the release page (three files, three `.minisig`), and that Settings → Updates →
   *Check now* in an older copy offers the new version.

A run that failed part-way can be re-run from the Actions page: the publish job replaces
the files of a release that is already there.

## When something goes wrong

- **A bad version went out.** Publish a fixed one with a higher version (`0.2.1`, or
  `0.2.0-test.2`). Don't delete the bad release's tag and reuse its version: copies that saw
  it refuse any feed older than it, so only a newer version reaches them. A copy whose new
  version doesn't start goes back to the old one by itself.
- **The main key is lost.** Make a new main key, list it in `packaging/update-keys.txt`
  beside the backup, and release. Until copies have that build, sign its feed with the
  backup key: put a copy of the backup's secret key with its password removed
  (`minisign -C -s copy.key`) in `MINISIGN_SECRET_KEY` for that one release, then the new
  main key.
- **The main key leaked.** As above, and leave the leaked key out of
  `packaging/update-keys.txt`. Copies trust it until they have updated, so release soon.

## What the workflow checks

- The tag is `v` + `VERSION`, and `VERSION` is `X.Y.Z` or `X.Y.Z-test.N`.
- `packaging/update-keys.txt` has two keys.
- Each download starts and shows Salvor's window (packages.yml), the installer installs,
  starts Salvor from the Start menu's target and uninstalls cleanly, and the Windows
  launcher is linked without MSYS2's DLLs.
- A release doesn't move test-build copies back: the test feed only takes a release that is
  newer than the test build it names.
