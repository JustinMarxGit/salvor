---
name: Salvor
description: A desktop data recovery app built like a bench instrument, light and dark.
colors:
  canvas: "#F3F1EC"
  surface: "#FAF9F6"
  panel: "#EAE7E0"
  field: "#FFFFFF"
  hover: "#ECE9E1"
  selected: "#DDD9CF"
  ink: "#1F1E1B"
  ink-secondary: "#57534B"
  ink-tertiary: "#625D54"
  line: "#D8D4CA"
  line-control: "#7C7870"
  line-box: "#CFCAC0"
  line-frame: "#BDB8AD"
  map-line: "#2A2925"
  buoy-orange: "#D35A12"
  focus-ring: "#A9430B"
  write-red: "#B3261E"
  write-red-edge: "#8F1E18"
  led-green: "#2F8A4F"
  led-amber: "#D18F0A"
  led-idle: "#9A958A"
  dark-canvas: "#1B1A18"
  dark-surface: "#22211E"
  dark-panel: "#181715"
  dark-field: "#2A2926"
  dark-ink: "#ECE9E2"
  dark-ink-secondary: "#B8B3A8"
  dark-ink-tertiary: "#9C978C"
  dark-line: "#37352F"
  dark-line-control: "#7C7971"
  dark-buoy-orange: "#E2702A"
  dark-focus-ring: "#F0874A"
  dark-write-red: "#D2453B"
  dark-write-red-text: "#EB6B60"
  scrim: "rgba(31, 30, 27, 0.35)"
  dark-scrim: "rgba(0, 0, 0, 0.63)"
typography:
  guide-title:
    fontFamily: "IBM Plex Sans"
    fontSize: "30px"
    fontWeight: 600
    letterSpacing: "-0.3px"
  page-title:
    fontFamily: "IBM Plex Sans"
    fontSize: "22px"
    fontWeight: 600
  section-title:
    fontFamily: "IBM Plex Sans"
    fontSize: "18px"
    fontWeight: 600
  body:
    fontFamily: "IBM Plex Sans"
    fontSize: "13px"
    fontWeight: 400
  body-large:
    fontFamily: "IBM Plex Sans"
    fontSize: "14px"
    fontWeight: 400
  caddy-label:
    fontFamily: "IBM Plex Mono"
    fontSize: "11px"
    fontWeight: 400
    letterSpacing: "1.3px"
  data:
    fontFamily: "IBM Plex Mono"
    fontSize: "12px"
    fontWeight: 400
  readout:
    fontFamily: "IBM Plex Mono"
    fontSize: "44px"
    fontWeight: 500
rounded:
  hairline: "2px"
  base: "4px"
  dialog: "6px"
spacing:
  xs: "4px"
  sm: "8px"
  md: "12px"
  lg: "18px"
  page: "28px"
components:
  button-default:
    backgroundColor: "{colors.field}"
    textColor: "{colors.ink}"
    rounded: "{rounded.base}"
    padding: "8px 14px"
  button-primary:
    backgroundColor: "{colors.ink}"
    textColor: "{colors.surface}"
    rounded: "{rounded.base}"
    padding: "8px 14px"
  button-write:
    backgroundColor: "{colors.write-red}"
    textColor: "#FFFFFF"
    rounded: "{rounded.base}"
    padding: "9px 14px"
  button-quiet:
    backgroundColor: "transparent"
    textColor: "{colors.ink}"
    rounded: "{rounded.base}"
    padding: "8px 10px"
  field:
    backgroundColor: "{colors.field}"
    textColor: "{colors.ink}"
    rounded: "{rounded.base}"
    padding: "7px 10px"
  tag:
    backgroundColor: "transparent"
    textColor: "{colors.ink-secondary}"
    rounded: "{rounded.hairline}"
    padding: "2px 6px"
  callout:
    backgroundColor: "{colors.canvas}"
    textColor: "{colors.ink-secondary}"
    rounded: "{rounded.base}"
    padding: "11px 14px"
---

# Design System: Salvor

The source of truth for every value is `app/qml/Theme.qml` (colours, fonts, the file-type
and filesystem colours) and the components in `app/qml/components/`. This file explains them;
if the two disagree, the QML wins and this file is out of date.

## Overview

**Creative North Star: "The Bench Instrument"**

Salvor looks like a piece of test equipment on a repair bench, not a consumer app or a web
template. Its references are real hardware: drive-caddy labels in small capitals, status
lights instead of pill badges, a ruler under the partition map, and a deep-scan sector map
that fills in square by square as PhotoRec reads the disk. It should feel calm, exact and
trustworthy in a stressful moment: everything measured, labelled and where you expect it.

Warm paper-grey neutrals carry almost everything. One orange accent, the colour of a salvage
buoy or a drive-activity light, marks where you are and what is happening. Red appears only on
things that write to a disk, so red always means "this changes the drive".

Rejected outright: gradients, glass and blur, decorative blobs, emoji, grids of icon cards,
fade-in animations, and buzzword copy.

