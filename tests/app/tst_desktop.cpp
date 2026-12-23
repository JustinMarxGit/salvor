// SPDX-License-Identifier: GPL-3.0-or-later
// Where recovered files may go (Desktop::folderInfo), and the folder helpers the guided
// recovery makes each search's folder with.
#include "Desktop.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtTest>

class DesktopTest : public QObject
{
    Q_OBJECT

    // Beside the test, on a drive: QTemporaryDir's own default, /tmp, may be in memory.
    static QString onADrive()
    {
        return QDir::currentPath() + QStringLiteral("/folders-XXXXXX");
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void aFolderOnADriveWillDo()
    {
        QTemporaryDir dir(onADrive());
        QVERIFY(dir.isValid());
        if (QStorageInfo(dir.path()).fileSystemType() == "tmpfs")
            QSKIP("the build folder is in memory");
        const QVariantMap info = Desktop().folderInfo(dir.path(), QString());
        QVERIFY(info.value(QStringLiteral("exists")).toBool());
        QVERIFY2(!info.contains(QStringLiteral("problem")), qPrintable(info.value(QStringLiteral("problem")).toString()));
        QVERIFY(info.value(QStringLiteral("free")).toDouble() > 0);
    }

    void aMissingFolderSaysSo()
    {
        QTemporaryDir dir(onADrive());
        const QVariantMap info = Desktop().folderInfo(dir.filePath(QStringLiteral("not there")), QString());
        QVERIFY(!info.value(QStringLiteral("exists")).toBool());
        QVERIFY(!info.value(QStringLiteral("problem")).toString().isEmpty());
    }

    // A folder in memory (tmpfs) goes at the next restart, and a scan can fill memory.
    void aFolderInMemoryIsRefused()
    {
#ifndef Q_OS_LINUX
        QSKIP("tmpfs is a Linux thing");
#else
        const QString shm = QStringLiteral("/dev/shm");
        if (QStorageInfo(shm).fileSystemType() != "tmpfs")
            QSKIP("no tmpfs at /dev/shm");
        const QVariantMap info = Desktop().folderInfo(shm, QString());
        QVERIFY2(info.value(QStringLiteral("problem")).toString().contains(QStringLiteral("memory")),
                 qPrintable(info.value(QStringLiteral("problem")).toString()));
#endif
    }

    // Salvor removes a search's folder with everything in it later (SearchFolders), so
    // files may not be saved inside one.
    void aFolderInsideASearchIsRefused()
    {
        QTemporaryDir dir(onADrive());
        QVERIFY(dir.isValid());
        if (QStorageInfo(dir.path()).fileSystemType() == "tmpfs")
            QSKIP("the build folder is in memory");
        const QString search = dir.filePath(QStringLiteral("Card 2026-12-12 10.00"));
        QVERIFY(QDir().mkpath(search + QStringLiteral("/copies")));
        QFile note(search + QStringLiteral("/search.json"));
        QVERIFY(note.open(QIODevice::WriteOnly));
        note.write(R"({"salvor":"search","source":"/dev/sdz","started":"2026-12-12T08:00:00Z"})");
        note.close();
        for (const QString &folder : {search, search + QStringLiteral("/copies")}) {
            const QString problem = Desktop().folderInfo(folder, QString()).value(QStringLiteral("problem")).toString();
            QVERIFY2(problem.contains(QStringLiteral("Salvor's searches")), qPrintable(folder + QStringLiteral(": ") + problem));
        }
        // Beside it is fine.
        QVERIFY(!Desktop().folderInfo(dir.path(), QString()).contains(QStringLiteral("problem")));
    }

    void foldersAreMadeAndNamed()
    {
        QTemporaryDir dir(onADrive());
        QVERIFY(dir.isValid());
        Desktop desktop;
        const QString base = desktop.joinPath(dir.path(), QStringLiteral("Recovered files"));
        const QString run = desktop.joinPath(base, QStringLiteral("SanDisk Ultra 2026-12-12 14.05"));
        QVERIFY(desktop.makeFolder(run));
        QVERIFY(QFileInfo(run).isDir());
        QVERIFY(desktop.makeFolder(run));
        QCOMPARE(desktop.parentFolder(run), base);
        QCOMPARE(QDir::fromNativeSeparators(desktop.parentFolder(base)), QDir::fromNativeSeparators(dir.path()));
        QVERIFY(!desktop.makeFolder(QString()));
    }

    // photorec.cfg and photorec.sig: read and written whole, as UTF-8; a file that isn't
    // there, or is over 1 MiB, reads as "".
    void smallTextFilesAreReadAndWritten()
    {
        QTemporaryDir dir(onADrive());
        QVERIFY(dir.isValid());
        Desktop desktop;
        const QString path = dir.filePath(QStringLiteral("photorec.sig"));
        const QString text = QStringLiteral("txt 0 \"Grüße\"\nfit 8 \".FIT\"\n");
        QVERIFY(desktop.writeText(path, text));
        QCOMPARE(desktop.readText(path), text);
        QVERIFY(desktop.writeText(path, QStringLiteral("jpg,enable\n")));
        QCOMPARE(desktop.readText(path), QStringLiteral("jpg,enable\n"));
        QCOMPARE(desktop.readText(dir.filePath(QStringLiteral("missing.cfg"))), QString());
        QVERIFY(!desktop.writeText(dir.filePath(QStringLiteral("no/such/folder/photorec.cfg")), text));
        const QString big = dir.filePath(QStringLiteral("big.cfg"));
        QVERIFY(desktop.writeText(big, QString(1024 * 1024 + 1, QLatin1Char('x'))));
        QCOMPARE(desktop.readText(big), QString());
    }

    // "Restart Salvor" asks for a new start once the window has closed; keeping a job
    // going in the closing question takes the wish back. (main() does the starting.)
    void restartIsWantedOnlyWhenAsked()
    {
        Desktop desktop;
        QVERIFY(!Desktop::restartWanted());
        desktop.restartWhenClosed(true);
        QVERIFY(Desktop::restartWanted());
        desktop.restartWhenClosed(false);
        QVERIFY(!Desktop::restartWanted());
    }
};

QTEST_GUILESS_MAIN(DesktopTest)
#include "tst_desktop.moc"
