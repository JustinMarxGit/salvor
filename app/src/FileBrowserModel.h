// SPDX-License-Identifier: GPL-3.0-or-later
// One folder of a partition as the Files tab shows it (list_dir, docs/protocol.md):
// folders first, sorted, with the files and folders ticked to copy. Ticks are kept by
// path from the partition's root, so they stay while the person moves between folders,
// and a tick inside a folder that is ticked too isn't copied twice. Also holds the
// deleted NTFS files that "Find deleted NTFS files" lists, the same way.
#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class FileBrowserModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    // The folder shown, from the partition's root: "/" or "/DCIM/100CANON".
    Q_PROPERTY(QString folder READ folder NOTIFY entriesChanged)
    // name, size (biggest first) or date (newest first); folders always come first.
    Q_PROPERTY(QString sort READ sort WRITE setSort NOTIFY entriesChanged)
    Q_PROPERTY(int count READ count NOTIFY entriesChanged)
    Q_PROPERTY(int deletedCount READ deletedCount NOTIFY entriesChanged)
    Q_PROPERTY(int chosenCount READ chosenCount NOTIFY chosenChanged)
    // Of those, folders: their size isn't known until they're copied.
    Q_PROPERTY(int chosenFolders READ chosenFolders NOTIFY chosenChanged)
    Q_PROPERTY(double chosenBytes READ chosenBytes NOTIFY chosenChanged)
    // Every entry shown is ticked (and some are shown).
    Q_PROPERTY(bool allShownChosen READ allShownChosen NOTIFY chosenChanged)
    // Ticked entries in other folders than this one.
    Q_PROPERTY(int chosenElsewhere READ chosenElsewhere NOTIFY chosenChanged)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        InodeRole,
        KindRole,      // folder, file, link or other
        SizeRole,
        DateRole,      // the modification time, or undefined
        DeletedRole,
        StreamRole,    // an NTFS data stream
        PathRole,      // from the partition's root
        ChosenRole,
        FolderRole,    // deleted NTFS files: the folder it was in, when known
    };
    Q_ENUM(Role)

    explicit FileBrowserModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString folder() const { return m_folder; }
    QString sort() const { return m_sort; }
    void setSort(const QString &sort);
    int count() const { return int(m_rows.size()); }
    int deletedCount() const;
    int chosenCount() const { return int(m_chosen.size()); }
    int chosenFolders() const;
    double chosenBytes() const;
    bool allShownChosen() const;
    int chosenElsewhere() const;

    // list_dir's entries for folder. Ticks elsewhere are kept.
    Q_INVOKABLE void show(const QString &folder, const QVariantList &entries);
    // ntfs_deleted's entries: each gets "undelete" and a path from its folder's name.
    Q_INVOKABLE void showDeleted(const QVariantList &entries);
    Q_INVOKABLE void clear();
    // The entry at row: name, inode, kind, size, time, deleted, stream, path, chosen.
    Q_INVOKABLE QVariantMap entry(int row) const;
    Q_INVOKABLE void setChosen(int row, bool chosen);
    Q_INVOKABLE void chooseShown(bool chosen);
    Q_INVOKABLE void chooseNone();
    // Ticks (or unticks) every entry shown whose name matches: with * or ?, as a
    // wildcard pattern (*.jpg), otherwise any name with the text in it, in any case.
    // Returns how many matched.
    Q_INVOKABLE int chooseMatching(const QString &pattern, bool chosen);
    // The next (or previous) row after from whose name has text in it, in any case,
    // going round; -1 when none has.
    Q_INVOKABLE int find(const QString &text, int from, bool backwards = false) const;
    // copy_files's items: what's ticked, less anything inside a ticked folder.
    Q_INVOKABLE QVariantList chosenItems() const;
    // One entry, for copy_files.
    Q_INVOKABLE QVariantList itemsFor(int row) const;
    // A path from the root, made of a folder and a name.
    Q_INVOKABLE static QString childPath(const QString &folder, const QString &name);

signals:
    void entriesChanged();
    void chosenChanged();

private:
    static QVariantMap item(const QVariantMap &entry);
    void arrange();

    QString m_folder = QStringLiteral("/");
    QString m_sort = QStringLiteral("name");
    QList<QVariantMap> m_rows;
    // Ticked entries by path, as copy_files items.
    QHash<QString, QVariantMap> m_chosen;
};
