// SPDX-License-Identifier: GPL-3.0-or-later
// Search folders (SearchFolders): each search gets a folder with a note of the drive; a
// drive's new search replaces its old ones; searches older than 14 days are tidied;
// folders Salvor didn't make are left alone; a drive's newest search is found again;
// and a place chosen instead of Salvor's own folder is looked after the same way.
#include "AppSettings.h"
#include "SearchFolders.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString plain(const QString &path)
{
    return QDir::fromNativeSeparators(path);
}

bool write(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QJsonObject note(const QString &folder)
{
    QFile file(QDir(folder).filePath(QStringLiteral("search.json")));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}

bool setStarted(const QString &folder, const QDateTime &when)
{
    QJsonObject n = note(folder);
    n.insert(QStringLiteral("started"), when.toUTC().toString(Qt::ISODate));
    return write(QDir(folder).filePath(QStringLiteral("search.json")), QJsonDocument(n).toJson());
}

bool writeList(const QString &folder)
{
    return write(QDir(folder).filePath(QStringLiteral("found.jsonl")),
                 QByteArrayLiteral("{\"id\":1,\"name\":\"f0002048.jpg\",\"size\":300,\"runs\":[[1048576,300]]}\n"));
}

} // namespace

class SearchesTest : public QObject
{
    Q_OBJECT

    // Beside the test, on a drive: QTemporaryDir's own default, /tmp, may be in memory.
    QTemporaryDir m_dir{QDir::currentPath() + QStringLiteral("/searches-XXXXXX")};
    QString m_root;

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("SalvorTest"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_searches"));
        QVERIFY(m_dir.isValid());
        // As screenshot runs move it.
        qputenv("SALVOR_DEV_DEEPSCAN_FOLDER", QDir::toNativeSeparators(m_dir.path()).toUtf8());
        m_root = m_dir.filePath(QStringLiteral("searches"));
    }

    void init()
    {
        QDir(m_root).removeRecursively();
        AppSettings().setSearchPlaces({});
    }

    void cleanupTestCase()
    {
        AppSettings().setSearchPlaces({});
    }

    void theRootIsWhereTheDevFolderSays()
    {
        const SearchFolders searches;
        QCOMPARE(plain(searches.root()), m_root);
        QCOMPARE(searches.places(), QStringList{searches.root()});
    }

    void aSearchGetsAFolderAndANote()
    {
        const SearchFolders searches;
        const QString folder = searches.create(QString(), QStringLiteral("SanDisk 2026-12-12 10.00"),
                                               QStringLiteral("/dev/sdz"), QStringLiteral("SanDisk Ultra"));
        QCOMPARE(plain(folder), m_root + QStringLiteral("/SanDisk 2026-12-12 10.00"));
        const QJsonObject n = note(folder);
        QCOMPARE(n.value(QStringLiteral("salvor")).toString(), QStringLiteral("search"));
        QCOMPARE(n.value(QStringLiteral("source")).toString(), QStringLiteral("/dev/sdz"));
        QCOMPARE(n.value(QStringLiteral("source_name")).toString(), QStringLiteral("SanDisk Ultra"));
        const QDateTime started = QDateTime::fromString(n.value(QStringLiteral("started")).toString(), Qt::ISODate);
        QVERIFY(started.isValid());
        QVERIFY(qAbs(started.secsTo(QDateTime::currentDateTimeUtc())) < 60);
    }

    // A drive searched again (twice in a minute here, so "(2)"): its earlier search goes,
    // other drives' stay, and so does a search still running.
    void aDrivesNewSearchReplacesItsOld()
    {
        const SearchFolders searches;
        const QString first = searches.create({}, QStringLiteral("Card"), QStringLiteral("/dev/sdz"), QStringLiteral("Card"));
        const QString other = searches.create({}, QStringLiteral("Stick"), QStringLiteral("/dev/sdy"), QStringLiteral("Stick"));
        const QString second = searches.create({}, QStringLiteral("Card"), QStringLiteral("/dev/sdz"), QStringLiteral("Card"));
        QCOMPARE(plain(second), m_root + QStringLiteral("/Card (2)"));
        QVERIFY(!QFileInfo::exists(first));
        QVERIFY(QFileInfo::exists(other));
        const QString third = searches.create({}, QStringLiteral("Card"), QStringLiteral("/dev/sdz"), QStringLiteral("Card"), {second});
        QCOMPARE(plain(third), m_root + QStringLiteral("/Card"));
        QVERIFY(QFileInfo::exists(second));
    }

