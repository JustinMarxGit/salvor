// SPDX-License-Identifier: GPL-3.0-or-later
// The Partitions tab's rules (app/qml/pages/partitions.mjs): what writing its list would
// change against the table on the drive, how found partitions are numbered and where
// they came from, overlaps, TestDisk's status keys, typed type codes, and the bytes a
// write changes. The module runs here as it does in the app, in Qt's JavaScript engine.
#include <QJSEngine>
#include <QtTest>

class PartitionListTest : public QObject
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
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_PARTITIONS_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("P"), module);
        // The table on the drive (two partitions) and a search's list: the first as the
        // table has it, the second made bootable, a third found, a fourth left deleted.
        m_engine.evaluate(QStringLiteral(R"(
            var table = [
                {"index": 1, "status": "primary", "start": 2048, "end": 34815, "type_code": 6},
                {"index": 2, "status": "primary", "start": 36864, "end": 69631, "type_code": 6}];
            var list = [
                {"status": "primary", "start": 2048, "end": 34815, "type_code": 6, "td": {"a": 1},
                 "statuses": ["primary", "bootable", "logical", "deleted"]},
                {"status": "bootable", "start": 36864, "end": 69631, "type_code": 6, "td": {"a": 2},
                 "statuses": ["bootable", "primary", "deleted"]},
                {"status": "primary", "start": 71680, "end": 104447, "type_code": 131, "td": {"a": 3},
                 "statuses": ["primary", "deleted"], "backup_boot_sector": true},
                {"status": "deleted", "start": 90000, "end": 99999, "type_code": 131, "td": {"a": 4},
                 "statuses": ["deleted", "primary"]}];
        )"));
    }

    void whatWritingChanges()
    {
        QCOMPARE(js(QStringLiteral("P.changeCount(table, table)")), QStringLiteral("0"));
        QCOMPARE(js(QStringLiteral("P.differences(list, table).changed.map(p => p.start)")), QStringLiteral("[36864]"));
        QCOMPARE(js(QStringLiteral("P.differences(list, table).added.map(p => p.start)")), QStringLiteral("[71680]"));
        QCOMPARE(js(QStringLiteral("P.differences(list, table).removed")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("P.changeCount(list, table)")), QStringLiteral("2"));
        // Deleting a partition the table has: it's removed.
        QCOMPARE(js(QStringLiteral("P.differences(P.withStatus(list, 0, 'deleted'), table).removed.map(p => p.index)")),
                 QStringLiteral("[1]"));
        // A type chosen by hand counts; GPT GUIDs whatever their case.
        QCOMPARE(js(QStringLiteral("P.changeCount(P.withType(table, 0, 12), table)")), QStringLiteral("1"));
        QCOMPARE(js(QStringLiteral(
                     "P.changeCount([{start: 1, end: 9, status: 'primary', type_code: 'ebd0a0a2-b9e5-4433-87c0-68b6b72699c7'}],"
                     " [{start: 1, end: 9, status: 'primary', type_code: 'EBD0A0A2-B9E5-4433-87C0-68B6B72699C7'}])")),
                 QStringLiteral("0"));
    }

    void numbersAndOrigins()
    {
        QCOMPARE(js(QStringLiteral("P.numbered(list, table).map(p => [p.index, p.found])")),
                 QStringLiteral("[[1,false],[2,false],[-4,true],[-5,true]]"));
        // Keys stay with a partition; a second one at the same place gets its own.
        QCOMPARE(js(QStringLiteral("P.numbered(list, table).map(p => p.key)")),
                 QStringLiteral("[\"2048:34815\",\"36864:69631\",\"71680:104447\",\"90000:99999\"]"));
        QCOMPARE(js(QStringLiteral("P.rowKeys([list[0], list[2], list[0]])")),
                 QStringLiteral("[\"2048:34815\",\"71680:104447\",\"2048:34815#2\"]"));
        // The list itself is left as it was.
        QCOMPARE(js(QStringLiteral("list[2].index === undefined")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("P.foundBy(list[0], table, {})")), QStringLiteral("\"table\""));
        QCOMPARE(js(QStringLiteral("P.foundBy(list[2], table, {})")), QStringLiteral("\"backup_boot_sector\""));
        QCOMPARE(js(QStringLiteral("P.foundBy(list[3], table, P.noteOrigins({}, list, 'deeper'))")), QStringLiteral("\"deeper\""));
        // Origins noted before stay.
        QCOMPARE(js(QStringLiteral("P.noteOrigins({'90000:99999': 'file'}, list, 'quick')['90000:99999']")), QStringLiteral("\"file\""));
    }

    // A search proposes statuses afresh; the partitions the drive's table lists keep its.
    void keepsTheDrivesStatus()
    {
        // The search made the second bootable; the drive has it as primary.
        QCOMPARE(js(QStringLiteral("P.keepDriveStatus(list, table).changed")), QStringLiteral("1"));
        QCOMPARE(js(QStringLiteral("P.keepDriveStatus(list, table).list.map(p => p.status)")),
                 QStringLiteral("[\"primary\",\"primary\",\"primary\",\"deleted\"]"));
        QCOMPARE(js(QStringLiteral("P.changeCount(P.keepDriveStatus(list, table).list, table)")), QStringLiteral("1"));
        // Not a status the partition can have there: TestDisk's stays.
        QCOMPARE(js(QStringLiteral(
                     "P.keepDriveStatus([{start: 1, end: 9, status: 'primary', statuses: ['primary', 'deleted']}],"
                     " [{start: 1, end: 9, status: 'logical'}]).changed")), QStringLiteral("0"));
        // The list given is left as it was.
        QCOMPARE(js(QStringLiteral("list[1].status")), QStringLiteral("\"bootable\""));
    }

    void overlaps()
    {
        // The deleted one overlaps the found one, which will be written; nothing overlaps
        // the found one that will be written too.
        QCOMPARE(js(QStringLiteral("P.overlaps(list, 3)")), QStringLiteral("[2]"));
        QCOMPARE(js(QStringLiteral("P.overlaps(list, 2)")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("P.overlaps(list, 0)")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("P.overlaps(P.withStatus(list, 3, 'primary'), 2)")), QStringLiteral("[3]"));
    }

    void statusKeys()
    {
        // The menu: the same order on every row, whatever order TestDisk steps in.
        QCOMPARE(js(QStringLiteral("P.menuStatuses(list[1])")), QStringLiteral("[\"primary\",\"bootable\",\"deleted\"]"));
        QCOMPARE(js(QStringLiteral("P.menuStatuses({status: 'primary'})")), QStringLiteral("[\"primary\"]"));
        // TestDisk's arrows, + - and Space step in its own order.
        QCOMPARE(js(QStringLiteral("P.stepStatus(list[1], 1)")), QStringLiteral("\"primary\""));
        QCOMPARE(js(QStringLiteral("P.stepStatus(list[1], -1)")), QStringLiteral("\"deleted\""));
        QCOMPARE(js(QStringLiteral("P.stepStatus(list[3], 1)")), QStringLiteral("\"primary\""));
        QCOMPARE(js(QStringLiteral("P.stepStatus(list[3], 2)")), QStringLiteral("\"deleted\""));
    }

    void sentBack()
    {
        QCOMPARE(js(QStringLiteral("P.sendable(P.withType(list, 2, 12))[2]")),
                 QStringLiteral(R"({"td":{"a":3},"status":"primary","set_type":12})"));
        QCOMPARE(js(QStringLiteral("P.sendable(list)[0]")), QStringLiteral(R"({"td":{"a":1},"status":"primary"})"));
    }

    void typedCodes()
    {
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('0c', false)")), QStringLiteral("12"));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode(' 0x83 ', false)")), QStringLiteral("131"));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('0', false)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('100', false)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('{0fc63daf-8483-4772-8e79-3d69d8477de4}', true)")),
                 QStringLiteral("\"0FC63DAF-8483-4772-8E79-3D69D8477DE4\""));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('00000000-0000-0000-0000-000000000000', true)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("P.parseTypeCode('83', true)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("P.typeText(12)")), QStringLiteral("\"0C\""));
        QCOMPARE(js(QStringLiteral("P.typeText(131)")), QStringLiteral("\"83\""));
    }

    void changedBytes()
    {
        // "AAAA" is three zero bytes; QUJD is "ABC".
        QCOMPARE(js(QStringLiteral("P.decode('QUJD')")), QStringLiteral("[65,66,67]"));
        QCOMPARE(js(QStringLiteral("P.decode('QUI=')")), QStringLiteral("[65,66]"));
        // A sector of zeros where an MBR entry (at 446) and the end mark go.
        m_engine.evaluate(QStringLiteral(R"(
            var zeros = new Array(512).fill(0);
            var mbr = zeros.slice(); mbr[446 + 4] = 0x0c; mbr[510] = 0x55; mbr[511] = 0xaa;
            function b64(bytes) {
                const a = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
                let out = '';
                for (let i = 0; i < bytes.length; i += 3) {
                    const n = (bytes[i] << 16) | ((bytes[i + 1] || 0) << 8) | (bytes[i + 2] || 0);
                    out += a[(n >> 18) & 63] + a[(n >> 12) & 63]
                         + (i + 1 < bytes.length ? a[(n >> 6) & 63] : '=') + (i + 2 < bytes.length ? a[n & 63] : '=');
                }
                return out;
            }
            var changes = [{offset: 1048576, old: b64(zeros), new: b64(mbr)}];
        )"));
        QCOMPARE(js(QStringLiteral("P.decode(changes[0].new).length")), QStringLiteral("512"));
        QCOMPARE(js(QStringLiteral("P.changedRows(changes, 10).rows.map(r => r.offset)")), QStringLiteral("[1049024,1049072]"));
        QCOMPARE(js(QStringLiteral("P.changedRows(changes, 10).rows[0].new.slice(0, 4).join(' ')")),
                 QStringLiteral("\"00 00 0C 00\""));
                QCOMPARE(js(QStringLiteral("P.changedRows(changes, 10).rows[0].differs.indexOf(true)")), QStringLiteral("2"));
        QCOMPARE(js(QStringLiteral("P.changedRows(changes, 10).more")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("P.changedRows(changes, 1).more")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("P.sectorCount(changes, 512)")), QStringLiteral("1"));
        QCOMPARE(js(QStringLiteral("P.sectorCount([{offset: 256, old: '', new: b64(zeros)}], 512)")), QStringLiteral("2"));
    }
};

QTEST_GUILESS_MAIN(PartitionListTest)
#include "tst_partitionlist.moc"
