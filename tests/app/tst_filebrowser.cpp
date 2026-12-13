// SPDX-License-Identifier: GPL-3.0-or-later
// The Files tab's list (FileBrowserModel) over entries as list_dir and ntfs_deleted send
// them: folders first and the orders, ticks kept while moving between folders, ticking by
// name pattern, find next and previous, and the items copy_files is given.
#include "FileBrowserModel.h"

#include <QSignalSpy>
#include <QtTest>

namespace {

QVariantMap entry(const QString &name, const QString &kind, qint64 size = 0, qint64 time = 0, bool deleted = false)
{
    static qint64 inode = 100;
    QVariantMap e{{QStringLiteral("inode"), inode++},
                  {QStringLiteral("name"), name},
                  {QStringLiteral("kind"), kind},
                  {QStringLiteral("size"), size}};
    if (time != 0)
        e.insert(QStringLiteral("time"), time);
    if (deleted)
        e.insert(QStringLiteral("deleted"), true);
    return e;
}

// The root of a camera card, in the engine's order (as the directory has them).
QVariantList root()
{
    return {entry(QStringLiteral("notes.txt"), QStringLiteral("file"), 300, 1700000300),
            entry(QStringLiteral("DCIM"), QStringLiteral("folder"), 0, 1700000100),
            entry(QStringLiteral("IMG_10.JPG"), QStringLiteral("file"), 5000, 1700000200),
            entry(QStringLiteral("img_9.jpg"), QStringLiteral("file"), 9000, 1700000100),
            entry(QStringLiteral("_LDPIC.JPG"), QStringLiteral("file"), 700, 1700000050, true),
            entry(QStringLiteral("link"), QStringLiteral("link"), 0),
            entry(QStringLiteral("AUDIO"), QStringLiteral("folder"))};
}

QVariantList dcim()
{
    return {entry(QStringLiteral("IMG_0001.JPG"), QStringLiteral("file"), 4000),
            entry(QStringLiteral("clip.mov"), QStringLiteral("file"), 80000)};
}

QStringList names(const FileBrowserModel &m)
{
    QStringList out;
    for (int row = 0; row < m.rowCount(); row++)
        out << m.data(m.index(row), FileBrowserModel::NameRole).toString();
    return out;
}

int rowOf(const FileBrowserModel &m, const QString &name)
{
    return int(names(m).indexOf(name));
}

QStringList paths(const QVariantList &items)
{
    QStringList out;
    for (const QVariant &v : items)
        out << v.toMap().value(QStringLiteral("path")).toString();
    return out;
}

} // namespace

class TestFileBrowser : public QObject
{
    Q_OBJECT

private slots:
    void foldersFirstThenByName()
    {
        FileBrowserModel m;
        m.show(QStringLiteral("/"), root());
        QCOMPARE(m.folder(), QStringLiteral("/"));
        QCOMPARE(m.count(), 7);
        QCOMPARE(m.deletedCount(), 1);
        // Numbers in names are read as numbers, and case doesn't matter.
        QCOMPARE(names(m), (QStringList{QStringLiteral("AUDIO"), QStringLiteral("DCIM"), QStringLiteral("_LDPIC.JPG"),
                                        QStringLiteral("img_9.jpg"), QStringLiteral("IMG_10.JPG"), QStringLiteral("link"),
                                        QStringLiteral("notes.txt")}));
        QCOMPARE(m.data(m.index(1), FileBrowserModel::PathRole).toString(), QStringLiteral("/DCIM"));
        QVERIFY(m.data(m.index(2), FileBrowserModel::DeletedRole).toBool());
        QVERIFY(!m.data(m.index(0), FileBrowserModel::DateRole).isValid());
        QCOMPARE(m.data(m.index(1), FileBrowserModel::DateRole).toDateTime().toSecsSinceEpoch(), 1700000100);
    }

