// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of a deep scan: EngineClient starts the real salvor-engine, runs a
// scan of an image made here, follows its progress and its end, refuses what the engine
// refuses, and stops a scan that hasn't been numbered yet.
#include "EngineClient.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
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

    void whatTheEngineRefusesLeavesTheList()
    {
        EngineClient client;
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), EngineClient::Ready, 20000);
        QSignalSpy refused(&client, &EngineClient::jobRefused);
        client.startDeepScan(scan(m_small, m_dir.filePath(QStringLiteral("no-such-folder"))));
        QTRY_COMPARE_WITH_TIMEOUT(refused.size(), 1, 20000);
        QCOMPARE(refused.first().at(0).toString(), m_small);
        QVERIFY(!refused.first().at(1).toString().isEmpty());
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
};

QTEST_GUILESS_MAIN(JobsTest)
#include "tst_jobs.moc"
