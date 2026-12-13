// SPDX-License-Identifier: GPL-3.0-or-later
// Search folders (SearchFolders): each search gets a folder with a note of the drive; a
// drive's new search replaces its old ones once it has listed files, and goes itself if
// it listed none; searches belong to a drive by its serial number, not the path it had;
// searches older than 14 days are tidied; folders Salvor didn't make are left alone; a
// drive's newest search is found again; a folder inside a search is known as one; a
// place chosen instead of Salvor's own folder is looked after the same way; and a scan
// that stopped, in either mode, is offered to carry on while PhotoRec's notes are there.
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

using namespace Qt::StringLiterals;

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

// A job_finished of a search that listed files.
const QVariantMap kListed{{u"result"_s, u"completed"_s}, {u"files"_s, 1}};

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
        AppSettings().setScanNotes({});
    }

    void cleanupTestCase()
    {
        AppSettings().setSearchPlaces({});
        AppSettings().setScanNotes({});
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

    // A drive searched again (twice in a minute here, so "(2)"). Starting removes nothing,
    // since the engine may still refuse the search. A search that lists nothing goes
    // itself, and the drive's earlier one stays; one that lists files replaces it. Other
    // drives' searches stay, and so does a search still running.
    void aDrivesNewSearchReplacesItsOldOnceItListsFiles()
    {
        const SearchFolders searches;
        const QString first = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        QVERIFY(writeList(first));
        const QString other = searches.create({}, u"Stick"_s, u"/dev/sdy"_s, u"Stick"_s);
        QVERIFY(writeList(other));
        const QString empty = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        QCOMPARE(plain(empty), m_root + u"/Card (2)"_s);
        QVERIFY(QFileInfo::exists(first));
        searches.finish(empty, {{u"result"_s, u"completed"_s}, {u"files"_s, 0}});
        QVERIFY(!QFileInfo::exists(empty));
        QVERIFY(QFileInfo::exists(first));

        const QString again = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        const QString running = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        QVERIFY(writeList(again));
        searches.finish(again, kListed, {running});
        QVERIFY(!QFileInfo::exists(first));
        QVERIFY(QFileInfo::exists(again));
        QVERIFY(QFileInfo::exists(running));
        QVERIFY(QFileInfo::exists(other));
    }

    // A drive's searches follow its serial number to wherever the drive is now, and
    // another drive given the same path (/dev/sdz, say) isn't taken for it.
    void searchesBelongToTheDriveNotThePath()
    {
        const SearchFolders searches;
        const QVariantMap card{{u"size"_s, 64e9}, {u"model"_s, u"SanDisk Ultra"_s}, {u"serial"_s, u"AA11"_s}};
        const QVariantMap stick{{u"size"_s, 32e9}, {u"model"_s, u"Kingston"_s}, {u"serial"_s, u"BB22"_s}};
        const QString cardSearch = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s, card);
        QVERIFY(writeList(cardSearch));
        const QJsonObject n = note(cardSearch);
        QCOMPARE(n.value(u"size"_s).toDouble(), 64e9);
        QCOMPARE(n.value(u"model"_s).toString(), u"SanDisk Ultra"_s);
        QCOMPARE(n.value(u"serial"_s).toString(), u"AA11"_s);

        // The card at another path, and another drive at its path.
        QCOMPARE(plain(searches.latest(u"/dev/sdy"_s, card).value(u"folder"_s).toString()), plain(cardSearch));
        QVERIFY(searches.latest(u"/dev/sdz"_s, stick).isEmpty());
        // Without a serial number: the path, unless the size or model says otherwise.
        QVERIFY(!searches.latest(u"/dev/sdz"_s, {{u"size"_s, 64e9}}).isEmpty());
        QVERIFY(searches.latest(u"/dev/sdz"_s, {{u"size"_s, 16e9}}).isEmpty());
        QVERIFY(searches.latest(u"/dev/sdz"_s, {{u"model"_s, u"Kingston"_s}}).isEmpty());
        QVERIFY(!searches.latest(u"/dev/sdz"_s).isEmpty());
        QVERIFY(searches.latest(u"/dev/sdy"_s).isEmpty());

        // The stick, searched at the card's old path, leaves the card's search alone; the
        // card, searched again at a new path, replaces it.
        const QString stickSearch = searches.create({}, u"Stick"_s, u"/dev/sdz"_s, u"Stick"_s, stick);
        QVERIFY(writeList(stickSearch));
        searches.finish(stickSearch, kListed);
        QVERIFY(QFileInfo::exists(cardSearch));
        const QString again = searches.create({}, u"Card"_s, u"/dev/sdx"_s, u"Card"_s, card);
        QVERIFY(writeList(again));
        searches.finish(again, kListed);
        QVERIFY(!QFileInfo::exists(cardSearch));
        QVERIFY(QFileInfo::exists(stickSearch));
    }

    // Salvor removes a search folder with everything in it, so nothing may be saved in
    // one (Desktop::folderInfo asks holding()).
    void aFolderInsideASearchIsKnown()
    {
        const SearchFolders searches;
        const QString folder = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        QVERIFY(QDir(folder).mkpath(u"copies/deeper"_s));
        QCOMPARE(plain(SearchFolders::holding(folder)), plain(folder));
        QCOMPARE(plain(SearchFolders::holding(folder + u"/copies/deeper"_s)), plain(folder));
        QCOMPARE(plain(SearchFolders::holding(folder + u"/not made yet"_s)), plain(folder));
        QVERIFY(SearchFolders::holding(m_root).isEmpty());
        QVERIFY(SearchFolders::holding(m_dir.path()).isEmpty());
        QVERIFY(SearchFolders::holding({}).isEmpty());
    }

    // The engine refused the search: its folder goes, but never one with a list or one
    // Salvor didn't make.
    void aSearchThatDidntStartIsRemoved()
    {
        const SearchFolders searches;
        const QString refused = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        searches.discard(refused);
        QVERIFY(!QFileInfo::exists(refused));
        const QString listed = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s);
        QVERIFY(writeList(listed));
        searches.discard(listed);
        QVERIFY(QFileInfo::exists(listed));
        QVERIFY(QDir(m_root).mkpath(u"Mine"_s));
        searches.discard(m_root + u"/Mine"_s);
        QVERIFY(QFileInfo::exists(m_root + u"/Mine"_s));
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
        const QString newer = searches.create({}, QStringLiteral("Card"), sdz, QStringLiteral("Card"));
        // No list yet, or an empty one: nothing to come back to.
        QVERIFY(searches.latest(sdz).isEmpty());
        QVERIFY(write(QDir(older).filePath(u"found.jsonl"_s), {}));
        QVERIFY(searches.latest(sdz).isEmpty());
        QVERIFY(writeList(older));
        QVERIFY(writeList(newer));
        QVERIFY(setStarted(older, QDateTime::currentDateTimeUtc().addSecs(-3600)));
        // (The older one is kept here, as if it were still running.)
        searches.finish(newer, {{QStringLiteral("result"), QStringLiteral("stopped")},
                                {QStringLiteral("files"), 3},
                                {QStringLiteral("bytes"), 4096},
                                {QStringLiteral("elapsed"), 12},
                                {QStringLiteral("message"), QStringLiteral("not kept")}},
                        {older});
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
        QVERIFY(writeList(inRoot));
        const QString there = searches.create(place, QStringLiteral("Laptop"), laptop, QStringLiteral("Laptop"));
        QCOMPARE(plain(there), place + QStringLiteral("/Laptop"));
        QCOMPARE(searches.places().size(), 2);
        QVERIFY(writeList(there));
        searches.finish(there, kListed);
        QVERIFY(!QFileInfo::exists(inRoot));
        QCOMPARE(plain(searches.latest(laptop).value(QStringLiteral("folder")).toString()), plain(there));

        // Searched again in Salvor's own folder: the search in the chosen place goes,
        // the place itself (the person's folder) stays, and once it holds no search,
        // Salvor forgets it.
        const QString back = searches.create({}, QStringLiteral("Laptop"), laptop, QStringLiteral("Laptop"));
        QVERIFY(writeList(back));
        searches.finish(back, kListed);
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

    // A list search that stopped before listing anything stays while PhotoRec's notes
    // (photorec.ses) are in it, with the request it started with; forgetting it removes
    // the notes, and the folder, which listed nothing.
    void aStoppedSearchCanCarryOn()
    {
        const SearchFolders searches;
        const QVariantMap drive{{u"serial"_s, u"AA11"_s}, {u"size"_s, 64e9}, {u"model"_s, u"Card"_s}};
        const QString folder = searches.create({}, u"Card"_s, u"/dev/sdz"_s, u"Card"_s, drive);
        const QVariantMap request{{u"path"_s, u"/dev/sdz"_s}, {u"destination"_s, folder}, {u"save"_s, u"list"_s},
                                  {u"paranoid"_s, 2}};
        searches.noteScan(request, u"Card"_s, drive);
        QVERIFY(searches.stopped(u"/dev/sdz"_s, drive).isEmpty());   // no notes from PhotoRec yet

        QVERIFY(write(QDir(folder).filePath(u"photorec.ses"_s), QByteArrayLiteral("#1\n")));
        searches.finish(folder, {{u"result"_s, u"stopped"_s}, {u"files"_s, 0}, {u"session_saved"_s, true}});
        QVERIFY(QFileInfo::exists(folder));
        const QVariantMap scan = searches.stopped(u"/dev/sdz"_s, drive);
        QCOMPARE(plain(scan.value(u"folder"_s).toString()), plain(folder));
        QVERIFY(scan.value(u"listed"_s).toBool());
        QCOMPARE(scan.value(u"result"_s).toString(), u"stopped"_s);
        QCOMPARE(scan.value(u"request"_s).toMap().value(u"paranoid"_s).toInt(), 2);
        // Another drive at the same path isn't offered it.
        QVERIFY(searches.stopped(u"/dev/sdz"_s, {{u"serial"_s, u"BB22"_s}}).isEmpty());

        searches.forgetScan(folder);
        QVERIFY(!QFileInfo::exists(folder));
        QVERIFY(searches.stopped(u"/dev/sdz"_s, drive).isEmpty());
    }

    // A scan that saves every file is noted in the settings: offered while its folder
    // holds PhotoRec's notes, with how it ended; dropped once it can't carry on; the
    // folder, the person's own, is never removed.
    void aScanThatSavesEveryFileCanCarryOn()
    {
        const SearchFolders searches;
        const QString folder = m_dir.filePath(u"Recovered"_s);
        QVERIFY(QDir().mkpath(folder));
        const QVariantMap drive{{u"serial"_s, u"AA11"_s}};
        searches.noteScan({{u"path"_s, u"/dev/sdz"_s}, {u"destination"_s, folder}, {u"save"_s, u"everything"_s}},
                          u"Card"_s, drive);
        QVERIFY(searches.stopped(u"/dev/sdz"_s, drive).isEmpty());

        QVERIFY(write(QDir(folder).filePath(u"photorec.ses"_s), QByteArrayLiteral("#1\n")));
        searches.finish(folder, {{u"result"_s, u"no_space"_s}, {u"files"_s, 12}, {u"session_saved"_s, true}});
        QVariantMap scan = searches.stopped(u"/dev/sdz"_s, drive);
        QCOMPARE(plain(scan.value(u"folder"_s).toString()), plain(folder));
        QVERIFY(!scan.value(u"listed"_s).toBool());
        QCOMPARE(scan.value(u"result"_s).toString(), u"no_space"_s);

        // Forgotten: the note goes, the folder and PhotoRec's notes stay.
        searches.forgetScan(folder);
        QVERIFY(searches.stopped(u"/dev/sdz"_s, drive).isEmpty());
        QVERIFY(QFileInfo::exists(QDir(folder).filePath(u"photorec.ses"_s)));

        // Noted again, then finished for good: PhotoRec removed its notes, and so the
        // scan isn't kept.
        searches.noteScan({{u"path"_s, u"/dev/sdz"_s}, {u"destination"_s, folder}, {u"save"_s, u"everything"_s}},
                          u"Card"_s, drive);
        QVERIFY(QFile::remove(QDir(folder).filePath(u"photorec.ses"_s)));
        searches.finish(folder, {{u"result"_s, u"completed"_s}, {u"files"_s, 40}});
        QVERIFY(searches.stopped(u"/dev/sdz"_s, drive).isEmpty());
        QVERIFY(AppSettings().scanNotes() == u"[]"_s);
        QVERIFY(QFileInfo(folder).isDir());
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
