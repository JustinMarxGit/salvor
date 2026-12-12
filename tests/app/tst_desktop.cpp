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
};

QTEST_GUILESS_MAIN(DesktopTest)
#include "tst_desktop.moc"
