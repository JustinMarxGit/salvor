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
2. **Make the repository public** (Settings → General → Danger Zone → Change visibility).
   Copies download updates without signing in to GitHub, which only works for a public
   repository. On GitHub Free, environments and tag rulesets (the next two steps) can also
   only be set up on a public repository, and Actions minutes are free there.
3. **The `release` environment** (GitHub → the repository's Settings → Environments → New
   environment, named `release`):
   - *Required reviewers*: yourself. Each release then waits for you to press *Approve*
     before anything is signed. Leave *Prevent self-review* off, or you couldn't approve
     the tags you push.
   - *Deployment branches and tags*: *Selected branches and tags*, then add a rule with ref
     type *Tag* and the pattern `v*`. Only a version tag can reach the key.
   - *Environment secrets*: `MINISIGN_SECRET_KEY`, holding the whole of `main.key`. Set it
     straight from the file, so the key isn't copied by hand, then delete the file:

     ```sh
     gh secret set MINISIGN_SECRET_KEY --env release --repo JustinMarxGit/salvor < main.key
     shred -u main.key
     ```

     Each release checks that this key's signatures match the main key in
     `packaging/update-keys.txt` before anything is published.
4. **Protect the tags** (Settings → Rules → Rulesets → New ruleset → New tag ruleset): target
   `v*`; turn on *Restrict creations*, *Restrict updates* and *Restrict deletions*; add
   yourself (Repository admin) to the bypass list. Nobody else can then make or move a
   version tag.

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
5. The publish job signs every file (`.minisig` beside each), checks every signature against
   `packaging/update-keys.txt`, makes the release `v<version>` with the files, and only then
   replaces the channel's feed on the `feeds` release.
6. Check the release page (three files, three `.minisig`), and that Settings → Updates →
   *Check now* in an older copy offers the new version.

A run that failed part-way can be re-run from the Actions page: the publish job replaces
the files of a release that is already there. A re-run uses the workflow files of the
tagged commit, so if the fix is in those files, move the tag instead (below).

## When something goes wrong

- **The run failed before publishing** (the version has no release page, and the feeds
  are unchanged). Fix it on `main`, then move the tag to the fixed commit, which starts a
  new run:

  ```sh
  git tag -fa v0.2.0-test.1 -m "Salvor 0.2.0-test.1" && git push -f origin v0.2.0-test.1
  ```

  Only while the version has no release page: once copies may have seen it, publish a
  newer version instead.
- **A bad version went out.** Publish a fixed one with a higher version (`0.2.1`, or
  `0.2.0-test.2`). Don't delete the bad release's tag and reuse its version: copies that saw
  it refuse any feed older than it, so only a newer version reaches them. A copy whose new
  version doesn't start goes back to the old one by itself.
- **The main key is lost.** Make a new main key, list it in `packaging/update-keys.txt`
  beside the backup, and release. Until copies have that build, sign its feed with the
  backup key: copy `backup.key` to `copy.key`, remove the copy's password with
  `minisign -C -W -s copy.key` (it asks for the password once; without `-W` it would only
  change it), set `MINISIGN_SECRET_KEY` from `copy.key` for that one release and shred the
  copy. After that release, set it to the new main key.
- **The main key leaked.** As above, and leave the leaked key out of
  `packaging/update-keys.txt`. Copies trust it until they have updated, so release soon.

## What the workflow checks

- The tag is `v` + `VERSION`, and `VERSION` is `X.Y.Z` or `X.Y.Z-test.N`.
- `packaging/update-keys.txt` has two keys, and every line in it that isn't a comment is an
  Ed25519 minisign public key (`make_update_feed.py keys`; CI checks this on every push too).
- Before anything is published, each feed and each file is signed by a key that
  `packaging/update-keys.txt` lists, with the comment the feed tool gives it, and each file
  has the size and SHA-256 its feed gives (`make_update_feed.py check`). A
  `MINISIGN_SECRET_KEY` that isn't the main key stops the release here.
- Before the run waits for approval, the three files, downloaded as the publish job
  downloads them, arrive whole and under their own names (packages.yml's last job).
- Each download starts and shows Salvor's window (packages.yml), the installer installs,
  starts Salvor from the Start menu's target and uninstalls cleanly, and the Windows
  launcher is linked without MSYS2's DLLs.
- A release doesn't move test-build copies back: the test feed only takes a release that is
  newer than the test build it names.
- A channel never goes back. When two releases wait for approval at once and the newer one
  is approved first, the older one stops before publishing anything, because the channel's
  feed already names a newer version. Approve them oldest first. (This check arrived after
  v0.1.0-test.2 was tagged, so that run doesn't have it.)
