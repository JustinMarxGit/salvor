// SPDX-License-Identifier: GPL-3.0-or-later
// The guided recovery's choices (app/qml/guide/guide.mjs): what it searches after each
// kind of mishap, which formats each kind of file needs, how it names folders and what
// it offers when a search finds too little. The module runs here as it does in the
// app, in Qt's JavaScript engine.
#include "FormatCatalog.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QtTest>

class GuideTest : public QObject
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

    // Formats as the app has them: the engine's list_formats, each with its categories.
    static constexpr const char *kFormats = R"([
        {"index": 0, "extension": "jpg", "default": true, "categories": ["photos"]},
        {"index": 1, "extension": "png", "default": true, "categories": ["photos"]},
        {"index": 2, "extension": "dsc", "default": false, "categories": ["photos"]},
        {"index": 3, "extension": "mov", "default": true, "categories": ["video"]},
        {"index": 4, "extension": "mov", "default": false, "categories": ["video"]},
        {"index": 5, "extension": "riff", "default": true, "categories": ["video", "audio", "design"]},
        {"index": 6, "extension": "mp3", "default": true, "categories": ["audio"]},
        {"index": 7, "extension": "zip", "default": true, "categories": ["archives", "documents"]},
        {"index": 8, "extension": "pdf", "default": true, "categories": ["documents"]},
        {"index": 9, "extension": "exe", "default": true, "categories": ["system"]}
    ])";