    void foldersSalvorDidntMakeAreLeftAlone()
    {
        QVERIFY(QDir(m_root).mkpath(QStringLiteral("Mine")));
        QVERIFY(write(m_root + QStringLiteral("/Mine/photo.jpg"), "jpeg"));
        QVERIFY(QDir(m_root).mkpath(QStringLiteral("Other")));
        QVERIFY(write(m_root + QStringLiteral("/Other/search.json"),
                      R"({"salvor":"something else","source":"/dev/sdz","started":"2020-01-01T00:00:00Z"})"));
        const SearchFolders searches;
        QVERIFY(!searches.create({}, QStringLiteral("Card"), QStringLiteral("/dev/sdz"), QStringLiteral("Card")).isEmpty());
        QCOMPARE(searches.tidy(), 0);
        QVERIFY(QFile::exists(m_root + QStringLiteral("/Mine/photo.jpg")));
        QVERIFY(QFile::exists(m_root + QStringLiteral("/Other/search.json")));
    }

    void theNewestSearchWithAListIsFoundAgain()
    {
        const SearchFolders searches;
        const QString sdz = QStringLiteral("/dev/sdz");
        QVERIFY(searches.latest(sdz).isEmpty());
        const QString older = searches.create({}, QStringLiteral("Card"), sdz, QStringLiteral("Card"));
        const QString newer = searches.create({}, QStringLiteral("Card"), sdz, QStringLiteral("Card"), {older});
        // No list yet: nothing to come back to.
        QVERIFY(searches.latest(sdz).isEmpty());
        QVERIFY(writeList(older));
        QVERIFY(writeList(newer));
        QVERIFY(setStarted(older, QDateTime::currentDateTimeUtc().addSecs(-3600)));
        searches.finish(newer, {{QStringLiteral("result"), QStringLiteral("stopped")},
                                {QStringLiteral("files"), 3},
                                {QStringLiteral("bytes"), 4096},
                                {QStringLiteral("elapsed"), 12},
                                {QStringLiteral("message"), QStringLiteral("not kept")}});
        const QVariantMap latest = searches.latest(sdz);
        QCOMPARE(plain(latest.value(QStringLiteral("folder")).toString()), plain(newer));
        QCOMPARE(plain(latest.value(QStringLiteral("catalogue")).toString()), plain(newer) + QStringLiteral("/found.jsonl"));
        QCOMPARE(latest.value(QStringLiteral("files")).toInt(), 3);
        QCOMPARE(latest.value(QStringLiteral("result")).toString(), QStringLiteral("stopped"));
        QVERIFY(latest.value(QStringLiteral("started")).toDateTime().isValid());
        QCOMPARE(note(newer).value(QStringLiteral("finished")).toObject().keys(),
                 (QStringList{QStringLiteral("bytes"), QStringLiteral("elapsed"), QStringLiteral("files"), QStringLiteral("result")}));
        // The older one, once the newer has gone.
        QVERIFY(QDir(newer).removeRecursively());
        QCOMPARE(plain(searches.latest(sdz).value(QStringLiteral("folder")).toString()), plain(older));
        QVERIFY(searches.latest(QStringLiteral("/dev/sdy")).isEmpty());
    }