    void bySizeAndByDate()
    {
        FileBrowserModel m;
        m.show(QStringLiteral("/"), root());
        QSignalSpy changed(&m, &FileBrowserModel::entriesChanged);
        m.setSort(QStringLiteral("size"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(names(m).mid(2), (QStringList{QStringLiteral("img_9.jpg"), QStringLiteral("IMG_10.JPG"), QStringLiteral("_LDPIC.JPG"),
                                               QStringLiteral("notes.txt"), QStringLiteral("link")}));
        m.setSort(QStringLiteral("date"));
        QCOMPARE(names(m), (QStringList{QStringLiteral("DCIM"), QStringLiteral("AUDIO"), QStringLiteral("notes.txt"),
                                        QStringLiteral("IMG_10.JPG"), QStringLiteral("img_9.jpg"), QStringLiteral("_LDPIC.JPG"),
                                        QStringLiteral("link")}));
        // Not an order it knows: nothing changes.
        m.setSort(QStringLiteral("colour"));
        QCOMPARE(m.sort(), QStringLiteral("date"));
        QCOMPARE(changed.count(), 2);
    }

    void ticksStayWhileMovingAround()
    {
        FileBrowserModel m;
        QSignalSpy chosen(&m, &FileBrowserModel::chosenChanged);
        m.show(QStringLiteral("/"), root());
        m.setChosen(rowOf(m, QStringLiteral("notes.txt")), true);
        m.setChosen(rowOf(m, QStringLiteral("link")), true); // links aren't copied
        QCOMPARE(m.chosenCount(), 1);
        QCOMPARE(m.chosenBytes(), 300.0);

        m.show(QStringLiteral("/DCIM"), dcim());
        QCOMPARE(m.data(m.index(0), FileBrowserModel::PathRole).toString(), QStringLiteral("/DCIM/clip.mov"));
        QCOMPARE(m.chosenElsewhere(), 1);
        m.setChosen(0, true);
        QCOMPARE(m.chosenCount(), 2);
        QCOMPARE(m.chosenElsewhere(), 1);
        QVERIFY(!m.allShownChosen());
        m.chooseShown(true);
        QVERIFY(m.allShownChosen());
        QCOMPARE(m.chosenBytes(), 84300.0);

        m.show(QStringLiteral("/"), root());
        QVERIFY(m.data(m.index(rowOf(m, QStringLiteral("notes.txt"))), FileBrowserModel::ChosenRole).toBool());
        QVERIFY(!m.data(m.index(rowOf(m, QStringLiteral("DCIM"))), FileBrowserModel::ChosenRole).toBool());
        QCOMPARE(m.chosenElsewhere(), 2);
        QVERIFY(m.entry(rowOf(m, QStringLiteral("notes.txt"))).value(QStringLiteral("chosen")).toBool());
        QVERIFY(chosen.count() > 0);

        m.setChosen(rowOf(m, QStringLiteral("notes.txt")), false);
        QCOMPARE(m.chosenCount(), 2);
        m.chooseNone();
        QCOMPARE(m.chosenCount(), 0);
    }

    void aFolderTickedCoversWhatIsInIt()
    {
        FileBrowserModel m;
        m.show(QStringLiteral("/DCIM"), dcim());
        m.chooseShown(true);
        m.show(QStringLiteral("/"), root());
        m.setChosen(rowOf(m, QStringLiteral("DCIM")), true);
        m.setChosen(rowOf(m, QStringLiteral("notes.txt")), true);
        QCOMPARE(m.chosenCount(), 4);
        QCOMPARE(m.chosenFolders(), 1);
        const QVariantList items = m.chosenItems();
        QCOMPARE(paths(items), (QStringList{QStringLiteral("/DCIM"), QStringLiteral("/notes.txt")}));
        const QVariantMap folder = items.first().toMap();
        QCOMPARE(folder.value(QStringLiteral("kind")).toString(), QStringLiteral("folder"));
        QCOMPARE(folder.value(QStringLiteral("name")).toString(), QStringLiteral("DCIM"));
        QVERIFY(folder.contains(QStringLiteral("inode")));
        QVERIFY(!folder.contains(QStringLiteral("deleted")));

        // A deleted file says so.
        m.setChosen(rowOf(m, QStringLiteral("_LDPIC.JPG")), true);
        bool found = false;
        for (const QVariant &v : m.chosenItems()) {
            if (v.toMap().value(QStringLiteral("name")) == QStringLiteral("_LDPIC.JPG")) {
                QVERIFY(v.toMap().value(QStringLiteral("deleted")).toBool());
                found = true;
            }
        }
        QVERIFY(found);

        QCOMPARE(paths(m.itemsFor(rowOf(m, QStringLiteral("notes.txt")))), QStringList{QStringLiteral("/notes.txt")});
        QVERIFY(m.itemsFor(rowOf(m, QStringLiteral("link"))).isEmpty());
        QVERIFY(m.itemsFor(99).isEmpty());
    }

    void tickByPattern()
    {
        FileBrowserModel m;
        m.show(QStringLiteral("/"), root());
        // A wildcard matches the whole name, in any case.
        QCOMPARE(m.chooseMatching(QStringLiteral("*.jpg"), true), 3);
        QCOMPARE(m.chosenCount(), 3);
        QCOMPARE(m.chooseMatching(QStringLiteral("img_?.jpg"), false), 1);
        QCOMPARE(m.chosenCount(), 2);
        QCOMPARE(m.chooseMatching(QStringLiteral("*.jp"), true), 0);
        // Without * or ?, any name with the text in it.
        m.chooseNone();
        QCOMPARE(m.chooseMatching(QStringLiteral("  note "), true), 1);
        QCOMPARE(m.chooseMatching(QString(), true), 0);
        // A link matches but isn't ticked, so it isn't counted.
        QCOMPARE(m.chooseMatching(QStringLiteral("lin"), true), 0);
    }

    void findGoesRound()
    {
        FileBrowserModel m;
        m.show(QStringLiteral("/"), root());
        // AUDIO, DCIM, _LDPIC.JPG, img_9.jpg, IMG_10.JPG, link, notes.txt
        QCOMPARE(m.find(QStringLiteral("img"), -1), 3);
        QCOMPARE(m.find(QStringLiteral("img"), 3), 4);
        QCOMPARE(m.find(QStringLiteral("IMG"), 4), 3);
        QCOMPARE(m.find(QStringLiteral("img"), 3, true), 4);
        QCOMPARE(m.find(QStringLiteral("t"), 0, true), 6);
        QCOMPARE(m.find(QStringLiteral("audio"), 0), 0); // only itself: round to where it began
        QCOMPARE(m.find(QStringLiteral("zzz"), 0), -1);
        QCOMPARE(m.find(QString(), 0), -1);
        FileBrowserModel empty;
        QCOMPARE(empty.find(QStringLiteral("a"), 0), -1);
    }

    void deletedNtfsFiles()
    {
        FileBrowserModel m;
        const QVariantList found{
            QVariantMap{{QStringLiteral("inode"), 64}, {QStringLiteral("name"), QStringLiteral("Old notes.txt")},
                        {QStringLiteral("folder"), QStringLiteral("Documents")}, {QStringLiteral("kind"), QStringLiteral("file")},
                        {QStringLiteral("size"), 204}, {QStringLiteral("streams"), 1}},
            // Another file of the same name in the same folder, in another record.
            QVariantMap{{QStringLiteral("inode"), 71}, {QStringLiteral("name"), QStringLiteral("Old notes.txt")},
                        {QStringLiteral("folder"), QStringLiteral("Documents")}, {QStringLiteral("kind"), QStringLiteral("file")},
                        {QStringLiteral("size"), 90}},
            QVariantMap{{QStringLiteral("inode"), 80}, {QStringLiteral("name"), QStringLiteral("a.bin")},
                        {QStringLiteral("kind"), QStringLiteral("file")}, {QStringLiteral("size"), 10}}};
        m.showDeleted(found);
        QCOMPARE(m.count(), 3);
        QCOMPARE(m.deletedCount(), 3);
        QCOMPARE(m.data(m.index(0), FileBrowserModel::PathRole).toString(), QStringLiteral("/a.bin"));
        QCOMPARE(m.data(m.index(1), FileBrowserModel::PathRole).toString(), QStringLiteral("/Documents/Old notes.txt"));
        QCOMPARE(m.data(m.index(1), FileBrowserModel::FolderRole).toString(), QStringLiteral("Documents"));
        m.chooseShown(true);
        QCOMPARE(m.chosenCount(), 3);
        QCOMPARE(m.chosenBytes(), 304.0);
        const QVariantList items = m.chosenItems();
        QCOMPARE(items.size(), 3);
        for (const QVariant &v : items) {
            QVERIFY(v.toMap().value(QStringLiteral("undelete")).toBool());
            QVERIFY(v.toMap().value(QStringLiteral("deleted")).toBool());
            QVERIFY(!v.toMap().contains(QStringLiteral("key")));
        }
        m.setChosen(1, false);
        QCOMPARE(m.chosenCount(), 2);

        m.clear();
        QCOMPARE(m.count(), 0);
        QCOMPARE(m.chosenCount(), 0);
        QCOMPARE(m.folder(), QStringLiteral("/"));
    }

    void childPaths()
    {
        QCOMPARE(FileBrowserModel::childPath(QStringLiteral("/"), QStringLiteral("a")), QStringLiteral("/a"));
        QCOMPARE(FileBrowserModel::childPath(QString(), QStringLiteral("a")), QStringLiteral("/a"));
        QCOMPARE(FileBrowserModel::childPath(QStringLiteral("/x/y"), QStringLiteral("a")), QStringLiteral("/x/y/a"));
    }
};

QTEST_GUILESS_MAIN(TestFileBrowser)
#include "tst_filebrowser.moc"
