// SPDX-License-Identifier: GPL-3.0-or-later
// The Create image tab's rules (app/qml/pages/image.mjs): the file name it offers, what a
// file already at the chosen place means, and the speed and time left of a running
// image. The module runs here as it does in the app, in Qt's JavaScript engine.
#include <QJSEngine>
#include <QtTest>

class ImageRulesTest : public QObject
{
    Q_OBJECT

    QJSEngine m_engine;

    // A JavaScript expression's value as JSON, for comparing.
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
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_IMAGE_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("I"), module);
        m_engine.evaluate(QStringLiteral("var day = new Date(2026, 11, 4, 9, 30);"));
    }

    void fileName()
    {
        QCOMPARE(js(QStringLiteral("I.fileName('SanDisk 64 GB', day)")), QStringLiteral("\"SanDisk 64 GB 2026-12-04.img\""));
        // An image of an image: its extension goes.
        QCOMPARE(js(QStringLiteral("I.fileName('card.img', day)")), QStringLiteral("\"card 2026-12-04.img\""));
        // Names Windows refuses in a file name.
        QCOMPARE(js(QStringLiteral("I.fileName('WDC: \"main\" <1/2>', day)")), QStringLiteral("\"WDC- -main- -1-2- 2026-12-04.img\""));
        QCOMPARE(js(QStringLiteral("I.fileName('', day)")), QStringLiteral("\"drive 2026-12-04.img\""));
        QCOMPARE(js(QStringLiteral("I.fileName('  .. ', day)")), QStringLiteral("\"drive 2026-12-04.img\""));
        // When a finished image has the name already.
        QCOMPARE(js(QStringLiteral("I.numbered('card 2026-12-04.img', 1)")), QStringLiteral("\"card 2026-12-04.img\""));
        QCOMPARE(js(QStringLiteral("I.numbered('card 2026-12-04.img', 2)")), QStringLiteral("\"card 2026-12-04 (2).img\""));
        QCOMPARE(js(QStringLiteral("I.numbered('card', 3)")), QStringLiteral("\"card (3)\""));
    }

    void fileState()
    {
        QCOMPARE(js(QStringLiteral("I.fileState(-1, 1000)")), QStringLiteral("\"new\""));
        QCOMPARE(js(QStringLiteral("I.fileState(undefined, 1000)")), QStringLiteral("\"new\""));
        QCOMPARE(js(QStringLiteral("I.fileState(0, 1000)")), QStringLiteral("\"empty\""));
        QCOMPARE(js(QStringLiteral("I.fileState(400, 1000)")), QStringLiteral("\"carry\""));
        QCOMPARE(js(QStringLiteral("I.fileState(1000, 1000)")), QStringLiteral("\"done\""));
        QCOMPARE(js(QStringLiteral("I.fileState(1200, 1000)")), QStringLiteral("\"done\""));
    }

    void begunImages()
    {
        // A drive by serial and size, an image file by its path.
        QCOMPARE(js(QStringLiteral("I.driveKey({path: '/dev/sdb', serial: '4C53', size: 64})")), QStringLiteral("\"drive:4C53:64\""));
        QCOMPARE(js(QStringLiteral("I.driveKey({path: '/dev/sdb', size: 64})")), QStringLiteral("\"path:/dev/sdb:64\""));
        QCOMPARE(js(QStringLiteral("I.driveKey({path: '/x/card.img', image: true, size: 64})")), QStringLiteral("\"image:/x/card.img\""));
        QCOMPARE(js(QStringLiteral("I.scopeOf(null)")), QStringLiteral("\"drive\""));
        QCOMPARE(js(QStringLiteral("I.scopeOf({start: 1048576, size: 4096})")), QStringLiteral("\"1048576:4096\""));
        m_engine.evaluate(QStringLiteral("var list = I.remember(I.remember([], {drive: 'a', scope: 'drive', file: '/1.img'}), {drive: 'b', scope: 'drive', file: '/2.img'});"));
        QCOMPARE(js(QStringLiteral("I.begunFor(list, 'a', 'drive').file")), QStringLiteral("\"/1.img\""));
        // Another part of the same drive isn't that image.
        QCOMPARE(js(QStringLiteral("I.begunFor(list, 'a', '0:512')")), QStringLiteral("null"));
        // Remembering again replaces, newest first.
        QCOMPARE(js(QStringLiteral("I.remember(list, {drive: 'a', scope: 'drive', file: '/3.img'}).map(r => r.file)")), QStringLiteral("[\"/3.img\",\"/2.img\"]"));
        QCOMPARE(js(QStringLiteral("I.forget(list, 'a', 'drive').map(r => r.file)")), QStringLiteral("[\"/2.img\"]"));
        QCOMPARE(js(QStringLiteral("I.begunFor(undefined, 'a', 'drive')")), QStringLiteral("null"));
        // At most 20.
        QCOMPARE(js(QStringLiteral("Array.from({length: 25}, (_, i) => i).reduce((l, i) => I.remember(l, {drive: 'd' + i, scope: 'drive'}), []).length")), QStringLiteral("20"));
    }

    void fatLimit()
    {
        QCOMPARE(js(QStringLiteral("I.overFatLimit('vfat', 4294967296)")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("I.overFatLimit('FAT32', 64e9)")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("I.overFatLimit('vfat', 4294967295)")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("I.overFatLimit('exfat', 64e9)")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("I.overFatLimit(undefined, 64e9)")), QStringLiteral("false"));
    }

    void speedAndTimeLeft()
    {
        // Measured from the first progress: a carried-on image's first 600 bytes don't count.
        QCOMPARE(js(QStringLiteral("I.speed({done: 600, elapsed: 2}, {done: 1600, elapsed: 12})")), QStringLiteral("100"));
        // Too soon to say.
        QCOMPARE(js(QStringLiteral("I.speed({done: 0, elapsed: 0}, {done: 50, elapsed: 2})")), QStringLiteral("0"));
        QCOMPARE(js(QStringLiteral("I.speed(undefined, {done: 50, elapsed: 9})")), QStringLiteral("0"));
        QCOMPARE(js(QStringLiteral("I.secondsLeft(100, 1600, 10000)")), QStringLiteral("84"));
        QCOMPARE(js(QStringLiteral("I.secondsLeft(0, 1600, 10000)")), QStringLiteral("-1"));
        QCOMPARE(js(QStringLiteral("I.secondsLeft(100, 10000, 10000)")), QStringLiteral("0"));
    }
};

QTEST_GUILESS_MAIN(ImageRulesTest)
#include "tst_imagerules.moc"
