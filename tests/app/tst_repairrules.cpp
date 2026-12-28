// SPDX-License-Identifier: GPL-3.0-or-later
// The Repair tab's rules (app/qml/pages/repair.mjs): which repair it suggests for a boot
// sector and its backup, how it sums up their state, the fsck command for an ext backup
// superblock, a sector as a hex view, and Rebuild's Expert settings. The module runs here
// as it does in the app, in Qt's JavaScript engine.
#include <QJSEngine>
#include <QtTest>

class RepairRulesTest : public QObject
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
        const QJSValue module = m_engine.importModule(QStringLiteral(SALVOR_REPAIR_MODULE));
        QVERIFY2(!module.isError(), qPrintable(module.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("R"), module);
        // check_boot states, as the engine gives them (tests/engine/test_repair.py).
        m_engine.evaluate(QStringLiteral(R"(
            var healthy = {"kind": "fat32", "boot": "ok", "backup": "ok", "identical": true,
                           "actions": ["dump", "rebuild", "repair_fat", "list"]};
            var bootBad = {"kind": "fat32", "boot": "bad", "backup": "ok", "identical": false,
                           "actions": ["dump", "copy_from_backup", "rebuild", "list"]};
            var backupBad = {"kind": "ntfs", "boot": "ok", "backup": "bad", "identical": false,
                             "actions": ["dump", "copy_to_backup", "rebuild", "repair_mft", "list"]};
            var bothBad = {"kind": "fat32", "boot": "bad", "backup": "bad", "identical": null,
                           "actions": ["dump", "rebuild"]};
            var differ = {"kind": "fat32", "boot": "ok", "backup": "ok", "identical": false,
                          "actions": ["dump", "copy_to_backup", "copy_from_backup", "rebuild", "repair_fat", "list"]};
            var fat16 = {"kind": "fat12_16", "boot": "bad", "backup": null, "identical": null,
                         "actions": ["dump", "rebuild"]};
            var unknown = {"kind": "fat32", "boot": "bad", "backup": "ok", "identical": false, "fs_known": false,
                           "actions": ["dump", "rebuild"]};
            var ext = {"kind": "ext"};
            var none = {"kind": null};
        )"));
    }

    void suggestion()
    {
        QCOMPARE(js(QStringLiteral("R.suggestion(healthy)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(bootBad)")), QStringLiteral("\"copy_from_backup\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(backupBad)")), QStringLiteral("\"copy_to_backup\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(bothBad)")), QStringLiteral("\"rebuild\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(fat16)")), QStringLiteral("\"rebuild\""));
        // Two good copies that differ: either may be right.
        QCOMPARE(js(QStringLiteral("R.suggestion(differ)")), QStringLiteral("\"\""));
        // The backup is good but TestDisk won't put it back until it knows the filesystem:
        // Rebuild isn't suggested over it; the page asks for the type instead.
        QCOMPARE(js(QStringLiteral("R.suggestion(unknown)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(ext)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(none)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.suggestion(null)")), QStringLiteral("\"\""));
    }

    void heldFix()
    {
        // Damaged boot sector, good backup, filesystem unknown: the copy waits for the Type.
        QCOMPARE(js(QStringLiteral("R.heldFix(unknown)")), QStringLiteral("\"copy_from_backup\""));
        // Known, or offered already, or nothing to copy: none held back.
        QCOMPARE(js(QStringLiteral("R.heldFix(bootBad)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.heldFix(Object.assign({}, unknown, {actions: unknown.actions.concat(['copy_from_backup'])}))")),
                 QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.heldFix(Object.assign({}, unknown, {backup: 'bad'}))")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.heldFix(healthy)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.heldFix(null)")), QStringLiteral("\"\""));
    }

    void repairsInTheTabsOrder()
    {
        QCOMPARE(js(QStringLiteral("R.repairs(differ)")),
                 QStringLiteral("[\"copy_from_backup\",\"copy_to_backup\",\"rebuild\",\"repair_fat\"]"));
        QCOMPARE(js(QStringLiteral("R.repairs(backupBad)")), QStringLiteral("[\"copy_to_backup\",\"rebuild\",\"repair_mft\"]"));
        QCOMPARE(js(QStringLiteral("R.repairs(ext)")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("R.repairs(null)")), QStringLiteral("[]"));
    }

    void health()
    {
        QCOMPARE(js(QStringLiteral("R.health(healthy)")), QStringLiteral("\"ok\""));
        QCOMPARE(js(QStringLiteral("R.health(bootBad)")), QStringLiteral("\"bad\""));
        QCOMPARE(js(QStringLiteral("R.health(backupBad)")), QStringLiteral("\"backup\""));
        QCOMPARE(js(QStringLiteral("R.health(differ)")), QStringLiteral("\"differ\""));
        QCOMPARE(js(QStringLiteral("R.health(fat16)")), QStringLiteral("\"bad\""));
        QCOMPARE(js(QStringLiteral("R.health({kind: 'fat12_16', boot: 'ok', backup: null, identical: null, actions: []})")),
                 QStringLiteral("\"ok\""));
        QCOMPARE(js(QStringLiteral("R.health(ext)")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.health(none)")), QStringLiteral("\"\""));
    }

    void fsckCommand()
    {
        m_engine.evaluate(QStringLiteral(R"(
            var found = [{"superblock": 0, "blocksize": 4096, "offset": 0},
                         {"superblock": 32768, "blocksize": 4096, "offset": 134217728},
                         {"superblock": 98304, "blocksize": 4096, "offset": 402653184}];
        )"));
        QCOMPARE(js(QStringLiteral("R.firstBackup(found).superblock")), QStringLiteral("32768"));
        QCOMPARE(js(QStringLiteral("R.firstBackup([found[0]])")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("R.firstBackup([])")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("R.fsckCommand('fsck.ext4', R.firstBackup(found), '/dev/sdb1')")),
                 QStringLiteral("\"fsck.ext4 -p -b 32768 -B 4096 /dev/sdb1\""));
        // -n: only reads, as the Repair tab offers it first.
        QCOMPARE(js(QStringLiteral("R.fsckCommand('fsck.ext4', R.firstBackup(found), '/dev/sdb1', '-n')")),
                 QStringLiteral("\"fsck.ext4 -n -b 32768 -B 4096 /dev/sdb1\""));
        QCOMPARE(js(QStringLiteral("R.fsckCommand(null, R.firstBackup(found), '/dev/sdb1')")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.fsckCommand('fsck.ext4', null, '/dev/sdb1')")), QStringLiteral("\"\""));
    }

    void hexView()
    {
        // "SALVOR" then 42 zero bytes, then 0xFF: 64 bytes, at byte 1024 of the drive.
        m_engine.evaluate(QStringLiteral(R"(
            var bytes = [0x53, 0x41, 0x4C, 0x56, 0x4F, 0x52].concat(new Array(57).fill(0)).concat([0xFF]);
            var alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            function encode(list) {
                var out = "";
                for (var i = 0; i < list.length; i += 3) {
                    var n = (list[i] << 16) | ((list[i + 1] || 0) << 8) | (list[i + 2] || 0);
                    out += alphabet[(n >> 18) & 63] + alphabet[(n >> 12) & 63]
                         + (i + 1 < list.length ? alphabet[(n >> 6) & 63] : "=") + (i + 2 < list.length ? alphabet[n & 63] : "=");
                }
                return out;
            }
            var view = R.dumpRows(encode(bytes), 1024, 64);
        )"));
        QCOMPARE(js(QStringLiteral("view.rows.length")), QStringLiteral("3"));
        QCOMPARE(js(QStringLiteral("view.rows[0].offset")), QStringLiteral("1024"));
        QCOMPARE(js(QStringLiteral("view.rows[0].hex")),
                 QStringLiteral("\"53 41 4C 56 4F 52 00 00 00 00 00 00 00 00 00 00\""));
        QCOMPARE(js(QStringLiteral("view.rows[0].text")), QStringLiteral("\"SALVOR..........\""));
        // The two rows of zeros between fold into one.
        QCOMPARE(js(QStringLiteral("view.rows[1]")), QStringLiteral("{\"offset\":1040,\"zeros\":2}"));
        QCOMPARE(js(QStringLiteral("view.rows[2].offset")), QStringLiteral("1072"));
        QCOMPARE(js(QStringLiteral("view.rows[2].hex.slice(-2)")), QStringLiteral("\"FF\""));
        QCOMPARE(js(QStringLiteral("view.more")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("R.dumpRows(encode(bytes), 0, 1).more")), QStringLiteral("true"));
        // Where two copies differ, by row.
        QCOMPARE(js(QStringLiteral("R.differingRows(encode(bytes), encode(bytes))")), QStringLiteral("[]"));
        m_engine.evaluate(QStringLiteral("var other = bytes.slice(); other[50] = 1;"));
        QCOMPARE(js(QStringLiteral("R.differingRows(encode(bytes), encode(other))")), QStringLiteral("[48]"));
        QCOMPARE(js(QStringLiteral("R.differingRows(null, encode(other))")), QStringLiteral("[]"));
    }
    void expertSettings()
    {
        // stage_repair's numbers for an Expert rebuild (tests/engine/test_repair.py).
        m_engine.evaluate(QStringLiteral(R"(
            var numbers = [
                {"site": "fat.fat1", "found": 32, "used": 32, "min": 0, "max": 1088},
                {"site": "fat.cluster_size", "found": 1, "used": 1, "min": 0, "max": 128},
                {"site": "fat.root_cluster", "found": 0, "used": 0, "min": 2, "max": 129023},
                {"site": "ntfs_adv.mft_lcn", "found": 4, "used": 4}];
        )"));
        // A box's text: a whole number within TestDisk's limits, never 0.
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[0], ' 64 ')")), QStringLiteral("{\"value\":64}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[0], '32.5')")), QStringLiteral("{\"problem\":\"number\"}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[0], '')")), QStringLiteral("{\"problem\":\"number\"}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[0], '0')")), QStringLiteral("{\"problem\":\"range\",\"low\":1,\"high\":1088}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[0], '1089')")), QStringLiteral("{\"problem\":\"range\",\"low\":1,\"high\":1088}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[2], '1')")), QStringLiteral("{\"problem\":\"range\",\"low\":2,\"high\":129023}"));
        // No limits given: any whole number from 1.
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[3], '786432')")), QStringLiteral("{\"value\":786432}"));
        // A FAT cluster is a power of two sectors, up to 128.
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[1], '8')")), QStringLiteral("{\"value\":8}"));
        QCOMPARE(js(QStringLiteral("R.settingValue(numbers[1], '12')")), QStringLiteral("{\"problem\":\"cluster\"}"));

        // Boxes left alone show what was used and change nothing; one TestDisk couldn't
        // work out (0) is empty.
        QCOMPARE(js(QStringLiteral("R.settingText(numbers[0], {})")), QStringLiteral("\"32\""));
        QCOMPARE(js(QStringLiteral("R.settingText(numbers[2], {})")), QStringLiteral("\"\""));
        QCOMPARE(js(QStringLiteral("R.settingText(numbers[2], {'fat.root_cluster': '5'})")), QStringLiteral("\"5\""));
        QCOMPARE(js(QStringLiteral("R.settingsChanged(numbers, {})")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("R.settingsChanged(numbers, {'fat.fat1': ' 32 '})")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("R.settingsChanged(numbers, {'fat.cluster_size': '8'})")), QStringLiteral("true"));
        // An empty box for a value TestDisk couldn't work out isn't a problem.
        QCOMPARE(js(QStringLiteral("R.settingsProblem(numbers, {})")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("R.settingsChanged(numbers, {'fat.root_cluster': ''})")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("R.settingsChanged(numbers, {'fat.root_cluster': '2'})")), QStringLiteral("true"));
        // A value used last time that TestDisk then rejected is shown as a problem too.
        QCOMPARE(js(QStringLiteral("R.settingsProblem([{site: 'fat.cluster_size', found: 1, used: 12, min: 0, max: 128}], {})")),
                 QStringLiteral("{\"site\":\"fat.cluster_size\",\"problem\":\"cluster\"}"));
        QCOMPARE(js(QStringLiteral("R.settingsProblem(numbers, {'fat.cluster_size': '3'})")),
                 QStringLiteral("{\"site\":\"fat.cluster_size\",\"problem\":\"cluster\"}"));

        // What's sent: each value that isn't what TestDisk found, an earlier choice included.
        QCOMPARE(js(QStringLiteral("R.chosenSettings(numbers, {})")), QStringLiteral("{}"));
        QCOMPARE(js(QStringLiteral("R.chosenSettings(numbers, {'fat.cluster_size': '8', 'fat.root_cluster': '2'})")),
                 QStringLiteral("{\"fat.cluster_size\":8,\"fat.root_cluster\":2}"));
        QCOMPARE(js(QStringLiteral("R.chosenSettings([{site: 'fat.cluster_size', found: 1, used: 8, min: 0, max: 128}], {})")),
                 QStringLiteral("{\"fat.cluster_size\":8}"));
        // Changed back to what TestDisk found: not sent, so it's TestDisk's again.
        QCOMPARE(js(QStringLiteral("R.chosenSettings([{site: 'fat.cluster_size', found: 1, used: 8, min: 0, max: 128}], {'fat.cluster_size': '1'})")),
                 QStringLiteral("{}"));
        QCOMPARE(js(QStringLiteral("R.chosenSettings(numbers, {'fat.cluster_size': '3'})")), QStringLiteral("{}"));

        // TestDisk's offer of a new root folder, and the answers that take it.
        QCOMPARE(js(QStringLiteral("R.newRootOffer([{site: 'fat.new_root_cluster', answer: false, "
                                   "question: 'Create a new root cluster with 2 first-level directories (Expert only) (Y/N)'}])")),
                 QStringLiteral("{\"folders\":2,\"answer\":false}"));
        QCOMPARE(js(QStringLiteral("R.newRootOffer([{site: 'fat_repair.remove_invalid', answer: true, question: ''}])")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("R.newRootOffer(undefined)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("R.newRootAnswers(true)")),
                 QStringLiteral("{\"fat.new_root_cluster\":true,\"fat.new_root_cluster.write\":true}"));
        QCOMPARE(js(QStringLiteral("R.newRootAnswers(false)")), QStringLiteral("{}"));
    }

    void mftCopies()
    {
        // stage_repair's repair_mft when TestDisk can't tell (tests/engine/test_repair.py).
        const QString both = QStringLiteral("{result: 'completed', changed: false, asked: %1, "
                                            "messages: [\"Both MFT seems ok but they don't match, use chkdsk.\"]}");
        const QString asked = QStringLiteral("[{site: 'ntfs_fix.choose_mirror', answer: false}, {site: 'ntfs_fix.choose_mft', answer: false}]");
        QCOMPARE(js(QStringLiteral("R.mftChoice(%1)").arg(both.arg(asked))), QStringLiteral("{\"copies\":\"both\",\"asks\":true}"));
        QCOMPARE(js(QStringLiteral("R.mftChoice(%1)").arg(both.arg(QStringLiteral("[]")))),
                 QStringLiteral("{\"copies\":\"both\",\"asks\":false}"));
        QCOMPARE(js(QStringLiteral("R.mftChoice({result: 'completed', changed: false, asked: [], "
                                   "messages: ['MFT and MFT mirror are bad. Failed to repair them.']}).copies")), QStringLiteral("\"neither\""));
        QCOMPARE(js(QStringLiteral("R.mftChoice({result: 'completed', changed: false, asked: [], "
                                   "messages: ['MFT and MFT mirror match perfectly.']})")), QStringLiteral("null"));
        // A copy chosen: prepared, so nothing is left open.
        QCOMPARE(js(QStringLiteral("R.mftChoice({result: 'completed', changed: true, messages: ['MFT and MFT mirror are bad.']})")),
                 QStringLiteral("null"));

        QCOMPARE(js(QStringLiteral("R.mftAnswers('mirror')")), QStringLiteral("{\"ntfs_fix.choose_mirror\":true}"));
        QCOMPARE(js(QStringLiteral("R.mftAnswers('mft')")), QStringLiteral("{\"ntfs_fix.choose_mft\":true}"));

        // Which copy a prepared repair keeps: what Review changes says.
        QCOMPARE(js(QStringLiteral("R.mftKept([{site: 'ntfs_fix.mirror_from_mft', answer: true}])")),
                 QStringLiteral("{\"keep\":\"mft\",\"chosen\":false}"));
        QCOMPARE(js(QStringLiteral("R.mftKept([{site: 'ntfs_fix.mft_from_mirror', answer: true}])")),
                 QStringLiteral("{\"keep\":\"mirror\",\"chosen\":false}"));
        QCOMPARE(js(QStringLiteral("R.mftKept([{site: 'ntfs_fix.choose_mirror', answer: false}, {site: 'ntfs_fix.choose_mft', answer: true}])")),
                 QStringLiteral("{\"keep\":\"mft\",\"chosen\":true}"));
        QCOMPARE(js(QStringLiteral("R.mftKept([])")), QStringLiteral("null"));
    }
};

QTEST_GUILESS_MAIN(RepairRulesTest)
#include "tst_repairrules.moc"
