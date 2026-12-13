// SPDX-License-Identifier: GPL-3.0-or-later
// PhotoRec's own files as the Deep scan tab reads and writes them
// (app/qml/pages/photorec.mjs): photorec.cfg comes back as it went out, duplicate
// extensions included, and reads as PhotoRec reads it; photorec.sig lines are taken
// only when PhotoRec would read them as meant. The module runs here as it does in the
// app, in Qt's JavaScript engine.
#include <QElapsedTimer>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QtTest>

class PhotoRecFilesTest : public QObject
{
    Q_OBJECT

    QJSEngine m_engine;

    QString js(const QString &expression)
    {
        const QJSValue value = m_engine.evaluate(QStringLiteral("JSON.stringify(%1)").arg(expression));
        if (value.isError())
            return QStringLiteral("error: ") + value.toString();
        return value.toString();
    }
    // A signature line's problem code, or "ok".
    QString lineCode(const QString &line)
    {
        m_engine.globalObject().setProperty(QStringLiteral("line"), line);
        const QJSValue value = m_engine.evaluate(QStringLiteral("(r => r === null ? 'ok' : r.code)(F.checkLine(line))"));
        return value.isError() ? QStringLiteral("error: ") + value.toString() : value.toString();
    }

private slots:
    void initTestCase()
    {
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_PHOTOREC_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("F"), module);
        // As list_formats gives them, with two formats sharing "fat" as PhotoRec's do.
        m_engine.evaluate(QStringLiteral(R"(var formats = [
            {"index": 0, "extension": "jpg", "default": true},
            {"index": 1, "extension": "fat", "default": false},
            {"index": 2, "extension": "png", "default": true},
            {"index": 3, "extension": "fat", "default": true},
            {"index": 4, "extension": "custom", "default": true}];)"));
    }

    void cfgIsPhotoRecsOwnLayout()
    {
        QCOMPARE(js(QStringLiteral("F.cfgText(formats, {0: true, 3: true})")),
                 QStringLiteral(R"("jpg,enable\nfat,disable\npng,disable\nfat,enable\ncustom,disable\n")"));
    }

    // Salvor's own file: every line in order, so each "fat" keeps its own setting.
    void cfgComesBackAsItWentOut()
    {
        for (const QString &chosen : {QStringLiteral("{}"), QStringLiteral("{1: true}"), QStringLiteral("{3: true, 4: true}"),
                                      QStringLiteral("{0: true, 1: true, 2: true, 3: true, 4: true}")}) {
            QCOMPARE(js(QStringLiteral("Object.keys(F.applyCfg(formats, F.cfgText(formats, %1)).chosen).map(Number).sort()").arg(chosen)),
                     js(QStringLiteral("Object.keys(%1).map(Number).sort()").arg(chosen)));
        }
        QCOMPARE(js(QStringLiteral("F.applyCfg(formats, F.cfgText(formats, {})).named")), QStringLiteral("5"));
    }

    // A file written by hand or by PhotoRec from another version: PhotoRec's usual
    // choice, changed by each line it knows; one "fat" line sets both; Windows line
    // ends, unknown types and notes are passed over.
    void cfgReadsAsPhotoRecReadsIt()
    {
        QCOMPARE(js(QStringLiteral(R"(F.applyCfg(formats, "png,disable\r\nfat,enable\nmkv,enable\n# note\n"))")),
                 QStringLiteral(R"({"chosen":{"0":true,"1":true,"3":true,"4":true},"named":2})"));
        QCOMPARE(js(QStringLiteral(R"(F.applyCfg(formats, "fat,enable\nfat,disable\n").chosen)")),
                 QStringLiteral(R"({"0":true,"1":true,"2":true,"4":true})"));
        QCOMPARE(js(QStringLiteral(R"(F.applyCfg(formats, "nothing here").named)")), QStringLiteral("0"));
    }

    // The engine's own list: PhotoRec's usual choice written out reads back the same, and
    // so does one with every other format, duplicates and all.
    void cfgWithEveryFormat()
    {
#ifndef SALVOR_ENGINE_PATH
        QSKIP("built without the engine");
#else
        QProcess engine;
        engine.start(QStringLiteral(SALVOR_ENGINE_PATH), {QStringLiteral("serve")});
        QVERIFY2(engine.waitForStarted(10000), qPrintable(engine.errorString()));
        engine.write("{\"id\":1,\"method\":\"hello\",\"params\":{\"protocol\":1}}\n"
                     "{\"id\":2,\"method\":\"list_formats\"}\n");
        QJsonArray list;
        QByteArray buffer;
        QElapsedTimer timer;
        timer.start();
        while (list.isEmpty() && timer.elapsed() < 20000) {
            engine.waitForReadyRead(1000);
            buffer += engine.readAllStandardOutput();
            qsizetype end;
            while ((end = buffer.indexOf('\n')) >= 0) {
                const QJsonObject message = QJsonDocument::fromJson(buffer.left(end)).object();
                buffer.remove(0, end + 1);
                if (message.value(QStringLiteral("id")).toInt() == 2)
                    list = message.value(QStringLiteral("result")).toObject().value(QStringLiteral("formats")).toArray();
            }
        }
        engine.closeWriteChannel();
        engine.waitForFinished(10000);
        QVERIFY(list.size() > 300);
        m_engine.evaluate(QStringLiteral("var all = %1;").arg(QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact))));
        QCOMPARE(js(QStringLiteral("new Set(all.map(f => f.extension)).size < all.length")), QStringLiteral("true"));
        const QString usual = QStringLiteral("all.filter(f => f.default).reduce((c, f) => (c[f.index] = true, c), {})");
        QCOMPARE(js(QStringLiteral("Object.keys(F.applyCfg(all, F.cfgText(all, %1)).chosen).length").arg(usual)),
                 js(QStringLiteral("all.filter(f => f.default).length")));
        const QString odd = QStringLiteral("all.filter((f, i) => i % 2 === 1).reduce((c, f) => (c[f.index] = true, c), {})");
        QCOMPARE(js(QStringLiteral("Object.keys(F.applyCfg(all, F.cfgText(all, %1)).chosen).map(Number).sort((a, b) => a - b)").arg(odd)),
                 js(QStringLiteral("Object.keys(%1).map(Number).sort((a, b) => a - b)").arg(odd)));
#endif
    }

    void signatureLinesPhotoRecTakes_data()
    {
        QTest::addColumn<QString>("line");
        QTest::newRow("hex") << QStringLiteral("rm 0 0x2e524d46");
        QTest::newRow("text") << QStringLiteral("txt 0 \"-----BEGIN\"");
        QTest::newRow("offset") << QStringLiteral("fit 8 \".FIT\"");
        QTest::newRow("hex offset") << QStringLiteral("dat 0x10 0xffd8");
        QTest::newRow("mixed") << QStringLiteral("sav 0 \"SAVE\", 0x00 'x' '\\n'");
        QTest::newRow("escapes") << QStringLiteral("abc 0 \"a\\\"b\\\\c\\0\"");
        QTest::newRow("tabs") << QStringLiteral("abc\t0\t0x41");
        QTest::newRow("unicode") << QStringLiteral("ru 0 \"Привет\"");
        QTest::newRow("last byte") << QStringLiteral("end 65534 0x41");
        QTest::newRow("longest") << QStringLiteral("big 0 0x%1").arg(QStringLiteral("ab").repeated(4095));
    }
    void signatureLinesPhotoRecTakes()
    {
        QFETCH(QString, line);
        QCOMPARE(lineCode(line), QStringLiteral("ok"));
    }

    void signatureLinesRefused_data()
    {
        QTest::addColumn<QString>("line");
        QTest::addColumn<QString>("code");
        QTest::newRow("leading space") << QStringLiteral(" txt 0 \"a\"") << QStringLiteral("leading-space");
        QTest::newRow("only an extension") << QStringLiteral("txt") << QStringLiteral("incomplete");
        QTest::newRow("path in extension") << QStringLiteral("../x 0 \"a\"") << QStringLiteral("bad-extension");
        QTest::newRow("no offset") << QStringLiteral("txt \"a\"") << QStringLiteral("bad-offset");
        QTest::newRow("offset too big") << QStringLiteral("txt 65536 \"a\"") << QStringLiteral("offset-too-big");
        QTest::newRow("two letters in quotes") << QStringLiteral("txt 0 'ab'") << QStringLiteral("bad-quote-char");
        QTest::newRow("unclosed") << QStringLiteral("txt 0 \"abc") << QStringLiteral("unclosed-text");
        QTest::newRow("odd hex") << QStringLiteral("txt 0 0x414") << QStringLiteral("odd-hex");
        QTest::newRow("bare word") << QStringLiteral("txt 0 abc") << QStringLiteral("bad-token");
        QTest::newRow("note mid-line") << QStringLiteral("txt 0 0x41 # a note") << QStringLiteral("bad-token");
        QTest::newRow("no bytes") << QStringLiteral("txt 0") << QStringLiteral("empty");
        QTest::newRow("empty text") << QStringLiteral("txt 0 \"\"") << QStringLiteral("empty");
        QTest::newRow("too long") << QStringLiteral("big 0 0x%1").arg(QStringLiteral("ab").repeated(4096)) << QStringLiteral("too-long");
        QTest::newRow("past the end") << QStringLiteral("end 65535 0x41") << QStringLiteral("too-far");
    }
    void signatureLinesRefused()
    {
        QFETCH(QString, line);
        QFETCH(QString, code);
        QCOMPARE(lineCode(line), code);
    }

    // Notes, blank lines and trailing spaces never reach the engine; problems keep their
    // line numbers.
    void signaturesAreCleanedForTheEngine()
    {
        m_engine.globalObject().setProperty(QStringLiteral("text"),
            QStringLiteral("# mine\r\n\nfit 8 \".FIT\"  \r\nbad line\n   \ntxt 0 0x41\n"));
        // As JSON: the clean text is fit 8 ".FIT" and txt 0 0x41, a line each.
        const QString expected = QStringLiteral("{\"count\":2,\"problems\":[{\"line\":4,\"code\":\"bad-offset\",\"arg\":\"\"}],"
                                                "\"clean\":\"fit 8 \\\".FIT\\\"\\ntxt 0 0x41\\n\"}");
        QCOMPARE(js(QStringLiteral("F.checkSignatures(text)")), expected);
        QCOMPARE(js(QStringLiteral("F.checkSignatures('')")), QStringLiteral(R"({"count":0,"problems":[],"clean":""})"));
        // More than the engine takes.
        QCOMPARE(js(QStringLiteral("F.checkSignatures(('big 0 0x' + 'ab'.repeat(4000) + '\\n').repeat(9)).problems")),
                 QStringLiteral(R"([{"line":0,"code":"too-much","arg":""}])"));
    }
};

QTEST_GUILESS_MAIN(PhotoRecFilesTest)
#include "tst_photorecfiles.moc"