    void oldSearchesAreTidied()
    {
        const SearchFolders searches;
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QString old = searches.create({}, QStringLiteral("Old"), QStringLiteral("/dev/sdz"), QStringLiteral("Card"));
        const QString running = searches.create({}, QStringLiteral("Running"), QStringLiteral("/dev/sdy"), QStringLiteral("Stick"));
        const QString recent = searches.create({}, QStringLiteral("Recent"), QStringLiteral("/dev/sdx"), QStringLiteral("Disk"));
        QVERIFY(setStarted(old, now.addDays(-20)));
        QVERIFY(setStarted(running, now.addDays(-20)));
        QVERIFY(setStarted(recent, now.addDays(-13)));
        QCOMPARE(searches.tidy({running}), 1);
        QVERIFY(!QFileInfo::exists(old));
        QVERIFY(QFileInfo::exists(running));
        QVERIFY(QFileInfo::exists(recent));
    }

    // When Salvor's folder is on the drive being searched, the search goes where the
    // person says, and Salvor looks after that place the same way.
    void aChosenPlaceIsLookedAfterToo()
    {
        const QString place = m_dir.filePath(QStringLiteral("On a USB stick"));
        QVERIFY(QDir().mkpath(place));
        const SearchFolders searches;
        const QString laptop = QStringLiteral("/dev/nvme0n1");
        const QString inRoot = searches.create({}, QStringLiteral("Laptop"), laptop, QStringLiteral("Laptop"));
        const QString there = searches.create(place, QStringLiteral("Laptop"), laptop, QStringLiteral("Laptop"));
        QCOMPARE(plain(there), place + QStringLiteral("/Laptop"));
        QVERIFY(!QFileInfo::exists(inRoot));
        QCOMPARE(searches.places().size(), 2);
        QVERIFY(writeList(there));
        QCOMPARE(plain(searches.latest(laptop).value(QStringLiteral("folder")).toString()), plain(there));

        // Searched again in Salvor's own folder: the search in the chosen place goes,
        // the place itself (the person's folder) stays, and once it holds no search,
        // Salvor forgets it.
        QVERIFY(!searches.create({}, QStringLiteral("Laptop"), laptop, QStringLiteral("Laptop")).isEmpty());
        QVERIFY(!QFileInfo::exists(there));
        QVERIFY(QFileInfo(place).isDir());
        QCOMPARE(searches.tidy(), 0);
        QCOMPARE(searches.places(), QStringList{searches.root()});

        // A chosen place that isn't there may be on a drive that's unplugged: it's kept.
        const QString unplugged = m_dir.filePath(QStringLiteral("Unplugged"));
        QVERIFY(QDir().mkpath(unplugged));
        QVERIFY(!searches.create(unplugged, QStringLiteral("Card"), QStringLiteral("/dev/sdz"), QStringLiteral("Card")).isEmpty());
        QVERIFY(QDir(unplugged).removeRecursively());
        searches.tidy();
        QCOMPARE(searches.places().size(), 2);
    }

    void aPlaceNeedsRoomOnADrive()
    {
        const SearchFolders searches;
        // Salvor's folder may not be there yet: the drive it would be on is checked.
        const QVariantMap info = searches.placeInfo({}, {});
        QCOMPARE(info.value(QStringLiteral("folder")).toString(), searches.root());
        QVERIFY(info.value(QStringLiteral("exists")).toBool());
        if (QStorageInfo(m_dir.path()).fileSystemType() == "tmpfs")
            QSKIP("the build folder is in memory");
        if (info.value(QStringLiteral("free")).toDouble() < double(SearchFolders::kMinimumRoom))
            QVERIFY(info.value(QStringLiteral("problem")).toString().contains(QStringLiteral("1 GB")));
        else
            QVERIFY2(!info.contains(QStringLiteral("problem")), qPrintable(info.value(QStringLiteral("problem")).toString()));
        const QString deeper = m_dir.filePath(QStringLiteral("a/b/c"));
        QCOMPARE(searches.placeInfo(deeper, {}).value(QStringLiteral("folder")).toString(), deeper);
    }
};

QTEST_GUILESS_MAIN(SearchesTest)
#include "tst_searches.moc"
