// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of the Partitions tab: EngineClient runs a partition search on an image
// made here (a FAT16 filesystem whose partition table is gone) as a job and keeps the
// lines it finds, Skip and Jump reach the search, a drive's pending changes are kept and
// forgotten, and the table is written with its backup in Salvor's data folder, then put
// back from that backup.
#include "EngineClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#endif

namespace {

constexpr qint64 MiB = 1024 * 1024;
constexpr int Sector = 512;
constexpr quint32 FatStart = 2048;   // sectors
constexpr quint32 FatSectors = 32768;  // 16 MiB

// An empty FAT16 filesystem of 16 MiB, as tests/engine/test_files.py makes it: 2 KiB
// clusters, one reserved sector, two FATs of 32 sectors, 512 root entries, label CARD.
QByteArray fat16()
{
    QByteArray data(64 * Sector + 2 * Sector, '\0');
    uchar *boot = reinterpret_cast<uchar *>(data.data());
    memcpy(boot, "\xeb\x3c\x90" "MSWIN4.1", 11);
    qToLittleEndian<quint16>(Sector, boot + 11);
    boot[13] = 4;                                  // sectors per cluster
    qToLittleEndian<quint16>(1, boot + 14);        // reserved sectors
    boot[16] = 2;                                  // FATs
    qToLittleEndian<quint16>(512, boot + 17);      // root entries
    qToLittleEndian<quint16>(FatSectors, boot + 19);
    boot[21] = 0xf8;                               // media
    qToLittleEndian<quint16>(32, boot + 22);       // sectors per FAT
    qToLittleEndian<quint16>(32, boot + 24);       // sectors per track
    qToLittleEndian<quint16>(64, boot + 26);       // heads
    boot[36] = 0x80;
    boot[38] = 0x29;
    qToLittleEndian<quint32>(0x1234abcd, boot + 39);
    memcpy(boot + 43, "CARD       FAT16   ", 19);
    boot[510] = 0x55;
    boot[511] = 0xaa;
    for (int copy = 0; copy < 2; ++copy)
        memcpy(boot + (1 + copy * 32) * Sector, "\xf8\xff\xff\xff", 4);
    return data;
}

// A 64 MiB image: the filesystem at sector 2048 and no partition table (zeros at sector 0).
bool makeImage(const QString &path)
{
    QFile file(path);
    const QByteArray fs = fat16();
    return file.open(QIODevice::WriteOnly) && file.resize(64 * MiB) && file.seek(qint64(FatStart) * Sector)
        && file.write(fs) == fs.size();
}

constexpr qint64 BigSize = qint64(1) << 40;
constexpr qint64 BigListed = BigSize / Sector * 6 / 10;  // sectors

// 1 TiB and empty but for an MBR listing a Linux partition of 1 MiB at 60% of it, where
// there's nothing. Sparse, so it takes no room (on NTFS too).
bool makeBigImage(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
#ifdef Q_OS_WIN
    DWORD returned = 0;
    if (!DeviceIoControl(HANDLE(_get_osfhandle(file.handle())), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr))
        return false;
#endif
    QByteArray mbr(Sector, '\0');
    uchar *entry = reinterpret_cast<uchar *>(mbr.data()) + 446;
    memcpy(entry, "\x00\xfe\xff\xff\x83\xfe\xff\xff", 8);
    qToLittleEndian<quint32>(quint32(BigListed), entry + 8);
    qToLittleEndian<quint32>(2048, entry + 12);
    mbr[510] = char(0x55);
    mbr[511] = char(0xaa);
    return file.resize(BigSize) && file.write(mbr) == mbr.size();
}

QByteArray firstSector(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(Sector) : QByteArray();
}

} // namespace

class PartitionsTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_image;
    QString m_big;
    QJSEngine m_js;

    // A client the JS engine knows, so answers reach callbacks; kept by C++.
    void expose(EngineClient &client)
    {
        QJSEngine::setObjectOwnership(&client, QJSEngine::CppOwnership);
        m_js.newQObject(&client);
    }

    // Sends a request answered through a QML-style callback(result, error), and waits for
    // the answer: {result, error}; empty when none came.
    QVariantMap answered(const std::function<void(const QJSValue &)> &send)
    {
        QJSValue global = m_js.globalObject();
        global.setProperty(QStringLiteral("answer"), QJSValue(QJSValue::UndefinedValue));
        send(m_js.evaluate(QStringLiteral("(function (result, error) { answer = {result: result, error: error}; })")));
        if (!QTest::qWaitFor([&] { return !global.property(QStringLiteral("answer")).isUndefined(); }, 60000))
            return {};
        return global.property(QStringLiteral("answer")).toVariant().toMap();
    }

    static QVariantMap search(const QString &image, int depth)
    {
        return QVariantMap{{QStringLiteral("path"), image},
                           {QStringLiteral("table"), QStringLiteral("intel")},
                           {QStringLiteral("depth"), depth}};
    }

    static QString testBackups()
    {
        return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/backups");
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("SalvorTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_partitions"));
        qputenv("SALVOR_ENGINE", SALVOR_ENGINE_PATH);
        QVERIFY(m_dir.isValid());
        m_image = m_dir.filePath(QStringLiteral("card.img"));
        QVERIFY(makeImage(m_image));
        m_big = m_dir.filePath(QStringLiteral("big.img"));
        QVERIFY(makeBigImage(m_big));
        // Only this test's own folder, in Qt's test-mode data folder.
        QVERIFY(testBackups().contains(QStringLiteral("tst_partitions")));
        QDir(testBackups()).removeRecursively();
    }

    void cleanupTestCase()
    {
        QDir(testBackups()).removeRecursively();
    }

    // Quick Search as a job: TestDisk's lines arrive while it runs and stay with the job.
    void aSearchFindsTheLostPartition()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        const int id = client.searchPartitions(search(m_image, 0));
        QVERIFY(id > 0);
        QCOMPARE(client.jobs().first().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("partition-search"));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap job = ended.first().first().toMap();
        const QVariantMap finished = job.value(QStringLiteral("finished")).toMap();
        QCOMPARE(finished.value(QStringLiteral("result")).toString(), QStringLiteral("completed"));
        const QVariantList partitions = finished.value(QStringLiteral("partitions")).toList();
        QCOMPARE(partitions.size(), 1);
        const QVariantMap part = partitions.first().toMap();
        QCOMPARE(part.value(QStringLiteral("start")).toLongLong(), qint64(FatStart));
        QCOMPARE(part.value(QStringLiteral("size")).toLongLong(), qint64(FatSectors) * Sector);
        QCOMPARE(part.value(QStringLiteral("fs")).toString(), QStringLiteral("fat16"));
        QCOMPARE(part.value(QStringLiteral("label")).toString(), QStringLiteral("CARD"));
        QVERIFY(part.contains(QStringLiteral("td")));
        // The line TestDisk shows for it, kept with the job and not in its progress.
        const QVariantList found = job.value(QStringLiteral("found")).toList();
        QCOMPARE(found.size(), 1);
        QVERIFY2(found.first().toString().contains(QStringLiteral("CARD")), qPrintable(found.first().toString()));
        QVERIFY(!job.value(QStringLiteral("progress")).toMap().contains(QStringLiteral("found")));
        // The same find as a place: what it is, where, and that the table never listed it.
        const QVariantList places = job.value(QStringLiteral("places")).toList();
        QCOMPARE(places.size(), 1);
        const QVariantMap place = places.first().toMap();
        QCOMPARE(place.value(QStringLiteral("fs")).toString(), QStringLiteral("fat16"));
        QCOMPARE(place.value(QStringLiteral("label")).toString(), QStringLiteral("CARD"));
        QCOMPARE(place.value(QStringLiteral("start")).toLongLong(), qint64(FatStart));
        QCOMPARE(place.value(QStringLiteral("size")).toLongLong(), qint64(FatSectors) * Sector);
        QCOMPARE(place.value(QStringLiteral("in_table")).toBool(), false);
        QVERIFY(place.value(QStringLiteral("hits")).toInt() >= 1);
        QCOMPARE(job.value(QStringLiteral("foundCount")).toInt(), found.size());
        QVERIFY(!job.value(QStringLiteral("progress")).toMap().contains(QStringLiteral("found_parts")));
        QCOMPARE(firstSector(m_image), QByteArray(Sector, '\0'));
        client.forgetJob(id);
        // TestDisk's own lines, in testdisk.log beside the backups (Add to them, the default).
        QFile log(client.testdiskLog());
        QCOMPARE(QFileInfo(log).absolutePath(), testBackups());
        QVERIFY2(log.open(QIODevice::ReadOnly), qPrintable(log.fileName()));
        const QString text = QString::fromUtf8(log.readAll());
        QVERIFY2(text.contains(QStringLiteral(", TestDisk ")), qPrintable(text.left(400)));
        QVERIFY2(text.contains(QStringLiteral("CARD")), qPrintable(text.left(2000)));
    }

    // Jump (+) and Skip (F) reach a running search, as in the engine's own test: a
    // Deeper Search of an empty 1 TiB image whose table lists a partition at 60% of it.
    void jumpAndSkipReachTheSearch()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        // Not a job: ignored.
        client.controlJob(12345, QStringLiteral("jump"));
        const int id = client.searchPartitions(search(m_big, 2));
        const auto done = [&client] {
            return client.jobs().first().toMap().value(QStringLiteral("progress")).toMap()
                .value(QStringLiteral("done")).toLongLong();
        };
        QTRY_VERIFY_WITH_TIMEOUT(done() > 0, 20000);
        const qint64 first = done();
        // About 5% further on: far more than a few seconds of reading.
        client.controlJob(id, QStringLiteral("jump"));
        QTRY_VERIFY_WITH_TIMEOUT(done() >= first + BigSize * 45 / 1000, 5000);
        QVERIFY(done() < BigListed * Sector);
        // On to the next place the table points at.
        client.controlJob(id, QStringLiteral("skip"));
        QTRY_VERIFY_WITH_TIMEOUT(done() >= BigListed * Sector, 5000);
        client.stopJob(id);
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantMap finished = ended.first().first().toMap().value(QStringLiteral("finished")).toMap();
        QCOMPARE(finished.value(QStringLiteral("result")).toString(), QStringLiteral("stopped"));
        QCOMPARE(finished.value(QStringLiteral("partitions")).toList().size(), 0);
        // Finished: nothing to send it to any more.
        client.controlJob(id, QStringLiteral("jump"));
    }

    void pendingChangesAreKeptPerDrive()
    {
        EngineClient client;
        QSignalSpy changed(&client, &EngineClient::pendingChanged);
        const QVariantMap entry{{QStringLiteral("what"), QStringLiteral("partition table")},
                                {QStringLiteral("changes"), 1}};
        client.setPending(m_image, entry);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(client.pending().value(m_image).toMap(), entry);
        client.setPending(m_image, entry);  // the same again: no news
        QCOMPARE(changed.size(), 1);
        client.discardPending(QStringLiteral("/dev/elsewhere"));
        QCOMPARE(changed.size(), 1);
        client.discardPending(m_image);
        QCOMPARE(changed.size(), 2);
        QVERIFY(client.pending().isEmpty());
    }

    // Found, staged, written with a backup in Salvor's data folder, then undone from it.
    void writeThenUndo()
    {
        EngineClient client;
        expose(client);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy ended(&client, &EngineClient::jobEnded);
        QSignalSpy writes(&client, &EngineClient::writesChanged);
        client.searchPartitions(search(m_image, 0));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 60000);
        const QVariantList found = ended.first().first().toMap().value(QStringLiteral("finished")).toMap()
                                       .value(QStringLiteral("partitions")).toList();
        QCOMPARE(found.size(), 1);

        QVariantMap staged = answered([&](const QJSValue &callback) {
            client.call(QStringLiteral("stage_partitions"),
                        {{QStringLiteral("path"), m_image}, {QStringLiteral("table"), QStringLiteral("intel")},
                         {QStringLiteral("partitions"), found}},
                        callback);
        });
        QVERIFY2(staged.value(QStringLiteral("error")).toMap().isEmpty(), qPrintable(QJsonDocument(QJsonObject::fromVariantMap(staged)).toJson()));
        const QVariantMap stagedResult = staged.value(QStringLiteral("result")).toMap();
        const QVariantList changes = stagedResult.value(QStringLiteral("changes")).toList();
        QCOMPARE(changes.size(), 1);
        // As the system will number the partition, and as it had them before: none.
        const QVariantList layout = stagedResult.value(QStringLiteral("layout")).toList();
        QCOMPARE(layout.size(), 1);
        QCOMPARE(layout.first().toMap().value(QStringLiteral("number")).toInt(), 1);
        QCOMPARE(layout.first().toMap().value(QStringLiteral("start")).toLongLong(), qint64(FatStart) * Sector);
        QCOMPARE(layout.first().toMap().value(QStringLiteral("size")).toLongLong(), qint64(FatSectors) * Sector);
        QVERIFY(stagedResult.value(QStringLiteral("layout_before")).toList().isEmpty());
        client.setPending(m_image, {{QStringLiteral("what"), QStringLiteral("partition table")}});

        // As the Review dialog sends it.
        const QVariantMap written = answered([&](const QJSValue &callback) {
            client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes},
                                 {QStringLiteral("size"), 64 * MiB}, {QStringLiteral("layout"), layout},
                                 {QStringLiteral("layout_before"), stagedResult.value(QStringLiteral("layout_before"))}},
                                QStringLiteral("the partition table"), callback);
        });
        QVERIFY2(written.value(QStringLiteral("error")).toMap().isEmpty(), qPrintable(QJsonDocument(QJsonObject::fromVariantMap(written)).toJson()));
        const QVariantMap result = written.value(QStringLiteral("result")).toMap();
        QCOMPARE(result.value(QStringLiteral("written")).toInt(), Sector);
        QCOMPARE(result.value(QStringLiteral("reread")).toString(), QStringLiteral("not_needed"));

        // The table on the image: one entry, the filesystem's place.
        const QByteArray table = firstSector(m_image);
        const uchar *entry = reinterpret_cast<const uchar *>(table.constData()) + 446;
        QCOMPARE(qFromLittleEndian<quint32>(entry + 8), FatStart);
        QCOMPARE(qFromLittleEndian<quint32>(entry + 12), FatSectors);
        QCOMPARE(table.mid(510, 2), QByteArray("\x55\xaa", 2));

        // Listed in writes, the backup in Salvor's data folder, the pending entry gone.
        QCOMPARE(writes.size(), 1);
        QCOMPARE(client.writes().size(), 1);
        const QVariantMap write = client.writes().first().toMap();
        QCOMPARE(write.value(QStringLiteral("path")).toString(), m_image);
        QCOMPARE(write.value(QStringLiteral("what")).toString(), QStringLiteral("the partition table"));
        QCOMPARE(write.value(QStringLiteral("undone")).toBool(), false);
        const QString backup = write.value(QStringLiteral("backup")).toString();
        QCOMPARE(QFileInfo(backup).absolutePath(), QFileInfo(client.backupFolder()).absoluteFilePath());
        QCOMPARE(client.backupFolder(), testBackups());
        QVERIFY2(QFileInfo(backup).fileName().startsWith(QStringLiteral("card.img ")), qPrintable(backup));
        QFile file(backup);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(saved.value(QStringLiteral("salvor_backup")).toInt(), 1);
        QCOMPARE(saved.value(QStringLiteral("size")).toInteger(), 64 * MiB);
        QVERIFY(saved.value(QStringLiteral("layout_before")).isArray());
        QVERIFY(saved.value(QStringLiteral("layout_before")).toArray().isEmpty());
        QVERIFY(client.pending().isEmpty());

        // Undo: the sector as it was, and the write marked undone.
        QSignalSpy undoneNow(&client, &EngineClient::writeUndone);
        const QVariantMap undone = answered([&](const QJSValue &callback) {
            client.undoWrite(write.value(QStringLiteral("id")).toInt(), callback);
        });
        QVERIFY2(undone.value(QStringLiteral("error")).toMap().isEmpty(), qPrintable(QJsonDocument(QJsonObject::fromVariantMap(undone)).toJson()));
        QCOMPARE(firstSector(m_image), QByteArray(Sector, '\0'));
        QCOMPARE(writes.size(), 2);
        QCOMPARE(client.writes().first().toMap().value(QStringLiteral("undone")).toBool(), true);
        QCOMPARE(undoneNow.size(), 1);
        QCOMPARE(undoneNow.first().at(0).toInt(), write.value(QStringLiteral("id")).toInt());
        QCOMPARE(undoneNow.first().at(1).toString(), m_image);

        // Once only.
        const QVariantMap again = answered([&](const QJSValue &callback) {
            client.undoWrite(write.value(QStringLiteral("id")).toInt(), callback);
        });
        QCOMPARE(again.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("bad_params"));
        QCOMPARE(undoneNow.size(), 1);

        // A second write of the same changes gets a backup of its own.
        const QVariantMap second = answered([&](const QJSValue &callback) {
            client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes}},
                                QStringLiteral("the partition table"), callback);
        });
        QVERIFY(second.value(QStringLiteral("error")).toMap().isEmpty());
        QCOMPARE(client.writes().size(), 2);
        QVERIFY(client.writes().last().toMap().value(QStringLiteral("backup")).toString() != backup);
        QVERIFY(QFileInfo::exists(client.writes().last().toMap().value(QStringLiteral("backup")).toString()));
        answered([&](const QJSValue &callback) { client.undoWrite(client.writes().last().toMap().value(QStringLiteral("id")).toInt(), callback); });
        QCOMPARE(firstSector(m_image), QByteArray(Sector, '\0'));
    }

    // Read-only mode (Settings → Safety) holds in the engine: set before the engine is
    // ready, it reaches it with hello or straight after; Write and Undo are refused there.
    void readOnlyModeHoldsInTheEngine()
    {
        QDir(testBackups()).removeRecursively();
        QByteArray table(Sector, '\0');
        table[510] = char(0x55);
        table[511] = char(0xaa);
        const QByteArray before = firstSector(m_image);
        const QVariantList changes{QVariantMap{{QStringLiteral("offset"), 0},
                                               {QStringLiteral("old"), QString::fromLatin1(before.toBase64())},
                                               {QStringLiteral("new"), QString::fromLatin1(table.toBase64())}}};
        const auto write = [&](EngineClient &client) {
            return answered([&](const QJSValue &callback) {
                client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes}},
                                    QStringLiteral("the partition table"), callback);
            });
        };
        EngineClient client;
        expose(client);
        QSignalSpy changed(&client, &EngineClient::readOnlyChanged);
        const bool saved = client.readOnly();
        client.setReadOnly(true);
        QCOMPARE(changed.size(), saved ? 0 : 1);
        client.setReadOnly(true);  // no news
        QCOMPARE(changed.size(), saved ? 0 : 1);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        const QVariantMap refused = write(client);
        QCOMPARE(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("read_only"));
        QCOMPARE(firstSector(m_image), before);
        QVERIFY(client.writes().isEmpty());

        client.setReadOnly(false);
        const QVariantMap written = write(client);
        QVERIFY(written.value(QStringLiteral("error")).toMap().isEmpty());
        QCOMPARE(firstSector(m_image), table);
        const int id = client.writes().last().toMap().value(QStringLiteral("id")).toInt();

        client.setReadOnly(true);
        const QVariantMap kept = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QCOMPARE(kept.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("read_only"));
        QCOMPARE(firstSector(m_image), table);
        QCOMPARE(client.writes().last().toMap().value(QStringLiteral("undone")).toBool(), false);

        client.setReadOnly(false);
        const QVariantMap undone = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QVERIFY(undone.value(QStringLiteral("error")).toMap().isEmpty());
        QCOMPARE(firstSector(m_image), before);
        client.setReadOnly(saved);
        QDir(testBackups()).removeRecursively();
    }

    // A backup that's gone or isn't Salvor's: nothing is sent to the drive.
    void writesOutlastARestart()
    {
        QDir(testBackups()).removeRecursively();
        QByteArray table(Sector, '\0');
        table[510] = char(0x55);
        table[511] = char(0xaa);
        const QVariantList changes{QVariantMap{{QStringLiteral("offset"), 0},
                                               {QStringLiteral("old"), QString::fromLatin1(firstSector(m_image).toBase64())},
                                               {QStringLiteral("new"), QString::fromLatin1(table.toBase64())}}};
        const QByteArray before = firstSector(m_image);
        QString backup;
        {
            EngineClient client;
            expose(client);
            QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
            QVERIFY(client.writes().isEmpty());
            const QVariantMap written = answered([&](const QJSValue &callback) {
                client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes}},
                                    QStringLiteral("the partition table"), callback);
            });
            QVERIFY(written.value(QStringLiteral("error")).toMap().isEmpty());
            backup = client.writes().last().toMap().value(QStringLiteral("backup")).toString();
        }
        // Salvor started again: the write is still there, and Undo works.
        {
            EngineClient client;
            expose(client);
            QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
            QCOMPARE(client.writes().size(), 1);
            const QVariantMap write = client.writes().first().toMap();
            QCOMPARE(write.value(QStringLiteral("path")).toString(), m_image);
            QCOMPARE(write.value(QStringLiteral("backup")).toString(), backup);
            QCOMPARE(write.value(QStringLiteral("what")).toString(), QStringLiteral("the partition table"));
            QCOMPARE(write.value(QStringLiteral("written")).toInt(), Sector);
            QCOMPARE(write.value(QStringLiteral("undone")).toBool(), false);
            const QVariantMap undone = answered([&](const QJSValue &callback) {
                client.undoWrite(write.value(QStringLiteral("id")).toInt(), callback);
            });
            QVERIFY(undone.value(QStringLiteral("error")).toMap().isEmpty());
            QCOMPARE(firstSector(m_image), before);
        }
        // And again: it stays undone, and a new write and its undo say nothing of the old
        // one (the tab reads a drive again only for an undo just made).
        {
            EngineClient client;
            expose(client);
            QCOMPARE(client.writes().size(), 1);
            QCOMPARE(client.writes().first().toMap().value(QStringLiteral("undone")).toBool(), true);
            QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
            QSignalSpy undoneNow(&client, &EngineClient::writeUndone);
            const QVariantMap written = answered([&](const QJSValue &callback) {
                client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes}},
                                    QStringLiteral("the partition table"), callback);
            });
            QVERIFY(written.value(QStringLiteral("error")).toMap().isEmpty());
            QCOMPARE(undoneNow.size(), 0);
            const int id = client.writes().last().toMap().value(QStringLiteral("id")).toInt();
            const QString newer = client.writes().last().toMap().value(QStringLiteral("backup")).toString();
            answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
            QCOMPARE(undoneNow.size(), 1);
            QCOMPARE(undoneNow.first().at(0).toInt(), id);
            QCOMPARE(firstSector(m_image), before);
            QVERIFY(QFile::remove(newer));
        }
        QVERIFY(QFile::remove(backup));
        {
            EngineClient client;
            QVERIFY(client.writes().isEmpty());
        }
    }

    void undoNeedsItsBackup()
    {
        QDir(testBackups()).removeRecursively();
        EngineClient client;
        expose(client);
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        const QVariantMap unknown = answered([&](const QJSValue &callback) { client.undoWrite(99, callback); });
        QCOMPARE(unknown.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("bad_params"));

        // An MBR entry written by hand, as a change.
        QByteArray table(Sector, '\0');
        table[510] = char(0x55);
        table[511] = char(0xaa);
        const QVariantList changes{QVariantMap{{QStringLiteral("offset"), 0},
                                               {QStringLiteral("old"), QString::fromLatin1(QByteArray(Sector, '\0').toBase64())},
                                               {QStringLiteral("new"), QString::fromLatin1(table.toBase64())}}};
        const QVariantMap written = answered([&](const QJSValue &callback) {
            client.writeChanges({{QStringLiteral("path"), m_image}, {QStringLiteral("changes"), changes}},
                                QStringLiteral("the partition table"), callback);
        });
        QVERIFY(written.value(QStringLiteral("error")).toMap().isEmpty());
        QCOMPARE(firstSector(m_image), table);
        const QVariantMap write = client.writes().first().toMap();
        const QString backup = write.value(QStringLiteral("backup")).toString();
        const int id = write.value(QStringLiteral("id")).toInt();

        QVERIFY(QFile::rename(backup, backup + QStringLiteral(".away")));
        const QVariantMap gone = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QCOMPARE(gone.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("read_failed"));
        QCOMPARE(firstSector(m_image), table);

        QFile other(backup);
        QVERIFY(other.open(QIODevice::WriteOnly) && other.write("{\"changes\": []}\n") > 0);
        other.close();
        const QVariantMap foreign = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QCOMPARE(foreign.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("read_failed"));
        QCOMPARE(firstSector(m_image), table);
        QCOMPARE(client.writes().first().toMap().value(QStringLiteral("undone")).toBool(), false);

        // Undo sends the layout from before the write, kept in the backup: one that isn't
        // a layout is refused by the engine, and nothing is put back.
        QVERIFY(QFile::remove(backup) && QFile::rename(backup + QStringLiteral(".away"), backup));
        QFile real(backup);
        QVERIFY(real.open(QIODevice::ReadOnly));
        QJsonObject kept = QJsonDocument::fromJson(real.readAll()).object();
        real.close();
        kept.insert(QStringLiteral("layout_before"), QJsonArray{QJsonObject{{"number", 0}, {"start", 0}, {"size", 512}}});
        QVERIFY(QFile::rename(backup, backup + QStringLiteral(".away")));
        QFile odd(backup);
        QVERIFY(odd.open(QIODevice::WriteOnly) && odd.write(QJsonDocument(kept).toJson()) > 0);
        odd.close();
        const QVariantMap refused = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QCOMPARE(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("bad_params"));
        QCOMPARE(firstSector(m_image), table);

        QVERIFY(QFile::remove(backup) && QFile::rename(backup + QStringLiteral(".away"), backup));
        const QVariantMap undone = answered([&](const QJSValue &callback) { client.undoWrite(id, callback); });
        QVERIFY(undone.value(QStringLiteral("error")).toMap().isEmpty());
        QCOMPARE(firstSector(m_image), QByteArray(Sector, '\0'));
    }
};

QTEST_GUILESS_MAIN(PartitionsTest)
#include "tst_partitions.moc"
