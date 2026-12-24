// SPDX-License-Identifier: GPL-3.0-or-later
// Settings → General → Language: which translation is used, and that English's plural
// file and a translation that hasn't caught up work together.
#include "Languages.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QString translate(const char *context, const char *text, int n = -1)
{
    return QCoreApplication::translate(context, text, nullptr, n);
}
} // namespace

class LanguagesTest : public QObject
{
    Q_OBJECT

private slots:
    void resolve_data()
    {
        QTest::addColumn<QString>("choice");
        QTest::addColumn<QStringList>("wanted");
        QTest::addColumn<QStringList>("have");
        QTest::addColumn<QString>("used");
        const QStringList en{QStringLiteral("en")};
        QTest::newRow("system in English") << QString() << QStringList{"en-ZA", "en"} << en << "en";
        QTest::newRow("system with no translation") << QString() << QStringList{"af-ZA", "af"} << en << "en";
        QTest::newRow("system, its second language") << QString() << QStringList{"af-ZA", "de-DE"}
                                                     << QStringList{"en", "de"} << "de";
        QTest::newRow("language and region") << QString() << QStringList{"pt-BR"} << QStringList{"en", "pt_BR"}
                                             << "pt_BR";
        QTest::newRow("language alone") << QString() << QStringList{"de-AT"} << QStringList{"en", "de"} << "de";
        QTest::newRow("not another region") << QString() << QStringList{"pt-PT", "pt"} << QStringList{"en", "pt_BR"}
                                            << "en";
        QTest::newRow("chosen") << QStringLiteral("de") << QStringList{"fr-FR"} << QStringList{"en", "de"} << "de";
        QTest::newRow("chosen, gone since") << QStringLiteral("de") << QStringList{"en"} << en << "en";
        QTest::newRow("system says nothing") << QString() << QStringList{} << en << "en";
    }
    void resolve()
    {
        QFETCH(QString, choice);
        QFETCH(QStringList, wanted);
        QFETCH(QStringList, have);
        QFETCH(QString, used);
        QCOMPARE(Languages::resolve(choice, wanted, have), used);
    }

    void available()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char *name : {"salvor_de.qm", "salvor_pt_BR.qm", "salvor_en.qm", "other_fr.qm", "salvor_x.qm",
                                 "salvor_de.ts"}) {
            QFile file(dir.filePath(QString::fromLatin1(name)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QCOMPARE(Languages::available(dir.path()), (QStringList{"en", "de", "pt_BR"}));
        // English is there even without its file.
        QCOMPARE(Languages::available(dir.filePath(QStringLiteral("none"))), QStringList{"en"});
    }

    void names()
    {
        QCOMPARE(Languages::nativeName(QStringLiteral("en")), QStringLiteral("English"));
        QCOMPARE(Languages::nativeName(QStringLiteral("de")), QStringLiteral("Deutsch"));
        QCOMPARE(Languages::nativeName(QStringLiteral("pt_BR")), QStringLiteral("Português (Brasil)"));
    }

    // English's plural file: "1 file", "2 files", and the sentences that change for one.
    void englishPlurals()
    {
        QCOMPARE(Languages::install(QStringLiteral("en"), QStringLiteral(SALVOR_TEST_QM_DIR)), QStringLiteral("en"));
        QCOMPARE(translate("FilesTab", "%1 files", 1), QStringLiteral("%1 file"));
        QCOMPARE(translate("FilesTab", "%1 files", 2), QStringLiteral("%1 files"));
        QCOMPARE(translate("FilesTab", "%1 files", 0), QStringLiteral("%1 files"));
        QCOMPARE(translate("FixVideoDialog", "%n more damaged parts were passed over in the same way.", 1),
                 QStringLiteral("One more damaged part was passed over in the same way."));
        QCOMPARE(translate("FixVideoDialog", "%n more damaged parts were passed over in the same way.", 3),
                 QStringLiteral("3 more damaged parts were passed over in the same way."));
        QCOMPARE(translate("Updater", "its window didn't open within %n seconds", 1),
                 QStringLiteral("its window didn't open within 1 second"));
        // Words that don't change with a number aren't in it.
        QCOMPARE(translate("SettingsDialog", "Language"), QStringLiteral("Language"));
    }

    // A translation that has two messages so far: they're German, the rest English,
    // plurals included; choosing English again takes the German out.
    void translationOverEnglish()
    {
        const QString folder = QStringLiteral(SALVOR_TEST_QM_DIR);
        QCOMPARE(Languages::install(QStringLiteral("de"), folder), QStringLiteral("de"));
        QCOMPARE(translate("SettingsDialog", "Language"), QStringLiteral("Sprache"));
        QCOMPARE(translate("FilesTab", "%1 files", 1), QStringLiteral("%1 Datei"));
        QCOMPARE(translate("FilesTab", "%1 files", 5), QStringLiteral("%1 Dateien"));
        QCOMPARE(translate("FilesTab", "%1 folders", 1), QStringLiteral("%1 folder"));
        QCOMPARE(translate("SettingsDialog", "Theme"), QStringLiteral("Theme"));

        QCOMPARE(Languages::install(QStringLiteral("en"), folder), QStringLiteral("en"));
        QCOMPARE(translate("SettingsDialog", "Language"), QStringLiteral("Language"));
        QCOMPARE(translate("FilesTab", "%1 files", 1), QStringLiteral("%1 file"));

        // A language whose file has gone: English.
        QCOMPARE(Languages::install(QStringLiteral("fr"), folder), QStringLiteral("en"));
        QCOMPARE(translate("FilesTab", "%1 files", 1), QStringLiteral("%1 file"));
    }
};

QTEST_GUILESS_MAIN(LanguagesTest)
#include "tst_languages.moc"
