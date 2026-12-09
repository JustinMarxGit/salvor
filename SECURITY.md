# Security

Salvor reads and writes raw disks with administrator rights and updates itself over the
internet, so security problems matter. Thanks for reporting them.

## Reporting a vulnerability

Please **don't open a public issue**. Use GitHub's private reporting instead:
**Security → Report a vulnerability** on this repository. Include what you found, how to
reproduce it, and which version of Salvor (Settings → About shows it).

You'll get an answer as soon as possible. Fixes ship as a normal release, which reaches every
copy through Salvor's own updater or your package manager.

## In scope

- **The engine** (`salvor-engine`), which runs as root on Linux and as administrator on Windows:
  anything that lets another program or user make it read or write something it shouldn't.
- **The update system:** release signing, the update manifest, download checks and install steps.
- **Untrusted disks:** a damaged or deliberately malformed partition table, filesystem or file on
  the disk being recovered must not crash or take over Salvor.
- **Packaging:** the polkit policy, the Windows installer and the AppImage.

## Out of scope

- Bugs in TestDisk or PhotoRec that also affect the original tools. Please report those to
  [CGSecurity](https://www.cgsecurity.org/) too; we'll fix them in our patched copy and send the
  fix upstream.
- Anything that needs root or administrator rights to begin with.

## How Salvor protects itself (planned; this is early development)

- The window always runs as your user, on Linux and Windows. Only the engine gets root or
  administrator rights, and only after you approve the prompt.
- Each recovery job runs in its own process, so a crash caused by a damaged disk can't take the
  app down with it.
- Updates are signed with Ed25519. Salvor refuses any download that doesn't match the signed
  update list, and won't install an older version unless you ask for one.
- Nothing is written to a disk until you approve it in the **Review changes** dialog, and the
  original sectors are saved first so the change can be undone.
