// SPDX-License-Identifier: GPL-3.0-or-later
// The Disk tools tab's rules (app/qml/pages/disktools.mjs): numbers as people type them,
// the options kept for a drive, and sectors as rows of hex. The module runs here as it
// does in the app, in Qt's JavaScript engine.
#include <QJSEngine>
#include <QtTest>

class DiskToolsTest : public QObject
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
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_DISKTOOLS_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("D"), module);
    }

    void wholeNumbers()
    {
        QCOMPARE(js(QStringLiteral("D.whole('2048')")), QStringLiteral("2048"));
        QCOMPARE(js(QStringLiteral("D.whole(' 2 048 ')")), QStringLiteral("2048"));
        QCOMPARE(js(QStringLiteral("D.whole('1,048,576')")), QStringLiteral("1048576"));
        QCOMPARE(js(QStringLiteral("D.whole('0')")), QStringLiteral("0"));
        // NaN comes out of JSON as null
        QCOMPARE(js(QStringLiteral("D.whole('')")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("D.whole('-5')")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("D.whole('1.5')")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("D.whole('20 48')")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("D.whole('0x10')")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("D.whole('99999999999999999999')")), QStringLiteral("null"));
    }

    void optionsKept()
    {
        m_engine.evaluate(QStringLiteral("var blank = {cylinders: '', heads: '', sectors: '', sectorSize: 0, safe: false, direct: false};"));
        QCOMPARE(js(QStringLiteral("D.options(blank)")), QStringLiteral("{}"));
        QCOMPARE(js(QStringLiteral("D.options(Object.assign({}, blank, {heads: '16', sectors: '63'}))")),
                 QStringLiteral("{\"geometry\":{\"heads\":16,\"sectors\":63}}"));
        QCOMPARE(js(QStringLiteral("D.options(Object.assign({}, blank, {sectorSize: 4096, safe: true, direct: true}))")),
                 QStringLiteral("{\"sector_size\":4096,\"safe\":true,\"direct\":true}"));
        // a form made from kept options gives them back
        QCOMPARE(js(QStringLiteral("D.options(D.form({geometry: {cylinders: 10, heads: 16, sectors: 63}, sector_size: 512}))")),
                 QStringLiteral("{\"geometry\":{\"cylinders\":10,\"heads\":16,\"sectors\":63},\"sector_size\":512}"));
        QCOMPARE(js(QStringLiteral("D.same({safe: true}, {safe: true, geometry: {}})")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("D.same({}, null)")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("D.same({safe: true}, {direct: true})")), QStringLiteral("false"));
    }

    void problems()
    {
        m_engine.evaluate(QStringLiteral("var f = {cylinders: '', heads: '', sectors: '', sectorSize: 0};"));
        QCOMPARE(js(QStringLiteral("D.problem(f)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("D.problem(Object.assign({}, f, {heads: '256'}))")),
                 QStringLiteral("\"Heads must be a whole number from 1 to 255.\""));
        QCOMPARE(js(QStringLiteral("D.problem(Object.assign({}, f, {heads: '0'}))")),
                 QStringLiteral("\"Heads must be a whole number from 1 to 255.\""));
        QCOMPARE(js(QStringLiteral("D.problem(Object.assign({}, f, {cylinders: 'many'}))")),
                 QStringLiteral("\"Cylinders must be a whole number above 0.\""));
        QCOMPARE(js(QStringLiteral("D.problem(Object.assign({}, f, {sectors: '-1'}))")),
                 QStringLiteral("\"Sectors must be a whole number above 0.\""));
        QCOMPARE(js(QStringLiteral("D.problem(Object.assign({}, f, {sectorSize: 777}))")).startsWith(QStringLiteral("\"TestDisk takes")), true);
    }

    void hex()
    {
        QCOMPARE(js(QStringLiteral("D.bytes('VaoA/w==')")), QStringLiteral("[85,170,0,255]"));
        QCOMPARE(js(QStringLiteral("D.bytes('')")), QStringLiteral("[]"));
        m_engine.evaluate(QStringLiteral("var row = [0xeb, 0x58, 0x90, 0x4d, 0x53, 0x44, 0x4f, 0x53, 0x35, 0x2e, 0x30, 0x00, 0x02, 0x08, 0x20, 0x00];"));
        QCOMPARE(js(QStringLiteral("D.hexRows(row)")),
                 QStringLiteral("[\"0000  eb 58 90 4d 53 44 4f 53  35 2e 30 00 02 08 20 00  .X.MSDOS5.0... .\"]"));
        // a short last row keeps the text column where it is
        QCOMPARE(js(QStringLiteral("D.hexRows(row.concat([0x55, 0xaa]))[1]")),
                 QStringLiteral("\"0010  55 aa                                             U.\""));
        QCOMPARE(js(QStringLiteral("D.hexRows(new Array(512).fill(0)).length")), QStringLiteral("32"));
    }

    void stepping()
    {
        QCOMPARE(js(QStringLiteral("D.step(0, -1, 100)")), QStringLiteral("0"));
        QCOMPARE(js(QStringLiteral("D.step(5, 1, 100)")), QStringLiteral("6"));
        QCOMPARE(js(QStringLiteral("D.step(99, 1, 100)")), QStringLiteral("99"));
        QCOMPARE(js(QStringLiteral("D.step(10, -64, 100)")), QStringLiteral("0"));
    }
};

QTEST_GUILESS_MAIN(DiskToolsTest)
#include "tst_disktools.moc"
