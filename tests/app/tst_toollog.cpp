// SPDX-License-Identifier: GPL-3.0-or-later
// testdisk.log (src/ToolLog.h): Settings → Logging's choice, as for photorec.log.
#include "ToolLog.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

namespace {

QString readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(file.readAll()) : QString();
}

bool writeAll(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

} // namespace

class ToolLogTest : public QObject
{
    Q_OBJECT

private slots:
    void appendAddsAfterWhatWasThere()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("backups/testdisk.log"));
        QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("backups"))));
        QVERIFY(writeAll(path, "an earlier session\n"));
        ToolLog log(path);
        log.write(QStringLiteral("info"), QStringLiteral("Partition table type (auto): Intel"), QStringLiteral("append"), false, QStringLiteral("HEADING"));
        log.write(QStringLiteral("warning"), QStringLiteral("Bad relative sector."), QStringLiteral("append"), false, QStringLiteral("HEADING"));
        QCOMPARE(readAll(path), QStringLiteral("an earlier session\n\nHEADING\nPartition table type (auto): Intel\nBad relative sector.\n"));
    }

    void createStartsAgainOnceASession()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("testdisk.log"));
        QVERIFY(writeAll(path, "an earlier session\n"));
        {
            ToolLog log(path);
            log.write(QStringLiteral("info"), QStringLiteral("one"), QStringLiteral("create"), false, QStringLiteral("HEADING"));
            log.write(QStringLiteral("info"), QStringLiteral("two"), QStringLiteral("create"), false, QStringLiteral("HEADING"));
        }
        QCOMPARE(readAll(path), QStringLiteral("HEADING\none\ntwo\n"));
        // The next session starts it again.
        ToolLog next(path);
        next.write(QStringLiteral("info"), QStringLiteral("three"), QStringLiteral("create"), false, QStringLiteral("NEXT"));
        QCOMPARE(readAll(path), QStringLiteral("NEXT\nthree\n"));
    }

    void noneKeepsNothing()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("testdisk.log"));
        ToolLog log(path);
        log.write(QStringLiteral("error"), QStringLiteral("lost"), QStringLiteral("none"), true, QStringLiteral("HEADING"));
        QVERIFY(!QFile::exists(path));
        // Turned back on in the same session: the log starts then.
        log.write(QStringLiteral("info"), QStringLiteral("kept"), QStringLiteral("append"), false, QStringLiteral("HEADING"));
        QCOMPARE(readAll(path), QStringLiteral("HEADING\nkept\n"));
    }

    void debugLinesOnlyWithDebugDetail()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("testdisk.log"));
        ToolLog log(path);
        log.write(QStringLiteral("debug"), QStringLiteral("hidden"), QStringLiteral("append"), false, QStringLiteral("H"));
        log.write(QStringLiteral("info"), QStringLiteral("shown"), QStringLiteral("append"), false, QStringLiteral("H"));
        log.write(QStringLiteral("debug"), QStringLiteral("detail"), QStringLiteral("append"), true, QStringLiteral("H"));
        QCOMPARE(readAll(path), QStringLiteral("H\nshown\ndetail\n"));
    }

    void heading()
    {
        const QDateTime when(QDate(2026, 12, 25), QTime(9, 5, 7));
        QCOMPARE(ToolLog::heading(when, QStringLiteral("0.1.0"), QStringLiteral("7.3-WIP")),
                 QStringLiteral("2026-12-25 09:05:07 Salvor 0.1.0, TestDisk 7.3-WIP"));
        QCOMPARE(ToolLog::heading(when, QStringLiteral("0.1.0"), QString()), QStringLiteral("2026-12-25 09:05:07 Salvor 0.1.0"));
        QCOMPARE(ToolLog::heading(when, QString(), QStringLiteral("7.3-WIP")), QStringLiteral("2026-12-25 09:05:07 Salvor, TestDisk 7.3-WIP"));
    }
};

QTEST_GUILESS_MAIN(ToolLogTest)
#include "tst_toollog.moc"
