# Settings

Settings holds Salvor's defaults: how it looks, how it starts, and what every new search begins with. A value for one drive is set on that drive's tabs instead.

Open it with **Settings** in the title bar, or Ctrl+,. Changes take effect at once and are kept after a restart. Search (Ctrl K) also finds each setting.

## General

- **Theme**: **Follow the system** (the default), **Light** or **Dark**.
- **Language**: **Follow the system** (the default; the language it gives is in brackets), **English**, or another language Salvor has a translation for. The change shows at once. If your computer is set to a language Salvor isn't translated into yet, a note says so and Salvor stays in English. While another language is in use, the word "Language" also shows in English beside the heading, so you can always find your way back. What TestDisk and PhotoRec say themselves, such as the questions they ask during a repair, stays in English. **Help translate Salvor on GitHub** opens the guide for translators.
- **When Salvor opens**: **Guided recovery** (the default) or **Show the drive list**. The logo and **Help** always lead back to the guide. The guide's first step has the same choice, **Next time, open straight to the drive list**.
- **Expert mode**: **Show expert controls** is TestDisk's Expert mode, off by default. Expert-only controls then appear in place, tagged **Expert**, for example on the [Deep scan](deep-scan.md) and [Repair](repair.md) tabs. The same switch is in the status bar (**Expert on** or **Expert off**).

## Safety

The page starts with Salvor's [safety rules](README.md).

**Read-only mode**: **Write nothing to any drive**, off by default. With this on, Salvor refuses every write, Undo included. You can still search, choose changes and see exactly what would be written: the Write buttons become **Review the changes…**. The status bar shows **Read-only mode on**, and clicking it brings you back here.

**Backups before writing**: before each write, Salvor saves the sectors it replaces in the folder shown, on this computer and never on the drive it writes to. (A sector is the smallest piece a drive reads or writes.) **Undo…** in Activity puts them back. **Open folder** opens the folder.

## Partition search

Every drive's partition search on the [Partitions](partitions.md) tab starts with these. To change them for one drive, use **Search options** on its Partitions tab.

- **Align partitions** (TestDisk's Align), on by default, lines partitions up the way partitioning tools make them. Turn it off for partitions made by old or unusual tools.
- **Copy the sectors it checks into the log** (TestDisk's Dump), an Expert setting, off by default, copies each boot sector and superblock a search checks into Salvor's log, in hex, for someone helping you.

## Deep scan

**Saving found files** decides what happens when you save files a search found:

- **Ask where each time** (the default): Salvor asks, offering the folder you used last.
- **Always save to one folder**: files go to the folder shown without asking; **Change…** picks another. Salvor still asks when that folder is on the drive the files come from, or lacks room.

Ticking **Save here every time, without asking** in the save window does the same.

**Search lists**: a search that lists what it finds keeps its list in the folder shown, unless that is on the drive being searched; then Salvor asks for another place. Salvor keeps each drive's newest search, so you can come back to its files. It removes older ones, and any after 14 days. **Open the folder** shows it.

## Logging

**Salvor's log**: its path, with **Open the log**, **Open its folder** and **Copy the path**. It is kept in Salvor's own folder, never on a drive you are recovering; a portable copy keeps it beside Salvor.

**Detail**: **Log every request to the engine and its reply** (TestDisk's /debug), off by default. Useful when reporting a problem; the log grows quickly.

**PhotoRec's own log**: each deep scan keeps one beside the files it saves, or in the search's own folder, never on the drive you are recovering.

- **Add to it** (TestDisk's Append, the default).
- **Start a new one** (TestDisk's Create): each new scan starts the log again.
- **No log** (TestDisk's /nolog): Salvor's own log is still kept.

**File name** (TestDisk's /logname) is `photorec.log` unless you change it. It must end in `.log`, with no folder and none of `: < > " | ? *`. **Back to photorec.log** restores it.

## Updates

**This copy** shows the version and what kind of copy it is: an AppImage, which an update replaces (the old one comes back if the new one doesn't start properly), a portable copy, an installed copy, whose installer asks for administrator permission, or a package your package manager keeps up to date.

**New versions** says whether a newer one is out. **Check now** checks at once; **Download** and **Restart now** fetch and install it; **What's new** opens the release notes. Salvor won't install while a job such as a deep scan is running, because installing restarts it.

**Channel**: **Releases** or **Test builds**. Test builds come before each release: new things sooner, and more bugs.

**Checking**: **Check for a new version once a day**, on by default. Salvor downloads a small signed file from GitHub naming the newest version and checks its signature. Nothing about you or your drives is sent, and nothing is downloaded or installed until you say so.

## About

The versions of Salvor, the TestDisk core, its libraries, Qt and your system, with **Copy version details** for a problem report. Then the licence (GNU GPL) and credits: TestDisk, PhotoRec and fidentify are by Christophe Grenier (CGSecurity); Salvor is an independent project. **Help → About Salvor** opens this page too.
