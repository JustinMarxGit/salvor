# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

Salvor is a desktop app, not a website: Qt 6 and Qt Quick (QML) on Linux and Windows. It
draws its own design, the same on both systems, rather than each system's native look, so
`web` is the nearest value this field allows. There is no browser and no DOM: design reviews
work from screenshots of the running app in light and dark, and from the QML source.

## Users

Beginners come first. When the needs below pull in different directions, the person who has
never used a recovery tool wins.

- **Primary: someone who has just lost files** — deleted photos, a formatted memory card, a
  drive that disappeared or that Windows wants to format. They are worried, often in a hurry,
  have never heard of a partition table, and may be about to make things worse by writing to the
  drive. Their job: get their files back safely, without having to learn data recovery first.
- **Secondary: IT technicians who know TestDisk and PhotoRec** and recover data for other
  people. Their job: reach any TestDisk or PhotoRec feature quickly, by its usual name, without
  the guide in the way. Everything they need is one click or one search away.

## Product Purpose

Salvor is a free, open-source app for getting data back from damaged, formatted or wiped
drives and memory cards. It gives every feature of TestDisk, PhotoRec and fidentify (Christophe
Grenier's long-standing recovery tools, which only have text-mode menus) a proper desktop
interface, and adds what they lack.

Success means a beginner gets their files back without being harmed by the tool, and a
technician never has to fall back to TestDisk's text screens because Salvor is missing
something.

## Positioning

- **The whole of TestDisk and PhotoRec, not a front end for part of it.** Every menu, hidden
  key, option and script command has a place in Salvor; a feature map in the repo, checked in
  CI, keeps it that way.
- **Nothing is written to a drive until the user presses a red Write button.** Changes are
  staged and shown for review first, the original sectors are saved, and the last write can be
  undone.
- **Search first, then choose.** A deep scan lists what it finds (with photo thumbnails and the
  dates inside the files); the user picks, renames and saves only the files they want, where
  they want.
- **Rebuilds files found in pieces.** Large files such as long video recordings are often
  stored in hundreds of pieces; other tools get back only the first. Salvor joins the pieces
  only where the file's own checksums or structure prove they belong together, says how each
  join was proven, and shows what is missing.

## Operating Context

- Often used in a stressful moment, sometimes on the very computer whose drive failed. The
  drive being recovered must not be written to: Salvor saves nothing of its own there, refuses
  to save recovered files onto it, and says so when it is the drive the computer runs from.
- Scans can take hours. People leave them running, look at other things, and come back; long
  jobs live in an Activity panel and keep going while the user looks elsewhere.
- Technicians work on clients' drives and disk images, on Linux and on Windows, sometimes from a
  portable copy on a USB stick or a live USB.
- Recovery needs administrator rights to read drives. Salvor itself runs as the user; only a
  separate engine process asks for admin access, and without it Salvor still works on disk image
  files.

## Capabilities and Constraints

- Areas: Overview (drive facts and warnings), Partitions (find and restore lost partitions),
  Files (browse and copy off, undelete), Deep scan (PhotoRec's file carving, 350+ formats in
  plain categories), Rebuild fragmented files, Repair (boot sectors, FAT, MFT, ext
  superblocks), Create image, Disk tools.
- A guide starts by asking what happened and routes to the right tool with sensible settings;
  "Skip the guide" carries the choices into the expert tabs. A setting opens straight to the
  drive list.
- Search (Ctrl K) finds every action and setting by plain name and by its TestDisk or PhotoRec
  name, and jumps to it.
- Every setting has exactly one place. Settings holds defaults only; a value for one drive is
  set on that drive's tabs.
- Self-updating from signed GitHub releases (stable and test channels), with rollback.
- Terminology: plain words first ("Deep scan", "Find lost partitions"), with the TestDisk or
  PhotoRec name beside it in small type for experts. Jargon is explained once.
- Undecided: translations beyond English (strings are translatable from the start); Windows
  code signing.

## Brand Commitments

- Name: **Salvor**. Licence: GPL. Credit to CGSecurity and Christophe Grenier in the README and
  About; no TestDisk or PhotoRec logos.
- Voice: plain and specific. British/South African spelling ("Analyse", "colour"). No
  buzzwords. Jargon is explained once; TestDisk's terms are kept for experts.
- It must not look or read like a template or an AI-made app.

## Evidence on Hand

- `docs/research/` holds the research behind the recovery methods, with measured results.
- `tests/engine/photos/` holds CC0 photos used in tests.
- No testimonials, user counts or press exist yet; do not invent any.

## Product Principles

1. **First, do no harm.** Never risk the user's data to make a screen simpler or faster.
   Anything that writes to a drive is marked as such and asks first.
2. **Beginners first, experts never blocked.** Plain language and the guide lead; every expert
   control stays reachable in one step and keeps its TestDisk name.
3. **One obvious place for everything.** If a feature exists, there is one place it lives and
   search finds it.
4. **Be honest about results.** Say what was recovered, what is missing, and how sure Salvor is
   ("proven" only when a checksum proves it).
5. **Long jobs don't hold the user hostage.** Progress is visible, jobs can be stopped and
   resumed, and the rest of the app stays usable.

## Accessibility & Inclusion

Target: **WCAG 2.2 AA**, applied to the desktop app.

- Text contrast at least 4.5:1 (3:1 for large text and for the edges of controls), in both light
  and dark themes.
- Everything usable by keyboard alone, with a visible focus indicator.
- Every control has an accessible name and role, so screen readers (Orca on Linux, Narrator on
  Windows) can read it.
- Nothing relies on colour alone: file-type colours, status lights and the red Write button
  also carry text or a shape.
- Text stays readable and nothing is cut off when the system's text size is raised to 200%.
