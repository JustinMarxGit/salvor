// SPDX-License-Identifier: GPL-3.0-or-later
// Fix a video file's rules (app/qml/dialogs/fixvideo.mjs): what fix_video's answers, as
// the engine gives them (tests/engine/test_fixvideo.py), come to in the window. The
// module runs here as it does in the app, in Qt's JavaScript engine.
#include <QJSEngine>
#include <QtTest>

class FixVideoTest : public QObject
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

private slots:
    void initTestCase()
    {
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_FIXVIDEO_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("F"), module);
        m_engine.evaluate(QStringLiteral(R"(
            var crashed = {"result": "completed", "fine": false, "format": "mkv", "duration": 547.033,
                           "duration_before": null, "header": "own", "clusters": 274,
                           "changes": ["duration", "index", "sizes", "cut"],
                           "cut": {"after": 547.033, "bytes": 441}, "skipped": [], "damaged": [],
                           "tracks": [{"number": 1, "type": "video", "codec": "V_MPEG4/ISO/AVC"},
                                      {"number": 2, "type": "audio", "codec": "A_AAC"},
                                      {"number": 3, "type": "audio", "codec": "A_AAC"}],
                           "name": "recording (fixed).mkv", "index": 274};
            var damaged = {"result": "completed", "fine": false, "duration": 12, "duration_before": 3725,
                           "changes": ["damaged", "duration", "index", "sizes", "skipped"],
                           "skipped": [{"from": 7.4, "to": 8.0, "bytes": 5000}],
                           "damaged": [4.0], "tracks": [{"type": "audio"}]};
            var piece = {"result": "completed", "fine": false, "duration": 12, "header": "borrowed",
                         "changes": ["header", "duration", "index", "sizes", "skipped"],
                         "skipped": [{"from": null, "to": 3.0, "bytes": 1000}], "damaged": []};
            var many = {"result": "completed", "fine": false, "duration": 100, "changes": ["skipped", "damaged"],
                        "skipped": [1,2,3,4,5,6,7].map(n => ({"from": n * 10, "to": n * 10 + 2, "bytes": 1})),
                        "damaged": [1,2,3,4,5,6,7,8]};
            var fine = {"result": "completed", "fine": true, "duration": 6, "duration_before": 6, "changes": []};
            var needs = {"result": "failed", "needs": "reference", "message": "The start of this video..."};
            var mp4 = {"result": "failed", "format": "mp4", "message": "This is an MP4 or MOV video."};
            var stopped = {"result": "stopped", "message": "Stopped. Nothing was written."};
        )"));
    }

    void playTime()
    {
        QCOMPARE(js(QStringLiteral("F.playTime(7.9)")), QStringLiteral("\"0:07\""));
        QCOMPARE(js(QStringLiteral("F.playTime(547.033)")), QStringLiteral("\"9:07\""));
        QCOMPARE(js(QStringLiteral("F.playTime(3725)")), QStringLiteral("\"1:02:05\""));
    }

    void outcomeAndTone()
    {
        QCOMPARE(js(QStringLiteral("F.outcome(null)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("[crashed, fine, needs, mp4, stopped].map(F.outcome)")),
                 QStringLiteral("[\"fixed\",\"fine\",\"needs_reference\",\"failed\",\"stopped\"]"));
        // Lost or damaged parts are a warning; a cut end is what a crash leaves, and fine.
        QCOMPARE(js(QStringLiteral("[crashed, damaged, piece, fine, needs, stopped].map(F.tone)")),
                 QStringLiteral("[\"ok\",\"warn\",\"warn\",\"ok\",\"warn\",\"info\"]"));
    }

    void changes()
    {
        QCOMPARE(js(QStringLiteral("F.changes(crashed)")),
                 QStringLiteral("[{\"what\":\"duration\",\"from\":0,\"to\":547.033},{\"what\":\"index\"},{\"what\":\"sizes\"},"
                                "{\"what\":\"cut\",\"at\":547.033}]"));
        // A wrong length is corrected; damage is listed after what was added.
        QCOMPARE(js(QStringLiteral("F.changes(damaged)")),
                 QStringLiteral("[{\"what\":\"duration\",\"from\":3725,\"to\":12},{\"what\":\"index\"},{\"what\":\"sizes\"},"
                                "{\"what\":\"skip\",\"from\":7.4,\"to\":8,\"moment\":false},{\"what\":\"damaged\",\"times\":[4],\"more\":false}]"));
        // A gap inside one second on the clock is a moment, not "between 0:12 and 0:12".
        QCOMPARE(js(QStringLiteral("F.changes({result: 'completed', changes: ['skipped'], skipped: [{from: 12.2, to: 12.9}]})[0].moment")),
                 QStringLiteral("true"));
        // A piece's missing start says where the copy begins.
        QCOMPARE(js(QStringLiteral("F.changes(piece).map(c => c.what)")),
                 QStringLiteral("[\"header\",\"duration\",\"index\",\"sizes\",\"start\"]"));
        QCOMPARE(js(QStringLiteral("F.changes(piece)[4]")), QStringLiteral("{\"what\":\"start\",\"at\":3}"));
        // Five skips at most, then a count; six damaged times at most.
        QCOMPARE(js(QStringLiteral("F.changes(many).map(c => c.what)")),
                 QStringLiteral("[\"skip\",\"skip\",\"skip\",\"skip\",\"skip\",\"more\",\"damaged\"]"));
        QCOMPARE(js(QStringLiteral("F.changes(many)[5].count")), QStringLiteral("2"));
        QCOMPARE(js(QStringLiteral("F.changes(many)[6]")),
                 QStringLiteral("{\"what\":\"damaged\",\"times\":[1,2,3,4,5,6],\"more\":true}"));
        // Nothing to list when nothing was written.
        QCOMPARE(js(QStringLiteral("[fine, needs, stopped, null].map(F.changes)")), QStringLiteral("[[],[],[],[]]"));
    }

    void losses()
    {
        // Parts left out, with a missing start counted as one, and the seconds they came to.
        QCOMPARE(js(QStringLiteral("F.losses(crashed)")), QStringLiteral("{\"parts\":0,\"seconds\":0,\"damaged\":0}"));
        QCOMPARE(js(QStringLiteral("F.losses(piece)")), QStringLiteral("{\"parts\":1,\"seconds\":3,\"damaged\":0}"));
        QCOMPARE(js(QStringLiteral("F.losses(many)")), QStringLiteral("{\"parts\":7,\"seconds\":14,\"damaged\":8}"));
        QCOMPARE(js(QStringLiteral("Math.round(F.losses(damaged).seconds * 10)")), QStringLiteral("6"));
        QCOMPARE(js(QStringLiteral("[fine, needs, null].map(f => F.losses(f).parts)")), QStringLiteral("[0,0,0]"));
    }

    void secondsLeft()
    {
        // From how far the phase has come in the time it has run; unknown for its first 5 s.
        QCOMPARE(js(QStringLiteral("F.secondsLeft(25, 100, 10)")), QStringLiteral("30"));
        QCOMPARE(js(QStringLiteral("[F.secondsLeft(25, 100, 4), F.secondsLeft(0, 100, 10), F.secondsLeft(100, 100, 10), F.secondsLeft(5, 0, 10)]")),
                 QStringLiteral("[-1,-1,-1,-1]"));
    }

    void tracksAndFiles()
    {
        QCOMPARE(js(QStringLiteral("F.trackKinds(crashed)")), QStringLiteral("[\"video\",\"audio\"]"));
        QCOMPARE(js(QStringLiteral("F.trackKinds(null)")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("['a.MP4', 'b.mov', 'c.mkv', 'd.webm', ''].map(F.looksLikeMp4)")),
                 QStringLiteral("[true,true,false,false,false]"));
        // The copy goes beside the video unless a folder is chosen.
        QCOMPARE(js(QStringLiteral("F.destinationFor('/home/me/Videos/rec.mkv', '')")), QStringLiteral("\"/home/me/Videos\""));
        QCOMPARE(js(QStringLiteral("F.destinationFor('C:\\\\Videos\\\\rec.mkv', '')")), QStringLiteral("\"C:\\\\Videos\""));
        QCOMPARE(js(QStringLiteral("F.destinationFor('/rec.mkv', '')")), QStringLiteral("\"/\""));
        QCOMPARE(js(QStringLiteral("F.destinationFor('/home/me/rec.mkv', '/mnt/usb')")), QStringLiteral("\"/mnt/usb\""));
        QCOMPARE(js(QStringLiteral("F.destinationFor('', '')")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("F.params('/v.mkv', '/out', '')")), QStringLiteral("{\"file\":\"/v.mkv\",\"destination\":\"/out\"}"));
        QCOMPARE(js(QStringLiteral("F.params('/v.mkv', '/out', '/w.mkv')")),
                 QStringLiteral("{\"file\":\"/v.mkv\",\"destination\":\"/out\",\"reference\":\"/w.mkv\"}"));
    }
};

QTEST_GUILESS_MAIN(FixVideoTest)
#include "tst_fixvideo.moc"
