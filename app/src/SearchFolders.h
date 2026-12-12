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
    // Makes the folder for a new search of the drive at source, called name ("name (2)"
    // when taken), in place (root() when empty), and notes the drive in search.json.
    // A place other than root() is remembered. The drive's other searches go, except
    // the folders in keep (searches still running). Returns the folder, or "" when it
    // can't be made.
    Q_INVOKABLE QString create(const QString &place, const QString &name, const QString &source,
                               const QString &sourceName, const QStringList &keep = {}) const;
    // Notes how a search ended (its job_finished), for latest().
    Q_INVOKABLE void finish(const QString &folder, const QVariantMap &finished) const;
    // The newest search of the drive at source that left a list of files: {folder,
    // catalogue, started (a date), files, result}; empty when there's none.
    Q_INVOKABLE QVariantMap latest(const QString &source) const;
    // Removes the searches started more than kKeepDays ago, except the folders in keep,
    // and forgets chosen places that no longer hold a search. Returns how many went.
    Q_INVOKABLE int tidy(const QStringList &keep = {}) const;
};
