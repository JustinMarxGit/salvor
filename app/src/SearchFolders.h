// SPDX-License-Identifier: GPL-3.0-or-later
// Search folders. A search that lists what it finds (save: "list", docs/protocol.md)
// keeps its list, found.jsonl, and the photos' thumbnails in a folder of its own. They
// go in Salvor's cache, unless that is on the drive being searched, in memory or short
// of room; then the person chooses another place, which Salvor remembers. Salvor keeps
// the newest search of each drive, so its files can still be saved after a restart. It
// removes a drive's earlier searches when the drive is searched again, and any search
// after 14 days. It only ever removes folders it made: ones with its search.json.
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class SearchFolders : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Searches)
    QML_SINGLETON

public:
    static constexpr int kKeepDays = 14;
    // PhotoRec writes each file it finds into the search folder to check it, then the
    // engine lists it and deletes it: the folder needs room for the biggest one.
    static constexpr qint64 kMinimumRoom = qint64(1) << 30;
    // Scans that save every file, noted to carry on later.
    static constexpr int kScans = 10;

    explicit SearchFolders(QObject *parent = nullptr);

    // Where searches go unless the person chooses another place: Salvor's cache, or a
    // folder beside a portable copy. SALVOR_DEV_DEEPSCAN_FOLDER (screenshots) moves it.
    Q_INVOKABLE QString root() const;
    // Whether a search of the drive at source can keep its folder in place (root() when
    // empty): Desktop.folderInfo's checks, made on the nearest folder that exists, and
    // room for the files it checks. Adds folder, the place itself.
    Q_INVOKABLE QVariantMap placeInfo(const QString &place, const QString &source) const;
    // Where searches are kept: root(), then the places chosen instead of it.
    QStringList places() const;
    // The search folder path is in (or is), or "": a folder Salvor removes later with
    // everything in it, so nothing may be saved there.
    static QString holding(const QString &path);
    // Makes the folder for a new search of the drive at source, called name ("name (2)"
    // when taken), in place (root() when empty), and notes in search.json which drive
    // it is: its path and name, and from drive (open_source's Source) its size, model
    // and serial number. A place other than root() is remembered. Returns the folder,
    // or "" when it can't be made.
    Q_INVOKABLE QString create(const QString &place, const QString &name, const QString &source,
                               const QString &sourceName, const QVariantMap &drive = {}) const;
    // Notes how a search ended (its job_finished), for latest(). A search that listed
    // files replaces the drive's other searches, except the folders in keep (searches
    // still running); one that listed none is removed, and the others stay, unless it
    // can carry on (it stopped). For a scan that saves every file, folder is its
    // destination: it is noted, or forgotten once it can't carry on.
    Q_INVOKABLE void finish(const QString &folder, const QVariantMap &finished, const QStringList &keep = {}) const;
    // Removes a search that never started (the engine refused it): only a folder of
    // Salvor's with no files listed.
    Q_INVOKABLE void discard(const QString &folder) const;
    // Notes a scan's request (deep_scan's params) as it starts, so that it can carry on
    // after Stop, a full folder or a restart: in its search folder's search.json (a
    // list), or in the settings (a scan that saves every file; the newest kScans).
    Q_INVOKABLE void noteScan(const QVariantMap &request, const QString &sourceName, const QVariantMap &drive = {}) const;
    // The newest scan of this drive (as latest() tells) that can carry on, because its
    // folder still holds PhotoRec's notes (photorec.ses): {folder, request, started,
    // listed, result (how it ended, if Salvor saw it end)}; empty when there's none.
    Q_INVOKABLE QVariantMap stopped(const QString &source, const QVariantMap &drive = {}) const;
    // Forgets a stopped scan, which then can't carry on: for a search folder, PhotoRec's
    // notes in it (and the folder, if it listed nothing); for a scan that saves every
    // file, Salvor's note of it, leaving the folder as it is.
    Q_INVOKABLE void forgetScan(const QString &folder) const;
    // The newest search of this drive that listed files: {folder, catalogue,
    // started (a date), files, result}; empty when there's none. A search is of the
    // drive when its serial number (with its size and model) is the drive's, wherever
    // the drive is now, or else when it has the same path and nothing says it's
    // another drive: another drive can take a path such as /dev/sdb.
    Q_INVOKABLE QVariantMap latest(const QString &source, const QVariantMap &drive = {}) const;
    // Removes the searches started more than kKeepDays ago, except the folders in keep,
    // and forgets chosen places that no longer hold a search. Returns how many went.
    Q_INVOKABLE int tidy(const QStringList &keep = {}) const;
};
