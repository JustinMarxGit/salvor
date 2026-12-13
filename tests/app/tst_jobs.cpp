// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of a deep scan: EngineClient starts the real salvor-engine, runs a
// scan of an image made here, follows its progress and its end, refuses what the engine
// refuses, and stops a scan that hasn't been numbered yet. A scan that lists what it
// finds, and the files then saved from that list. A partition table type chosen for a
// drive, used when it's opened and scanned.
#include "AppSettings.h"
#include "EngineClient.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

constexpr qint64 MiB = 1024 * 1024;

// A small PNG of its own, different for each seed.
QByteArray png(int seed)
{
    QImage image(24, 16, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            image.setPixel(x, y, qRgb((x * seed + y * 7) & 255, (y * seed + 13) & 255, (x + y + seed) & 255));
    }
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return data;
}

// An image with no partition table: the files at 1 MiB, 2 MiB, ...; zeros elsewhere.
bool makeImage(const QString &path, qint64 size, const QList<QByteArray> &files)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !file.resize(size))
        return false;
    for (int i = 0; i < files.size(); ++i) {
        if (!file.seek((i + 1) * MiB) || file.write(files.at(i)) != files.at(i).size())
            return false;
    }
    return true;
}

// An MBR with one Linux partition from 4 MiB, 8 MiB long, and a file 1 MiB into it.
bool makeMbrImage(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !file.resize(16 * MiB))
        return false;
    // Status, CHS start, type, CHS end, first sector, sectors (little-endian).
    QByteArray entry("\x00\xfe\xff\xff\x83\xfe\xff\xff", 8);
    for (const quint32 value : {quint32(4 * MiB / 512), quint32(8 * MiB / 512)}) {
        for (int i = 0; i < 4; ++i)
            entry.append(char((value >> (8 * i)) & 0xff));
    }
    return file.seek(446) && file.write(entry) == 16 && file.seek(510) && file.write("\x55\xaa", 2) == 2
        && file.seek(5 * MiB) && file.write(data) == data.size();
}

QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// found.jsonl, a file a line.
QList<QJsonObject> listed(const QString &catalogue)
{
    QList<QJsonObject> files;
    for (const QByteArray &line : contents(catalogue).split('\n')) {
        if (!line.isEmpty())
            files << QJsonDocument::fromJson(line).object();
    }
    return files;
}

QVariantMap scan(const QString &image, const QString &destination)
{
    return QVariantMap{{QStringLiteral("path"), image},
                       {QStringLiteral("partition"), QVariant::fromValue(nullptr)},
                       {QStringLiteral("destination"), destination},
                       {QStringLiteral("space"), QStringLiteral("whole")},
                       {QStringLiteral("filesystem"), QStringLiteral("other")},
                       {QStringLiteral("paranoid"), 1},
                       {QStringLiteral("map_cells"), 16}};
}

} // namespace

class JobsTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_small;
    QString m_big;

    QString newFolder(const QString &name)
    {
        QDir(m_dir.path()).mkpath(name);
        return m_dir.filePath(name);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        // Without these, QSettings on Windows (the registry) reads and writes nothing:
        // the table type and log settings these tests choose would be lost.
        QCoreApplication::setOrganizationName(QStringLiteral("SalvorTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_jobs"));
        qputenv("SALVOR_ENGINE", SALVOR_ENGINE_PATH);
        QVERIFY(m_dir.isValid());
        m_small = m_dir.filePath(QStringLiteral("small.img"));
        QVERIFY(makeImage(m_small, 8 * MiB, {png(1), png(3)}));
        // Big enough that a scan takes a moment, so it can be stopped.
        m_big = m_dir.filePath(QStringLiteral("big.img"));
        QVERIFY(makeImage(m_big, 2048 * MiB, {png(5)}));
    }

    void formatsArriveWithCategories()
    {
        EngineClient client;
        QTRY_VERIFY_WITH_TIMEOUT(!client.formats().isEmpty(), 20000);
        const QVariantMap first = client.formats().first().toMap();
        QVERIFY(first.contains(QStringLiteral("index")));
        QVERIFY(first.contains(QStringLiteral("categories")));
    }

    void aScanRunsAndFinishes()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        const QString out = newFolder(QStringLiteral("out"));
        client.startDeepScan(scan(m_small, out));

        // Listed at once, before the engine answers.
        QCOMPARE(client.jobs().size(), 1);
        QCOMPARE(client.jobs().first().toMap().value(QStringLiteral("state")).toString(), QStringLiteral("starting"));
        QVERIFY(client.jobRunning());

        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap job = ended.first().first().toMap();
        const QVariantMap finished = job.value(QStringLiteral("finished")).toMap();
        QCOMPARE(job.value(QStringLiteral("state")).toString(), QStringLiteral("finished"));
        QCOMPARE(finished.value(QStringLiteral("result")).toString(), QStringLiteral("completed"));
        QCOMPARE(finished.value(QStringLiteral("files")).toInt(), 2);
        QCOMPARE(finished.value(QStringLiteral("types")).toMap().value(QStringLiteral("png")).toInt(), 2);
        QVERIFY(job.value(QStringLiteral("job")).toInt() > 0);
        QVERIFY(!client.jobRunning());
        QVERIFY(QFile::exists(out + QStringLiteral("/recup_dir.1/report.xml")));

        // The sector map and the newest files stay with the job: 8 MiB in 16 parts of
        // 512 KiB, the PNGs at 1 and 2 MiB.
        const QVariantList map = job.value(QStringLiteral("map")).toList();
        const QStringList mapTypes = job.value(QStringLiteral("mapTypes")).toStringList();
        QCOMPARE(map.size(), 16);
        QCOMPARE(mapTypes, QStringList{QStringLiteral("png")});
        for (int cell = 0; cell < map.size(); ++cell)
            QCOMPARE(map.at(cell).toInt(), cell == 2 || cell == 4 ? 0 : -1);
        const QVariantList newest = job.value(QStringLiteral("newest")).toList();
        QCOMPARE(newest.size(), 2);
        QCOMPARE(newest.first().toMap().value(QStringLiteral("file")).toString(), QStringLiteral("recup_dir.1/f0004096.png"));
        QCOMPARE(newest.last().toMap().value(QStringLiteral("file")).toString(), QStringLiteral("recup_dir.1/f0002048.png"));
        // Files by extension as saved, kept with the job like the newest files.
        QCOMPARE(job.value(QStringLiteral("saved")).toMap(), (QVariantMap{{QStringLiteral("png"), 2}}));

        // New scan: the finished job leaves the list.
        client.forgetJob(job.value(QStringLiteral("id")).toInt());
        QVERIFY(client.jobs().isEmpty());
    }

    // Search first, then choose: the scan keeps a list and no files, and the files
    // chosen from it are read from the drive, byte for byte, under the names chosen.
    void listThenSave()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        const QString search = newFolder(QStringLiteral("search"));
        QVariantMap params = scan(m_small, search);
        params.insert(QStringLiteral("save"), QStringLiteral("list"));
        client.startDeepScan(params);
        QCOMPARE(client.jobs().first().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("deep-scan"));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap finished = ended.first().first().toMap().value(QStringLiteral("finished")).toMap();
        QCOMPARE(finished.value(QStringLiteral("result")).toString(), QStringLiteral("completed"));
        QCOMPARE(finished.value(QStringLiteral("files")).toInt(), 2);
        QCOMPARE(finished.value(QStringLiteral("catalogue")).toString(), QStringLiteral("found.jsonl"));
        QVERIFY(!QFileInfo::exists(search + QStringLiteral("/recup_dir.1")));

        const QString catalogue = search + QStringLiteral("/found.jsonl");
        const QList<QJsonObject> files = listed(catalogue);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.at(0).value(QStringLiteral("name")).toString(), QStringLiteral("f0002048.png"));
        QCOMPARE(files.at(1).value(QStringLiteral("name")).toString(), QStringLiteral("f0004096.png"));
        const int first = files.at(0).value(QStringLiteral("id")).toInt();
        const int second = files.at(1).value(QStringLiteral("id")).toInt();

        const QString out = newFolder(QStringLiteral("chosen"));
        const QVariantMap save{
            {QStringLiteral("path"), m_small},
            {QStringLiteral("catalogue"), catalogue},
            {QStringLiteral("destination"), out},
            {QStringLiteral("files"), QVariantList{QVariantMap{{QStringLiteral("id"), first}, {QStringLiteral("name"), QStringLiteral("Holiday.png")}},
                                                   QVariantMap{{QStringLiteral("id"), second}}}}};
        ended.clear();
        QVERIFY(client.saveFound(save) > 0);
        QCOMPARE(client.jobs().last().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("save"));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap job = ended.first().first().toMap();
        QCOMPARE(job.value(QStringLiteral("kind")).toString(), QStringLiteral("save"));
        const QVariantMap result = job.value(QStringLiteral("finished")).toMap();
        QCOMPARE(result.value(QStringLiteral("result")).toString(), QStringLiteral("completed"));
        QCOMPARE(result.value(QStringLiteral("saved")).toList().size(), 2);
        QCOMPARE(contents(out + QStringLiteral("/Holiday.png")), png(1));
        QCOMPARE(contents(out + QStringLiteral("/f0004096.png")), png(3));
        // Noted beside the list, for the found-files list to show after a restart.
        const QString noted = search + QStringLiteral("/saved.jsonl");
        QList<QJsonObject> lines = listed(noted);
        QCOMPARE(lines.size(), 2);
        QCOMPARE(lines.at(0).value(QStringLiteral("id")).toInt(), first);
        QCOMPARE(lines.at(0).value(QStringLiteral("name")).toString(), QStringLiteral("Holiday.png"));
        QCOMPARE(QDir::fromNativeSeparators(lines.at(0).value(QStringLiteral("folder")).toString()), QDir::fromNativeSeparators(out));

        // Saved again into the same folder: nothing is written over.
        ended.clear();
        QVERIFY(client.saveFound(save) > 0);
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        QCOMPARE(contents(out + QStringLiteral("/Holiday (2).png")), png(1));
        QCOMPARE(contents(out + QStringLiteral("/f0004096 (2).png")), png(3));
        QCOMPARE(listed(noted).size(), 4);

        // A copy to look at: the same job, kept out of the Activity panel, and not
        // noted as saved (copy: true).
        const QString copies = newFolder(QStringLiteral("search/copies"));
        ended.clear();
        QVERIFY(client.saveFound({{QStringLiteral("path"), m_small},
                                  {QStringLiteral("catalogue"), catalogue},
                                  {QStringLiteral("destination"), copies},
                                  {QStringLiteral("copy"), true},
                                  {QStringLiteral("files"), QVariantList{QVariantMap{{QStringLiteral("id"), second}}}}},
                                 true) > 0);
        QCOMPARE(client.jobs().last().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("preview"));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        QCOMPARE(ended.first().first().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("preview"));
        QCOMPARE(contents(copies + QStringLiteral("/f0004096.png")), png(3));
        QCOMPARE(listed(noted).size(), 4);
    }

    // A save the engine refuses says which job it was, and what it was asked to do: the
    // found-files list knows its own by the list it saves from.
    void aRefusedSaveSaysSo()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy refused(&client, &EngineClient::jobRefused);
        const QString catalogue = m_dir.filePath(QStringLiteral("no-such-list.jsonl"));
        const int id = client.saveFound({{QStringLiteral("path"), m_small},
                                         {QStringLiteral("catalogue"), catalogue},
                                         {QStringLiteral("destination"), newFolder(QStringLiteral("refused"))},
                                         {QStringLiteral("files"), QVariantList{QVariantMap{{QStringLiteral("id"), 1}}}}});
        QTRY_COMPARE_WITH_TIMEOUT(refused.size(), 1, 20000);
        QCOMPARE(refused.first().at(0).toString(), m_small);
        QVERIFY(!refused.first().at(1).toString().isEmpty());
        QCOMPARE(refused.first().at(2).toString(), QStringLiteral("save"));
        QCOMPARE(refused.first().at(3).toInt(), id);
        QCOMPARE(refused.first().at(4).toMap().value(QStringLiteral("catalogue")).toString(), catalogue);
        QVERIFY(client.jobs().isEmpty());
    }

    void whatTheEngineRefusesLeavesTheList()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy refused(&client, &EngineClient::jobRefused);
        const QString folder = m_dir.filePath(QStringLiteral("no-such-folder"));
        client.startDeepScan(scan(m_small, folder));
        QTRY_COMPARE_WITH_TIMEOUT(refused.size(), 1, 20000);
        QCOMPARE(refused.first().at(0).toString(), m_small);
        QVERIFY(!refused.first().at(1).toString().isEmpty());
        // Its destination, for the window to remove the search folder it made.
        QCOMPARE(refused.first().at(4).toMap().value(QStringLiteral("destination")).toString(), folder);
        QVERIFY(client.jobs().isEmpty());
        QVERIFY(!client.jobRunning());
    }

    void stopBeforeTheEngineAnswers()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        client.startDeepScan(scan(m_big, newFolder(QStringLiteral("stopped"))));
        const int id = client.jobs().first().toMap().value(QStringLiteral("id")).toInt();
        client.stopJob(id);
        QCOMPARE(client.jobs().first().toMap().value(QStringLiteral("state")).toString(), QStringLiteral("stopping"));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap finished = ended.first().first().toMap().value(QStringLiteral("finished")).toMap();
        // A fast computer may finish first; either way the job ends once.
        QVERIFY2(QStringList({QStringLiteral("stopped"), QStringLiteral("completed")})
                     .contains(finished.value(QStringLiteral("result")).toString()),
                 qPrintable(finished.value(QStringLiteral("message")).toString()));
    }

    void grantAdminWaitsForAScan()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy adminFailed(&client, &EngineClient::adminFailed);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        client.startDeepScan(scan(m_big, newFolder(QStringLiteral("admin"))));
        if (!client.admin()) {
            client.grantAdmin();
            QCOMPARE(adminFailed.size(), 1);
            QVERIFY(!client.elevating());
        }
        client.stopJob(client.jobs().first().toMap().value(QStringLiteral("id")).toInt());
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
    }

    // Settings → Logging reaches every scan: PhotoRec's log under the name chosen, or
    // none.
    void theLogSettingsReachAScan()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        AppSettings settings;
        settings.setToolLog(QStringLiteral("append"));
        settings.setToolLogName(QStringLiteral("card.log"));
        const QString named = newFolder(QStringLiteral("log-named"));
        client.startDeepScan(scan(m_small, named));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        QVERIFY(QFile::exists(named + QStringLiteral("/card.log")));
        QVERIFY(!QFile::exists(named + QStringLiteral("/photorec.log")));

        settings.setToolLog(QStringLiteral("none"));
        const QString none = newFolder(QStringLiteral("log-none"));
        client.startDeepScan(scan(m_small, none));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 2, 60000);
        QCOMPARE(QDir(none).entryList({QStringLiteral("*.log")}, QDir::Files), QStringList());
        settings.setToolLog(QStringLiteral("append"));
        settings.setToolLogName(QStringLiteral("photorec.log"));
    }

    // What a choice is remembered by: an image's path; a drive's model, serial number
    // and size, or its path and size without a serial number.
    void tableChoicesAreKeptByDrive()
    {
        const QString image = m_dir.filePath(QStringLiteral("x.img"));
        QCOMPARE(EngineClient::tableKey({{QStringLiteral("path"), image}, {QStringLiteral("image"), true}}),
                 QStringLiteral("image\t") + QFileInfo(image).absoluteFilePath());
        const QVariantMap drive{{QStringLiteral("path"), QStringLiteral("/dev/sdb")},
                                {QStringLiteral("model"), QStringLiteral("SanDisk Ultra")},
                                {QStringLiteral("serial"), QStringLiteral("4C53")},
                                {QStringLiteral("size"), 64021856256.0},
                                {QStringLiteral("image"), false}};
        QCOMPARE(EngineClient::tableKey(drive), QStringLiteral("drive\tSanDisk Ultra\t4C53\t64021856256"));
        QVariantMap moved = drive;
        moved.insert(QStringLiteral("path"), QStringLiteral("/dev/sdc"));
        QCOMPARE(EngineClient::tableKey(moved), EngineClient::tableKey(drive));
        QVariantMap noSerial = drive;
        noSerial.remove(QStringLiteral("serial"));
        QCOMPARE(EngineClient::tableKey(noSerial), QStringLiteral("drive\t/dev/sdb\t64021856256"));
    }

    // Overview → Change…: the type chosen is the one the drive is opened and scanned
    // with, until it's set back.
    void aChosenTableTypeIsUsed()
    {
        AppSettings().setDiskTables({});
        const QString image = m_dir.filePath(QStringLiteral("mbr.img"));
        QVERIFY(makeMbrImage(image, png(7)));
        const QVariantMap source{{QStringLiteral("path"), image}, {QStringLiteral("image"), true}};
        const QVariantMap partition{{QStringLiteral("start"), 4 * MiB / 512}, {QStringLiteral("size"), 8 * MiB}};

        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy opened(&client, &EngineClient::sourceOpened);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        const auto open = [&]() {
            opened.clear();
            client.openSource(image);
            [&]() { QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 20000); }();
            return opened.first().at(1).toMap();
        };
        const auto scanEnds = [&](const QVariantMap &extra) {
            ended.clear();
            QVariantMap params = scan(image, newFolder(QStringLiteral("table-") + QString::number(QDateTime::currentMSecsSinceEpoch())));
            params.insert(QStringLiteral("partition"), partition);
            params.insert(extra);
            client.startDeepScan(params);
            [&]() { QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000); }();
            const QVariantMap job = ended.first().first().toMap();
            client.forgetJob(job.value(QStringLiteral("id")).toInt());
            return job.value(QStringLiteral("finished")).toMap().value(QStringLiteral("result")).toString();
        };

        QVariantMap result = open();
        QVariantMap table = result.value(QStringLiteral("table")).toMap();
        QCOMPARE(table.value(QStringLiteral("type")).toString(), QStringLiteral("intel"));
        QCOMPARE(table.value(QStringLiteral("chosen")).toBool(), false);
        QCOMPARE(result.value(QStringLiteral("partitions")).toList().size(), 1);
        QCOMPARE(scanEnds({}), QStringLiteral("completed"));

        client.chooseTable(source, QStringLiteral("none"));
        QCOMPARE(client.chosenTable(source), QStringLiteral("none"));
        result = open();
        table = result.value(QStringLiteral("table")).toMap();
        QCOMPARE(table.value(QStringLiteral("type")).toString(), QStringLiteral("none"));
        QCOMPARE(table.value(QStringLiteral("chosen")).toBool(), true);
        QCOMPARE(table.value(QStringLiteral("detected_type")).toString(), QStringLiteral("intel"));
        // Read with no table, the partition isn't there for a scan either...
        QCOMPARE(scanEnds({}), QStringLiteral("failed"));
        // ...unless the request says otherwise: null is TestDisk's own.
        QCOMPARE(scanEnds({{QStringLiteral("table"), QVariant::fromValue(nullptr)}}), QStringLiteral("completed"));

        client.chooseTable(source, {});
        QCOMPARE(client.chosenTable(source), QString());
        table = open().value(QStringLiteral("table")).toMap();
        QCOMPARE(table.value(QStringLiteral("type")).toString(), QStringLiteral("intel"));
        QCOMPARE(table.value(QStringLiteral("chosen")).toBool(), false);
    }
};

QTEST_GUILESS_MAIN(JobsTest)
#include "tst_jobs.moc"
