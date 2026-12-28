// SPDX-License-Identifier: GPL-3.0-or-later
// Settings → About → Licences: the texts built in are there, a bundle's own are listed
// after them, and only a listed file is read.
#include "Licences.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

class LicencesTest : public QObject
{
    Q_OBJECT

private:
    static void put(const QString &path, const QByteArray &data)
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).path()));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(data), data.size());
    }

private slots:
    void builtIn_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("words");
        QTest::newRow("Salvor") << "Salvor" << "Version 3, 29 June 2007";
        QTest::newRow("TestDisk") << "TestDisk, PhotoRec" << "Version 2, June 1991";
        QTest::newRow("cJSON") << "cJSON" << "Dave Gamble";
        QTest::newRow("IBM Plex") << "IBM Plex" << "SIL OPEN FONT LICENSE";
    }
    void builtIn()
    {
        QFETCH(QString, name);
        QFETCH(QString, words);
        const Licences licences;
        QCOMPARE(licences.entries().size(), 4); // the test's own folder has no bundle
        for (const QVariant &e : licences.entries()) {
            if (e.toMap().value("name") == name) {
                QVERIFY(licences.text(e.toMap().value("file").toString()).contains(words, Qt::CaseInsensitive));
                return;
            }
        }
        QFAIL("not listed");
    }

    void onlyWhatIsListed()
    {
        QVERIFY(Licences().text(QCoreApplication::applicationFilePath()).isEmpty());
    }

    void aBundlesOwn_data()
    {
        QTest::addColumn<QString>("app");
        QTest::addColumn<QString>("licences");
        QTest::newRow("AppImage") << "usr/bin" << "usr/share/licenses/salvor";
        QTest::newRow("Windows") << "app-1.0.0" << "app-1.0.0/licences";
    }
    void aBundlesOwn()
    {
        QFETCH(QString, app);
        QFETCH(QString, licences);
        const QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath(app));
        QCOMPARE(Licences::bundledFolder(dir.filePath(app)), QString());
        put(dir.filePath(licences + "/licences.json"),
            R"({"components": [{"name": "Qt", "version": "6.11.3", "licence": "LGPL-3.0-only", "file": "Qt.txt"}],
                "texts": [{"name": "LGPL-3.0-only", "file": "texts/LGPL-3.0-only.txt"}]})");
        const QString folder = Licences::bundledFolder(dir.filePath(app));
        QCOMPARE(folder, QDir::cleanPath(dir.filePath(licences)));
        const QVariantList all = Licences::list(folder);
        QCOMPARE(all.size(), 6);
        QCOMPARE(all.at(4).toMap().value("name").toString(), QStringLiteral("Qt"));
        QCOMPARE(all.at(4).toMap().value("group").toString(), QStringLiteral("bundled"));
        QCOMPARE(all.at(4).toMap().value("file").toString(), folder + "/Qt.txt");
        QCOMPARE(all.at(5).toMap().value("group").toString(), QStringLiteral("texts"));
    }
};

QTEST_GUILESS_MAIN(LicencesTest)
#include "tst_licences.moc"
