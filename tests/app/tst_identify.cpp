// SPDX-License-Identifier: GPL-3.0-or-later
// Identify files (Identifier) with the real engine's fidentify: each file told by what's
// inside it, a broken one marked broken, rows that a filter shows, the person's own
// signatures counted, Stop, and the arguments it passes. Also the command Help →
// Command-line tools gives for starting the engine from a terminal.
#include "EngineClient.h"
#include "Identifier.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

// A tiny PNG, whole: signature, IHDR, IDAT, IEND, with their CRCs.
const QByteArray kPng = QByteArray::fromHex(
    "89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c489"
    "0000000b49444154789c6360000200000500017a5eab3f0000000049454e44ae426082");

bool write(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QVariant role(const Identifier &model, int row, Identifier::Role r)
{
    return model.data(model.index(row), r);
}

} // namespace

class IdentifyTest : public QObject
{
    Q_OBJECT

    // Beside the test, on a drive.
    QTemporaryDir m_dir{QDir::currentPath() + QStringLiteral("/identify-XXXXXX")};

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_dir.isValid());
        qputenv("SALVOR_ENGINE", SALVOR_ENGINE_PATH);
        QVERIFY(QDir().mkpath(m_dir.filePath(QStringLiteral("files/deeper"))));
        QVERIFY(write(m_dir.filePath(QStringLiteral("files/picture.dat")), kPng));
        QVERIFY(write(m_dir.filePath(QStringLiteral("files/deeper/cut.png")), kPng.left(40)));
        QVERIFY(write(m_dir.filePath(QStringLiteral("files/notes.txt")), QByteArray("\x01\x02 nothing known \xfe", 18).repeated(4)));
        QVERIFY(write(m_dir.filePath(QStringLiteral("files/mine.bin")), QByteArray("SALVORTEST") + QByteArray(600, '\x07')));
    }

    void argumentsAreFidentifys()
    {
        QCOMPARE(Identifier::arguments({QStringLiteral("/a/b")}, true, false, {QStringLiteral(".jpg"), QStringLiteral(" png"),
                                                                                QStringLiteral("+jpg"), QString()}),
                 (QStringList{QStringLiteral("fidentify"), QStringLiteral("--json"), QStringLiteral("--check"),
                              QStringLiteral("+jpg"), QStringLiteral("+png"), QDir::toNativeSeparators(QStringLiteral("/a/b"))}));
    }

    void eachFileIsToldByItsContents()
    {
        Identifier model;
        QSignalSpy finished(&model, &Identifier::finished);
        model.start({m_dir.filePath(QStringLiteral("files"))}, true, false, {},
                    QStringLiteral("# mine\nsalvortest 0 \"SALVORTEST\"\n"));
        QVERIFY(model.running());
        QVERIFY(finished.wait(30000));
        QCOMPARE(model.outcome(), QStringLiteral("finished"));
        QCOMPARE(model.total(), 4);
        QCOMPARE(model.rowCount(), 4);
        QCOMPARE(model.broken(), 1);
        QCOMPARE(model.unknown(), 1);
        QVERIFY(model.checked());

        // Sorted by name once done.
        QCOMPARE(QDir::fromNativeSeparators(role(model, 0, Identifier::NameRole).toString()), QStringLiteral("deeper/cut.png"));
        QCOMPARE(role(model, 3, Identifier::NameRole).toString(), QStringLiteral("picture.dat"));
        QMap<QString, int> rows;
        for (int i = 0; i < model.rowCount(); ++i)
            rows.insert(QDir::fromNativeSeparators(role(model, i, Identifier::NameRole).toString()), i);
        QCOMPARE(rows.keys(), (QStringList{QStringLiteral("deeper/cut.png"), QStringLiteral("mine.bin"),
                                           QStringLiteral("notes.txt"), QStringLiteral("picture.dat")}));
        const int picture = rows.value(QStringLiteral("picture.dat"));
        QCOMPARE(role(model, picture, Identifier::ExtensionRole).toString(), QStringLiteral("png"));
        QCOMPARE(role(model, picture, Identifier::StateRole).toString(), QStringLiteral("whole"));
        QCOMPARE(role(model, picture, Identifier::SizeRole).toLongLong(), kPng.size());
        const int cut = rows.value(QStringLiteral("deeper/cut.png"));
        QCOMPARE(role(model, cut, Identifier::ExtensionRole).toString(), QStringLiteral("png"));
        QCOMPARE(role(model, cut, Identifier::StateRole).toString(), QStringLiteral("broken"));
        QCOMPARE(role(model, rows.value(QStringLiteral("notes.txt")), Identifier::StateRole).toString(), QStringLiteral("unknown"));
        // The person's own signature made mine.bin known.
        QCOMPARE(role(model, rows.value(QStringLiteral("mine.bin")), Identifier::ExtensionRole).toString(), QStringLiteral("salvortest"));

        // Filters: what wasn't recognised, then every problem.
        model.setFilter(QStringLiteral("unknown"));
        QCOMPARE(model.rowCount(), 1);
        model.setFilter(QStringLiteral("problems"));
        QCOMPARE(model.rowCount(), 2);
        model.setFilter(QStringLiteral("all"));
        QCOMPARE(model.rowCount(), 4);

        const QString report = model.report();
        QVERIFY2(report.contains(QStringLiteral("picture.dat: png file_size=%1\n").arg(kPng.size())), qPrintable(report));
        QVERIFY2(report.contains(QStringLiteral("notes.txt: unknown\n")), qPrintable(report));
        QVERIFY(model.commandLine().startsWith(QStringLiteral("salvor-engine fidentify --json --check ")));

        model.clear();
        QCOMPARE(model.rowCount(), 0);
        QCOMPARE(model.total(), 0);
    }

    // Without the person's signatures mine.bin is unknown: nothing is left behind.
    void signaturesGoWhenThereAreNone()
    {
        Identifier model;
        QSignalSpy finished(&model, &Identifier::finished);
        model.start({m_dir.filePath(QStringLiteral("files/mine.bin"))}, false, false, {});
        QVERIFY(finished.wait(30000));
        QCOMPARE(model.total(), 1);
        QCOMPARE(role(model, 0, Identifier::StateRole).toString(), QStringLiteral("unknown"));
        QCOMPARE(role(model, 0, Identifier::NameRole).toString(), QStringLiteral("mine.bin"));
    }

    void onlyTheTypesAskedFor()
    {
        Identifier model;
        QSignalSpy finished(&model, &Identifier::finished);
        model.start({m_dir.filePath(QStringLiteral("files/picture.dat"))}, false, false, {QStringLiteral("jpg")});
        QVERIFY(finished.wait(30000));
        QCOMPARE(model.unknown(), 1);
    }

    void stopEndsTheRun()
    {
        Identifier model;
        QSignalSpy finished(&model, &Identifier::finished);
        model.start({m_dir.filePath(QStringLiteral("files"))}, true, true, {});
        model.stop();
        QVERIFY(finished.wait(30000));
        QVERIFY(!model.running());
        QVERIFY(model.outcome() == QStringLiteral("stopped") || model.outcome() == QStringLiteral("finished"));
    }

    // The engine's path, quoted only when the shell needs it; an AppImage starts it with
    // --engine (Linux).
    void commandLineIsQuotedForTheShell()
    {
#ifdef Q_OS_WIN
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("C:/Salvor/app-0.1.0/salvor-engine.exe"), {}),
                 QStringLiteral("C:\\Salvor\\app-0.1.0\\salvor-engine.exe"));
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("C:/Program Files/Salvor/app-0.1.0/salvor-engine.exe"),
                                              QStringLiteral("/ignored.AppImage")),
                 QStringLiteral("\"C:\\Program Files\\Salvor\\app-0.1.0\\salvor-engine.exe\""));
#else
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("/usr/lib/salvor/salvor-engine"), {}),
                 QStringLiteral("/usr/lib/salvor/salvor-engine"));
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("/tmp/.mount_x/usr/bin/salvor-engine"),
                                              QStringLiteral("/home/sam/Apps/Salvor-x86_64.AppImage")),
                 QStringLiteral("/home/sam/Apps/Salvor-x86_64.AppImage --engine"));
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("/tmp/.mount_x/usr/bin/salvor-engine"),
                                              QStringLiteral("/home/sam/My Apps/Sam's Salvor.AppImage")),
                 QStringLiteral("'/home/sam/My Apps/Sam'\\''s Salvor.AppImage' --engine"));
        QCOMPARE(EngineClient::commandLineFor(QStringLiteral("/opt/$alvor/salvor-engine"), {}),
                 QStringLiteral("'/opt/$alvor/salvor-engine'"));
#endif
    }
};

QTEST_GUILESS_MAIN(IdentifyTest)
#include "tst_identify.moc"
