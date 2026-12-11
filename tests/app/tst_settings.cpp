// SPDX-License-Identifier: GPL-3.0-or-later
// Settings come back after a restart: written by one AppSettings, read from the file by
// another, as a new copy of Salvor would read it.
#include "AppSettings.h"

#include <QFile>
#include <QSettings>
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
            settings.setStartScreen(QStringLiteral("drives"));
            settings.setExpertMode(true);
            settings.setDebugLog(true);
            settings.addRecentImage(QStringLiteral("/tmp/card.img"));
        }
        // A copy under another name, so nothing is served from the first file's cache:
        // what comes back is what the file holds.
        const QString restarted = dir.filePath(QStringLiteral("restarted.ini"));
        QVERIFY(QFile::copy(written, restarted));
        AppSettings settings(std::make_unique<QSettings>(restarted, QSettings::IniFormat));
        QCOMPARE(settings.theme(), QStringLiteral("dark"));
        QCOMPARE(settings.startScreen(), QStringLiteral("drives"));
        QVERIFY(settings.expertMode());
        QVERIFY(settings.debugLog());
        QCOMPARE(settings.recentImages(), QStringList{QStringLiteral("/tmp/card.img")});
        settings.setDebugLog(false);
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