**Key Characteristics:**
- Flat surfaces separated by 1 px hairlines, not shadows.
- One accent colour; red reserved for writes.
- IBM Plex Sans for words, IBM Plex Mono for anything measured (sizes, sectors, paths, labels).
- Compact, dense rows (26 to 28 px) and small, consistent corner radii (4 px).
- Light and dark themes with the same warm neutrals; the app follows the system setting.
- No decorative motion: state changes are instant.

## Colors

Warm, low-chroma neutrals with one orange signal and a strict set of status colours. Each
light value has a dark counterpart in `Theme.qml`; the dark theme keeps the same warmth,
darker, rather than inverting to cold greys.

### Primary
- **Salvage-buoy Orange** (#D35A12 light, #E2702A dark): the current tab's underline, the
  active part of the sector map, selection highlights in text fields, progress. Never used for
  large fills or for text on its own: the few words drawn in the accent (the new bytes in
  Review) use `accentText`, the focus ring's deeper orange (#A9430B / #F0874A), which
  reads at 4.5:1 where the buoy orange doesn't.

### Neutral
- **Bench Paper** (#F3F1EC light, #1B1A18 dark): the window canvas.
- **Surface** (#FAF9F6 / #22211E) and **Panel** (#EAE7E0 / #181715): page areas and the
  sources panel beside them.
- **Field** (#FFFFFF / #2A2926): inputs, default buttons, the partition map's track.
- **Ink** (#1F1E1B / #ECE9E2), **Secondary ink** (#57534B / #B8B3A8), **Tertiary ink**
  (#625D54 / #9C978C): text in three steps, from headings to labels and hints. Even
  tertiary ink is at least 4.5:1 on the canvas, surfaces, panel, fields and the selected
  fill, so hints and column heads stay readable.
- **Hairline** (#D8D4CA / #37352F): every divider, and in two softer-than-ink variants the
  edges of boxes that are only drawn, not used: tags and key caps (#CFCAC0 / #45423B),
  popup and dialog frames and the map's legend (#BDB8AD / #57534B).
- **Control edge** (#7C7870 / #7C7971): the edge of everything you click or type into
  (fields, buttons, tick boxes, radio marks). At least 3:1 against every background it
  sits on (WCAG 2.2, 1.4.11), so a control can be found by its outline alone.
- **Map line** (#2A2925 / #0E0D0C): the dark outline of the partition map, like a printed
  instrument scale.
- **Scrim** (ink at 35% / black at 63%): behind every dialog, from `Theme.scrim`.

### Status (with text or shape, never colour alone)
- **LED Green** (#2F8A4F / #45A86A): healthy, done, safe.
- **LED Amber** (#D18F0A / #E3A72B): a warning to read before going on.
- **Write Red** (#B3261E / #D2453B, edge #8F1E18 / #A5322A): only on the Write button and
  other actions that change a drive. Red *text* (an error, a field that's wrong) uses
  `dangerText`: the same red in light, a lighter #EB6B60 in dark, at least 4.5:1 on
  every dark surface.
- **Green and amber as text** (`okText` #226B3C / #45A86A, `warnText` #7F5600 / #E3A72B):
  the LED colours are too light to read as text in light (amber is 2:1 on a selected row),
  so a word in either tone, such as a found file's "Saved" or "Partly recovered", uses
  these: at least 4.5:1 on a selected row. Dark keeps the LED colours.
- **LED Idle** (#9A958A): nothing happening, or information only.
- Callouts use pale washes of these (okWash, warnWash, infoWash in `Theme.qml`) with a matching
  1 px edge.

### Data colours
- **Filesystems** each have one fixed colour, used identically on the partition map, in lists
  and in legends (NTFS #3C6EAE, FAT #2B8577, exFAT #5B8F3A, ext #B9852F, and the rest in
  `Theme.fsColor`).
- **Sector map kinds**: photos (the accent), video (#257DE0 / #338CED), documents (#00B894 /
  #00A888), everything else grey. These three were checked as a set for colour-blind and
  normal-vision separation against both themes; a fourth colour does not pass, so other kinds
  stay grey.

### Named Rules
**The One Signal Rule.** Orange is the only accent. If something needs attention and isn't a
write or a status, it uses ink weight or position, not another colour.

**The Red Means Write Rule.** Red appears only on actions that write to a disk, and every such
action is red. A user should be able to trust that nothing red-free can change their drive.

## Typography

**Sans:** IBM Plex Sans (Regular, Medium, SemiBold, bundled under the OFL). Used for all words:
headings, body, buttons.
**Mono:** IBM Plex Mono (Regular, Medium, SemiBold, bundled). Used for anything measured or
technical: sizes, sector numbers, paths, device names, section labels and tags, like the
stamped labels on a drive caddy.

### Hierarchy
- **Guide title** (SemiBold, 30 px, −0.3 px tracking): one per guide step, the question being
  asked ("What happened?").
- **Readout** (Mono Medium, 44 px): the big percentage while a scan or search runs.
- **Page title** (SemiBold, 22 px): the drive's name at the top of its page.
- **Section title** (SemiBold, 18 px): headings inside a tab and dialog titles (18 to 20 px).
- **Body** (Regular, 13 px; 14 px for tab names and callout titles): almost all text.
- **Caddy label** (Mono, 11 px, uppercase, 1.3 px tracking, tertiary ink): section labels
  above groups of controls.
- **Data** (Mono, 12 px): sizes, sectors, paths and other measured values in rows.
- **Tag** (Mono Medium, 10 px, uppercase, 0.8 px tracking): small outlined markers such as
  "Expert" and "Writes to disk".

Sizes are in pixels and step from 10 to 44; most text sits at 12 to 14 px for density.
Numbers are grouped by thousands with spaces (1 000 002 047) and drive sizes are shown the way
drives are sold (1.0 TB).

## Layout

- The window opens at 1280 × 820 and goes no smaller than 960 × 600.
- Fixed frame: top bar (55 px) with search (Ctrl K), a sources panel on the left (272 px), the
  drive's page on the right, and a status bar (30 px) along the bottom.
- A drive's page: header with its name and facts, the partition map drawn to scale with a
  ruler, then the tabs (Overview, Partitions, Files, Deep scan, Repair, Create image, Disk
  tools), each with its TestDisk or PhotoRec name beside it in small type.
- Page content has 28 px side margins. Spacing inside steps through 4, 8, 10 and 12 px within
  groups, and 14 to 18 px between groups.
- Rows are compact (26 to 28 px); the app is dense by design, for scanning long lists of
  partitions and found files.
- A selected row (a source, a found file) has the selected fill and a 3 px bar on its left
  edge in `accentText` (at least 3:1 on the selected fill; the accent itself is 2.8:1 in
  light): in dark the fill alone is barely lighter than the rows around it.
- The guide is a full-window, one-question-per-step layout with body text held to 640 px.
  Notes on the step sit in a 280 px margin column on the right, and so does anything that
  isn't an answer to the question (such as skipping the guide next time), under the notes.

## Elevation & Depth

Flat. No drop shadows anywhere. Depth comes from tonal layering (canvas, surface, panel,
field) and 1 px hairlines. Dialogs float over a dimmed window (ink at about 35% in light,
black at about 63% in dark) with a 1 px edge and a 6 px radius, not a shadow.

**The Hairline Rule.** Separate things with a 1 px line or a step in tone, never a shadow or a
glow. A 2 px line is reserved for focus, the current tab and invalid input.

## Shapes

- 4 px radius on buttons, fields, callouts and most containers; 6 px on dialogs; 2 to 3 px on
  tags, the partition map and small marks.
- Status lights are 8 px circles with a faint 12 px halo; a hollow square means "not
  applicable".
- Free space on the partition map is hatched, like unallocated space on a printed diagram.
- Focus is a 2 px ring in the focus colour, drawn 3 px outside the control's edge.

## Components

- **Buttons** — *plain, labelled, never decorated.* Four kinds: default (field background,
  1 px button-line edge), primary (ink fill, surface text), quiet (no edge, hover fill only)
  and write (red fill, white SemiBold 14 px text, slightly taller). Disabled buttons drop to
  50% opacity; busy buttons read "Working…". Every button takes keyboard focus and shows the
  focus ring.
- **Fields** — 13 px text, 7 × 10 px padding, 1 px input-line edge that becomes a 2 px focus
  edge when active, or a 2 px red edge when the value is wrong. Mono for paths and numbers.
- **Section labels** — caddy-label type above each group.
- **Tags** — outlined, uppercase mono, 2 px radius; mark Expert controls and actions that
  write to disk.
- **Status lights (LED)** — coloured dot with a soft halo; always next to text that says the
  same thing.
- **Callouts** — a status light, a SemiBold title and plain text on a pale wash, with optional
  buttons underneath. Info, ok and warn tones.
- **Tabs** — text only; the current tab is SemiBold with a 2 px orange underline on a 1 px
  hairline.
- **Partition map** (signature) — the disk drawn to scale in a dark outline, each partition in
  its filesystem's colour, free space hatched, with a ruler below and a legend. Click a
  partition to select it; the same map is the selector on every tab.
- **Sector map** (signature) — during a deep scan, squares fill in as the disk is read: photos,
  video and documents in their colours, other files grey, empty areas pale.

## Do's and Don'ts

### Do:
- **Do** take every colour, font and size from `Theme.qml` and the shared components.
- **Do** put measured values (sizes, sectors, paths, counts) in IBM Plex Mono.
- **Do** show the TestDisk or PhotoRec name beside the plain name, in small type.
- **Do** pair every status colour with text, a shape or a tag.
- **Do** check new colours against both themes, for contrast and colour-blind separation.

### Don't:
- **Don't** add shadows, gradients, glass, blur, glows or decorative shapes.
- **Don't** add a second accent colour.
- **Don't** use red for anything that doesn't write to a disk.
- **Don't** use pill-shaped badges or icon-card grids; use status lights, tags and plain lists.
- **Don't** add fade-ins or decorative motion; state changes are instant. The one exception is
  the short note at the bottom of the window (a 120 ms fade).
