// SPDX-License-Identifier: GPL-3.0-or-later
// Settings come back after a restart: written by one AppSettings, read from the file by
// another, as a new copy of Salvor would read it.
#include "AppSettings.h"

#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

class SettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void keptAfterRestart()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString written = dir.filePath(QStringLiteral("written.ini"));
        {
            AppSettings settings(std::make_unique<QSettings>(written, QSettings::IniFormat));
            settings.setTheme(QStringLiteral("dark"));
            settings.setLanguage(QStringLiteral("pt_BR"));
            settings.setStartScreen(QStringLiteral("drives"));
            settings.setExpertMode(true);
            settings.setDebugLog(true);
            settings.addRecentImage(QStringLiteral("/tmp/card.img"));
            settings.setSaveFolder(QStringLiteral("/media/me/Backup/Recovered"));
            settings.setSaveAlways(true);
            settings.setSearchPlaces({QStringLiteral("/media/me/Backup/Searches")});
            settings.setScanFormats(QStringLiteral("jpg,enable\nmkv,disable\n"));
            settings.setScanParanoid(2);
            settings.setScanKeepCorrupted(true);
            settings.setScanLowMemory(true);
            settings.setSignatures(QStringLiteral("# mine\nfit 8 \".FIT\"\n"));
            settings.setScanNotes(QStringLiteral("[{\"folder\":\"/media/me/Backup/Recovered\"}]"));
            settings.setToolLog(QStringLiteral("create"));
            settings.setToolLogName(QStringLiteral("card.log"));
            settings.setDiskTables(QStringLiteral("{\"image\\t/tmp/card.img\":\"none\"}"));
        }
        // A copy under another name, so nothing is served from the first file's cache:
        // what comes back is what the file holds.
        const QString restarted = dir.filePath(QStringLiteral("restarted.ini"));
        QVERIFY(QFile::copy(written, restarted));
        AppSettings settings(std::make_unique<QSettings>(restarted, QSettings::IniFormat));
        QCOMPARE(settings.theme(), QStringLiteral("dark"));
        QCOMPARE(settings.language(), QStringLiteral("pt_BR"));
        QCOMPARE(settings.startScreen(), QStringLiteral("drives"));
        QVERIFY(settings.expertMode());
        QVERIFY(settings.debugLog());
        QCOMPARE(settings.recentImages(), QStringList{QStringLiteral("/tmp/card.img")});
        QCOMPARE(settings.saveFolder(), QStringLiteral("/media/me/Backup/Recovered"));
        QVERIFY(settings.saveAlways());
        QCOMPARE(settings.searchPlaces(), QStringList{QStringLiteral("/media/me/Backup/Searches")});
        QCOMPARE(settings.scanFormats(), QStringLiteral("jpg,enable\nmkv,disable\n"));
        QCOMPARE(settings.scanParanoid(), 2);
        QVERIFY(settings.scanKeepCorrupted());
        QVERIFY(settings.scanLowMemory());
        QCOMPARE(settings.signatures(), QStringLiteral("# mine\nfit 8 \".FIT\"\n"));
        QCOMPARE(settings.scanNotes(), QStringLiteral("[{\"folder\":\"/media/me/Backup/Recovered\"}]"));
        QCOMPARE(settings.toolLog(), QStringLiteral("create"));
        QCOMPARE(settings.toolLogName(), QStringLiteral("card.log"));
        QCOMPARE(settings.diskTables(), QStringLiteral("{\"image\\t/tmp/card.img\":\"none\"}"));
        settings.setDebugLog(false);
    }

    // Settings → Deep scan's Checks: PhotoRec's usual (checks on, nothing else) until
    // changed, and only the three levels there are.
    void scanChecks()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppSettings settings(std::make_unique<QSettings>(dir.filePath(QStringLiteral("s.ini")), QSettings::IniFormat));
        QCOMPARE(settings.scanParanoid(), 1);
        QVERIFY(!settings.scanKeepCorrupted());
        QVERIFY(!settings.scanLowMemory());
        settings.setScanParanoid(0);
        QCOMPARE(settings.scanParanoid(), 0);
        settings.setScanParanoid(3);
        settings.setScanParanoid(-1);
        QCOMPARE(settings.scanParanoid(), 0);
    }

    // Settings → General → Language: a code as translation files name them, or "" for
    // the system's language; nothing else is kept.
    void language()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppSettings settings(std::make_unique<QSettings>(dir.filePath(QStringLiteral("s.ini")), QSettings::IniFormat));
        QCOMPARE(settings.language(), QString());
        settings.setLanguage(QStringLiteral("de"));
        QCOMPARE(settings.language(), QStringLiteral("de"));
        for (const char *bad : {"../de", "de-DE", "DE", "german", "de_de", "d"}) {
            settings.setLanguage(QString::fromLatin1(bad));
            QCOMPARE(settings.language(), QStringLiteral("de"));
        }
        settings.setLanguage(QString());
        QCOMPARE(settings.language(), QString());
    }

    // Settings → Logging: PhotoRec's log is added to unless chosen otherwise, under a
    // name that's only ever a .log file's name.
    void logSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppSettings settings(std::make_unique<QSettings>(dir.filePath(QStringLiteral("log.ini")), QSettings::IniFormat));
        QCOMPARE(settings.toolLog(), QStringLiteral("append"));
        QCOMPARE(settings.toolLogName(), QStringLiteral("photorec.log"));
        settings.setToolLog(QStringLiteral("keep"));
        QCOMPARE(settings.toolLog(), QStringLiteral("append"));
        settings.setToolLog(QStringLiteral("none"));
        QCOMPARE(settings.toolLog(), QStringLiteral("none"));
        for (const QString &good : {QStringLiteral("card 2026-12-13.log"), QStringLiteral("x.log"),
                                    QStringLiteral("é.log")})
            QVERIFY2(AppSettings::goodLogName(good), qPrintable(good));
        for (const QString &bad : {QString(), QStringLiteral(".log"), QStringLiteral(".hidden.log"),
                                   QStringLiteral("notes.txt"), QStringLiteral("../up.log"), QStringLiteral("a/b.log"),
                                   QStringLiteral("a\\b.log"), QStringLiteral("c:x.log"), QStringLiteral("what?.log"),
                                   QStringLiteral("tab\t.log"), QString(97, QLatin1Char('x')) + QStringLiteral(".log")})
            QVERIFY2(!AppSettings::goodLogName(bad), qPrintable(bad));
        settings.setToolLogName(QStringLiteral("a/b.log"));
        QCOMPARE(settings.toolLogName(), QStringLiteral("photorec.log"));
        settings.setToolLogName(QStringLiteral("mine.log"));
        QCOMPARE(settings.toolLogName(), QStringLiteral("mine.log"));
    }

    // A screenshot run (SALVOR_SCREENSHOT) reads the usual settings but changes nothing in
    // them: a development aid such as SALVOR_DEV_DEEPSCAN_FOLDER mustn't become someone's
    // recovery folder.
    void screenshotRunsLeaveSettingsAlone()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("SalvorTest"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_settings"));
        const QString folder = QStringLiteral("/a/folder/from/a/screenshot");
        {
            AppSettings usual;
            usual.setRecoveryFolder(QStringLiteral("/home/me/Recovered files"));
        }
        qputenv("SALVOR_SCREENSHOT", "shot.png");
        {
            AppSettings screenshot;
            QCOMPARE(screenshot.recoveryFolder(), QStringLiteral("/home/me/Recovered files"));
            screenshot.setRecoveryFolder(folder);
            QCOMPARE(screenshot.recoveryFolder(), folder);
            // The updater opens the settings in the same run, and sees the same values.
            AppSettings updater;
            QCOMPARE(updater.recoveryFolder(), folder);
        }
        qunsetenv("SALVOR_SCREENSHOT");
        AppSettings usual;
        QCOMPARE(usual.recoveryFolder(), QStringLiteral("/home/me/Recovered files"));
        usual.setRecoveryFolder(QString());
    }

    // What 0.1.0-test.3 and earlier saved under "general" is read as "General", so it
    // isn't lost.
    void earlierCopiesSettingsRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(QStringLiteral("old.ini"));
        {
            QFile old(file);
            QVERIFY(old.open(QIODevice::WriteOnly));
            old.write("[%General]\nstartScreen=drives\ntheme=light\n\n[%General]\nexpertMode=true\n");
        }
        AppSettings settings(std::make_unique<QSettings>(file, QSettings::IniFormat));
        QCOMPARE(settings.theme(), QStringLiteral("light"));
        QCOMPARE(settings.startScreen(), QStringLiteral("drives"));
        QVERIFY(settings.expertMode());
    }
};

QTEST_GUILESS_MAIN(SettingsTest)
#include "tst_settings.moc"