private slots:
    void initTestCase()
    {
        const QJSValue plan = m_engine.importModule(QStringLiteral(SALVOR_GUIDE_MODULE));
        QVERIFY2(!plan.isError(), qPrintable(plan.toString()));
        m_engine.globalObject().setProperty(QStringLiteral("Plan"), plan);
        m_engine.evaluate(QStringLiteral("var formats = %1;").arg(QLatin1String(kFormats)));
        // Two partitions, as open_source gives them, an extended one and a deleted entry.
        m_engine.evaluate(QStringLiteral(R"(var partitions = [
            {"index": 1, "status": "primary", "start": 2048, "size": 1000, "fs": "ntfs"},
            {"index": 2, "status": "extended", "start": 4096, "size": 9000, "fs": "unknown"},
            {"index": 5, "status": "logical", "start": 6144, "size": 5000, "fs": "ext4"},
            {"index": 0, "status": "deleted", "start": 9000, "size": 99999, "fs": "fat32"}];)"));
    }

    // PhotoRec's usual formats of each kind; iPhone photos (HEIC) and M4A audio are found
    // by mov, so photos and music search with it.
    void formatsForEachKind()
    {
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['photos'])")), QStringLiteral("[0,1,3]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['video'])")), QStringLiteral("[3,5]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['audio'])")), QStringLiteral("[3,5,6]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['documents'])")), QStringLiteral("[7,8]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['photos', 'documents'])")), QStringLiteral("[0,1,3,7,8]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, ['everything'])")), QStringLiteral("[0,1,3,5,6,7,8,9]"));
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(formats, [])")), QStringLiteral("[]"));
        // Videos in pieces are put back together when videos are wanted.
        QCOMPARE(js(QStringLiteral("Plan.rebuilds(['documents'])")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.rebuilds(['audio'])")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("Plan.rebuilds(['photos'])")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.rebuilds(['audio', 'video'])")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.rebuilds(['everything'])")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.scanParams('/dev/sdb', 'deleted', null, false, [1], '/s', 0, true).rebuild")),
                 QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.scanParams('/dev/sdb', 'deleted', null, false, [1], '/s', 0).rebuild === undefined")),
                 QStringLiteral("true"));
    }

    void choosingKinds()
    {
        QCOMPARE(js(QStringLiteral("Plan.toggleKind([], 'video')")), QStringLiteral("[\"video\"]"));
        // In the order they're listed, whatever order they're ticked in.
        QCOMPARE(js(QStringLiteral("Plan.toggleKind(['video'], 'photos')")), QStringLiteral("[\"photos\",\"video\"]"));
        QCOMPARE(js(QStringLiteral("Plan.toggleKind(['photos', 'video'], 'photos')")), QStringLiteral("[\"video\"]"));
        // Everything stands alone.
        QCOMPARE(js(QStringLiteral("Plan.toggleKind(['photos', 'video'], 'everything')")), QStringLiteral("[\"everything\"]"));
        QCOMPARE(js(QStringLiteral("Plan.toggleKind(['everything'], 'audio')")), QStringLiteral("[\"audio\"]"));
        QCOMPARE(js(QStringLiteral("Plan.toggleKind(['everything'], 'everything')")), QStringLiteral("[]"));
        QCOMPARE(js(QStringLiteral("Plan.startingKinds('not-sure')")), QStringLiteral("[\"everything\"]"));
        QCOMPARE(js(QStringLiteral("Plan.startingKinds('deleted')")), QStringLiteral("[]"));
    }

    // Found files count as the kind that was asked for, else the kind they are.
    void countingByKind()
    {
        m_engine.evaluate(QStringLiteral(R"(var categoriesOf = t => ({jpg: ["photos"], riff: ["video", "audio", "design"],
            zip: ["archives", "documents"], exe: ["system"]})[t] || [];)"));
        QCOMPARE(js(QStringLiteral("Plan.kindOf(['video', 'audio', 'design'], ['audio'])")), QStringLiteral("\"audio\""));
        QCOMPARE(js(QStringLiteral("Plan.kindOf(['video', 'audio', 'design'], ['photos'])")), QStringLiteral("\"video\""));
        QCOMPARE(js(QStringLiteral("Plan.kindOf(['archives', 'documents'], ['everything'])")), QStringLiteral("\"documents\""));
        QCOMPARE(js(QStringLiteral("Plan.kindOf(['system'], ['documents'])")), QStringLiteral("\"other\""));
        QCOMPARE(js(QStringLiteral("Plan.countByKind({jpg: 3, riff: 2, zip: 1, exe: 4}, categoriesOf, ['audio'])")),
                 QStringLiteral("{\"photos\":3,\"video\":0,\"audio\":2,\"documents\":1,\"other\":4,\"total\":10}"));
        QCOMPARE(js(QStringLiteral("Plan.countByKind(undefined, categoriesOf, [])")),
                 QStringLiteral("{\"photos\":0,\"video\":0,\"audio\":0,\"documents\":0,\"other\":0,\"total\":0}"));
    }

    // Which part of the drive: asked only when there's a choice to make.
    void theParts()
    {
        QCOMPARE(js(QStringLiteral("Plan.usableParts(partitions).map(p => p.index)")), QStringLiteral("[1,5]"));
        m_engine.evaluate(QStringLiteral("var parts = Plan.usableParts(partitions);"));
        QCOMPARE(js(QStringLiteral("Plan.asksForPart('deleted', parts)")), QStringLiteral("true"));
        QCOMPARE(js(QStringLiteral("Plan.asksForPart('deleted', parts.slice(0, 1))")), QStringLiteral("false"));
        // After a lost partition the table can't be trusted: the whole drive.
        QCOMPARE(js(QStringLiteral("Plan.asksForPart('lost-partition', parts)")), QStringLiteral("false"));
        QCOMPARE(js(QStringLiteral("Plan.suggestedPart('lost-partition', parts)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.suggestedPart('not-sure', parts)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.suggestedPart('deleted', [])")), QStringLiteral("null"));
        // Otherwise the biggest, where files usually are.
        QCOMPARE(js(QStringLiteral("Plan.suggestedPart('deleted', parts).index")), QStringLiteral("5"));
        QCOMPARE(js(QStringLiteral("Plan.suggestedPart('formatted', parts.slice(0, 1)).index")), QStringLiteral("1"));
    }

    // Where a tab does better than the guide's search.
    void routes()
    {
        m_engine.evaluate(QStringLiteral("var parts = Plan.usableParts(partitions); var drive = {path: '/dev/sdb', size: 64}; var image = {path: '/x/card.img', image: true, size: 64};"));
        QCOMPARE(js(QStringLiteral("Plan.route('lost-partition', drive, parts, null)")),
                 QStringLiteral("{\"tab\":\"partitions\",\"feature\":\"partitions.quick-search\",\"partIndex\":-1}"));
        // Repair only for a damaged boot sector with a fix, the partition chosen going with it.
        m_engine.evaluate(QStringLiteral("var fromBackup = {kind: 'fat32', boot: 'bad', backup: 'ok', actions: ['copy_from_backup', 'rebuild']};"
                                         "var rebuild = {kind: 'fat32', boot: 'bad', backup: 'bad', actions: ['rebuild']};"
                                         "var held = {kind: 'fat32', boot: 'bad', backup: 'ok', fs_known: false, actions: ['rebuild']};"
                                         "var good = {kind: 'fat32', boot: 'ok', backup: 'ok', identical: true, actions: ['copy_to_backup']};"));
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], fromBackup)")),
                 QStringLiteral("{\"tab\":\"repair\",\"feature\":\"repair.boot-sectors\",\"partIndex\":1,\"fix\":\"copy_from_backup\",\"typeFirst\":\"\"}"));
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], rebuild).fix")), QStringLiteral("\"rebuild\""));
        // TestDisk offers the backup once it knows the filesystem: still Repair's.
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], held).fix")), QStringLiteral("\"copy_from_backup\""));
        // ...and Repair asks for the filesystem first, so the guide says to press Treat it as.
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], held).typeFirst")), QStringLiteral("\"fat32\""));
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], rebuild).typeFirst")), QStringLiteral("\"\""));
        // A good boot sector, a check not back yet, or one that failed: nothing to send there.
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], good)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], undefined)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, parts[0], {})")), QStringLiteral("null"));
        // An EnCase image (E01) is only read: no repair to write, so the guide's own search.
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', {path: '/x/card.E01', image: true, ewf: true, size: 64}, parts, parts[0], fromBackup)")),
                 QStringLiteral("null"));
        // The whole drive chosen: the partition the guide would suggest (the biggest).
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, parts, null, fromBackup).partIndex")), QStringLiteral("5"));
        // No partition left to repair: look for it.
        QCOMPARE(js(QStringLiteral("Plan.route('format-prompt', drive, [], null).tab")), QStringLiteral("\"partitions\""));
        QCOMPARE(js(QStringLiteral("Plan.route('failing', drive, parts, null).tab")), QStringLiteral("\"create-image\""));
        // An image file isn't failing.
        QCOMPARE(js(QStringLiteral("Plan.route('failing', image, parts, null)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.route('deleted', drive, parts, null)")), QStringLiteral("null"));
        QCOMPARE(js(QStringLiteral("Plan.route('lost-partition', null, parts, null)")), QStringLiteral("null"));
    }

    // After a delete only the free space is read, where the filesystem says what's free.
    void whatIsSearched()
    {
        m_engine.evaluate(QStringLiteral("var ntfs = partitions[0], ext4 = partitions[2];"
                                         "var raw = {index: 1, start: 2048, size: 1000, fs: 'unknown'};"));
        QCOMPARE(js(QStringLiteral("Plan.scope('deleted', ntfs, false)")),
                 QStringLiteral("{\"partition\":{\"start\":2048,\"size\":1000},\"space\":\"free\",\"filesystem\":\"other\"}"));
        QCOMPARE(js(QStringLiteral("Plan.scope('deleted', ext4, false)")),
                 QStringLiteral("{\"partition\":{\"start\":6144,\"size\":5000},\"space\":\"free\",\"filesystem\":\"ext\"}"));
        QCOMPARE(js(QStringLiteral("Plan.scope('deleted', ntfs, true).space")), QStringLiteral("\"whole\""));
        QCOMPARE(js(QStringLiteral("Plan.scope('deleted', raw, false).space")), QStringLiteral("\"whole\""));
        QCOMPARE(js(QStringLiteral("Plan.scope('formatted', ntfs, false).space")), QStringLiteral("\"whole\""));
        QCOMPARE(js(QStringLiteral("Plan.scope('deleted', null, false)")),
                 QStringLiteral("{\"partition\":null,\"space\":\"whole\",\"filesystem\":\"other\"}"));
        QCOMPARE(js(QStringLiteral("Plan.scanParams('/dev/sdb', 'deleted', ntfs, false, [0, 1], '/home/me/Recovered files/x', 480)")),
                 QStringLiteral("{\"path\":\"/dev/sdb\",\"partition\":{\"start\":2048,\"size\":1000},"
                                "\"destination\":\"/home/me/Recovered files/x\",\"save\":\"list\",\"space\":\"free\",\"filesystem\":\"other\","
                                "\"paranoid\":1,\"keep_corrupted\":false,\"lowmem\":false,\"formats\":[0,1],\"map_cells\":480}"));
    }

    // When a search finds too little: all of the partition, the whole drive, every kind.
    void widerSearches()
    {
        QCOMPARE(js(QStringLiteral("Plan.widerSearches({partition: {start: 1}, space: 'free'}, ['photos'])")),
                 QStringLiteral("[\"whole-part\",\"whole-drive\",\"everything\"]"));
        QCOMPARE(js(QStringLiteral("Plan.widerSearches({partition: {start: 1}, space: 'whole'}, ['everything'])")),
                 QStringLiteral("[\"whole-drive\"]"));
        QCOMPARE(js(QStringLiteral("Plan.widerSearches({partition: null, space: 'whole'}, ['everything'])")), QStringLiteral("[]"));
    }

    // Each search's own folder: the drive and the time, in letters any system takes.
    void folderNames()
    {
        m_engine.evaluate(QStringLiteral("var when = new Date(2026, 11, 12, 14, 5);"));
        QCOMPARE(js(QStringLiteral("Plan.runFolderName('SanDisk Ultra', when)")), QStringLiteral("\"SanDisk Ultra 2026-12-12 14.05\""));
        QCOMPARE(js(QStringLiteral("Plan.runFolderName('Ultra/Fit: 3.0*', when)")), QStringLiteral("\"Ultra Fit 3.0 2026-12-12 14.05\""));
        QCOMPARE(js(QStringLiteral("Plan.runFolderName('..hidden. ', when)")), QStringLiteral("\"hidden 2026-12-12 14.05\""));
        QCOMPARE(js(QStringLiteral("Plan.runFolderName('', when)")), QStringLiteral("\"2026-12-12 14.05\""));
        QCOMPARE(js(QStringLiteral("Plan.runFolderName('Kingston DataTraveler 3.0 USB Device Extra Long Name', when).length")),
                 QStringLiteral("57"));
    }

    // With PhotoRec's real list: every kind finds the formats people mean by it. Camera RAW
    // photos (cr2, nef, arw…) are found by PhotoRec's tif.
    void realFormats()
    {
#ifndef SALVOR_ENGINE_PATH
        QSKIP("built without the engine");
#else
        QProcess engine;
        engine.start(QStringLiteral(SALVOR_ENGINE_PATH), {QStringLiteral("serve")});
        QVERIFY2(engine.waitForStarted(10000), qPrintable(engine.errorString()));
        engine.write("{\"id\":1,\"method\":\"hello\",\"params\":{\"protocol\":1}}\n"
                     "{\"id\":2,\"method\":\"list_formats\"}\n");
        QJsonArray formats;
        QByteArray buffer;
        QElapsedTimer timer;
        timer.start();
        while (formats.isEmpty() && timer.elapsed() < 20000) {
            engine.waitForReadyRead(1000);
            buffer += engine.readAllStandardOutput();
            qsizetype end;
            while ((end = buffer.indexOf('\n')) >= 0) {
                const QJsonObject message = QJsonDocument::fromJson(buffer.left(end)).object();
                buffer.remove(0, end + 1);
                if (message.value(QStringLiteral("id")).toInt() == 2)
                    formats = message.value(QStringLiteral("result")).toObject().value(QStringLiteral("formats")).toArray();
            }
        }
        engine.closeWriteChannel();
        engine.waitForFinished(10000);
        QVERIFY(formats.size() > 300);

        QFile catalog(QStringLiteral(SALVOR_FORMAT_CATALOG));
        QVERIFY(catalog.open(QIODevice::ReadOnly));
        const QVariantList annotated = FormatCatalog::annotate(formats, catalog.readAll());
        m_engine.globalObject().setProperty(QStringLiteral("real"), m_engine.toScriptValue(annotated));
        const auto finds = [this](const QString &kind, const QStringList &extensions) {
            for (const QString &extension : extensions) {
                const QString found = js(QStringLiteral("Plan.formatsFor(real, ['%1']).some(i => real.find(f => f.index === i).extension === '%2')")
                                             .arg(kind, extension));
                if (found != QStringLiteral("true"))
                    return QStringLiteral("%1 doesn't search for %2").arg(kind, extension);
            }
            return QString();
        };
        QCOMPARE(finds(QStringLiteral("photos"), {QStringLiteral("jpg"), QStringLiteral("png"), QStringLiteral("mov"), QStringLiteral("tif"), QStringLiteral("gif")}), QString());
        QCOMPARE(finds(QStringLiteral("video"), {QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("riff"), QStringLiteral("mpg")}), QString());
        QCOMPARE(finds(QStringLiteral("audio"), {QStringLiteral("mp3"), QStringLiteral("mov"), QStringLiteral("flac"), QStringLiteral("riff"), QStringLiteral("ogg")}), QString());
        QCOMPARE(finds(QStringLiteral("documents"), {QStringLiteral("doc"), QStringLiteral("pdf"), QStringLiteral("zip"), QStringLiteral("txt")}), QString());
        // Everything is PhotoRec's own usual set.
        QCOMPARE(js(QStringLiteral("Plan.formatsFor(real, ['everything']).length === real.filter(f => f.default).length")),
                 QStringLiteral("true"));
#endif
    }
};

QTEST_GUILESS_MAIN(GuideTest)
#include "tst_guide.moc"
