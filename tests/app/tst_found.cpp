// SPDX-License-Identifier: GPL-3.0-or-later
// The found-files list (FoundFilesModel) over a found.jsonl written here: each file's
// kind, the filters and orders, renaming and the names it refuses, the files chosen
// for saving, what was saved (also as the engine notes it in saved.jsonl), the choices
// kept in choices.json, and a list read again as a search adds to it.
#include "FoundFilesModel.h"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QUrl>
#include <QtTest>

using namespace Qt::StringLiterals;

namespace {

// Formats by index, as Engine.formats gives them: 1 is a format with two kinds, as
// PhotoRec's riff is for AVI and WAV.
const QVariantList kFormats{
    QVariantMap{{QStringLiteral("index"), 0}, {QStringLiteral("categories"), QStringList{QStringLiteral("photos")}}},
    QVariantMap{{QStringLiteral("index"), 1},
                {QStringLiteral("categories"), QStringList{QStringLiteral("video"), QStringLiteral("audio")}}},
    QVariantMap{{QStringLiteral("index"), 2}, {QStringLiteral("categories"), QStringList{QStringLiteral("documents")}}},
    QVariantMap{{QStringLiteral("index"), 3}, {QStringLiteral("categories"), QStringList{QStringLiteral("archives")}}}};

// Theme.savedTypes: a saved extension's kind wins over its format's.
const QVariantMap kSavedTypes{
    {QStringLiteral("png"), QVariantList{QStringLiteral("PNG picture"), QStringLiteral("photos")}},
    {QStringLiteral("wav"), QVariantList{QStringLiteral("WAV sound"), QStringLiteral("audio")}}};

qint64 date(int year)
{
    return QDateTime(QDate(year, 6, 1), QTime(12, 0), QTimeZone::utc()).toSecsSinceEpoch();
}

QByteArray line(int id, const QString &name, qint64 size, int format, qint64 time = 0, bool preview = false)
{
    QJsonObject o{{QStringLiteral("id"), id},
                  {QStringLiteral("name"), name},
                  {QStringLiteral("ext"), name.section(u'.', -1)},
                  {QStringLiteral("format"), format},
                  {QStringLiteral("size"), size},
                  {QStringLiteral("runs"), QJsonArray{QJsonArray{id * 4096, size}}}};
    if (time != 0)
        o.insert(QStringLiteral("time"), time);
    if (preview)
        o.insert(QStringLiteral("preview"), QStringLiteral("previews/%1.jpg").arg(id));
    return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}

// Six files, as a search lists them: in the order found, by id.
QByteArray sixFiles()
{
    return line(1, QStringLiteral("f0002048.jpg"), 300, 0, date(2019), true)
           + line(2, QStringLiteral("f0004096.avi"), 5000, 1)
           + line(3, QStringLiteral("f0006144.wav"), 2000, 1)
           + line(4, QStringLiteral("f0008192.pdf"), 100, 2, date(2023))
           + line(5, QStringLiteral("f0010240.zip"), 700, 3)
           + line(6, QStringLiteral("f0000010.png"), 50, 99, date(2021));
}

bool write(const QString &path, const QByteArray &data, QIODevice::OpenMode mode = QIODevice::WriteOnly)
{
    QFile file(path);
    return file.open(mode) && file.write(data) == data.size();
}

// The ids of the rows shown, top to bottom.
QList<int> ids(const FoundFilesModel &model)
{
    QList<int> list;
    for (int row = 0; row < model.rowCount(); ++row)
        list << model.data(model.index(row), FoundFilesModel::IdRole).toInt();
    return list;
}

int rowOf(const FoundFilesModel &model, int id)
{
    return int(ids(model).indexOf(id));
}

} // namespace

class FoundTest : public QObject
{
    Q_OBJECT

    // Beside the test, on a drive: QTemporaryDir's own default, /tmp, may be in memory.
    QTemporaryDir m_dir{QDir::currentPath() + QStringLiteral("/found-XXXXXX")};

    // Each list in a folder of its own, as each search has: what's kept beside it
    // (saved.jsonl, choices.json) is that list's.
    QString catalogue(const QString &name, const QByteArray &data)
    {
        const QString folder = m_dir.filePath(name.section(u'.', 0, 0));
        const QString path = QDir(folder).filePath(u"found.jsonl"_s);
        return QDir().mkpath(folder) && write(path, data) ? path : QString();
    }

    static QString besideIt(const QString &catalogue, const QString &name)
    {
        return QDir(QFileInfo(catalogue).path()).filePath(name);
    }

    // A model as the found-files list sets it up.
    static void setUp(FoundFilesModel &model, const QString &catalogue)
    {
        model.setFormats(kFormats);
        model.setSavedTypes(kSavedTypes);
        model.setCatalogue(catalogue);
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
    }

    void readsEachFile()
    {
        FoundFilesModel model;
        const QString path = catalogue(QStringLiteral("read.jsonl"), sixFiles());
        setUp(model, path);
        QCOMPARE(model.total(), 6);
        QCOMPARE(model.count(), 6);
        QCOMPARE(model.totalBytes(), 8150.0);
        QCOMPARE(ids(model), (QList<int>{1, 2, 3, 4, 5, 6}));

        const QModelIndex first = model.index(0);
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("f0002048.jpg"));
        QCOMPARE(model.data(first, FoundFilesModel::StemRole).toString(), QStringLiteral("f0002048"));
        QCOMPARE(model.data(first, FoundFilesModel::ExtRole).toString(), QStringLiteral("jpg"));
        QCOMPARE(model.data(first, FoundFilesModel::SizeRole).toDouble(), 300.0);
        QCOMPARE(model.data(first, FoundFilesModel::DateRole).toDateTime().toSecsSinceEpoch(), date(2019));
        QVERIFY(!model.data(first, FoundFilesModel::RenamedRole).toBool());
        QVERIFY(!model.data(first, FoundFilesModel::ChosenRole).toBool());
        // The thumbnail is in the search folder, beside the list.
        QCOMPARE(model.data(first, FoundFilesModel::PreviewRole).toUrl(),
                 QUrl::fromLocalFile(besideIt(path, QStringLiteral("previews/1.jpg"))));
        // No date or thumbnail: nothing, rather than 1970 or a broken picture.
        QVERIFY(!model.data(model.index(1), FoundFilesModel::DateRole).isValid());
        QVERIFY(model.data(model.index(1), FoundFilesModel::PreviewRole).toUrl().isEmpty());
        // file() is the row by the roles' names, for the details beside the list.
        const QVariantMap file = model.file(0);
        QCOMPARE(file.value(QStringLiteral("fileId")).toInt(), 1);
        QCOMPARE(file.value(QStringLiteral("foundName")).toString(), QStringLiteral("f0002048.jpg"));
        QCOMPARE(file.value(QStringLiteral("kind")).toString(), QStringLiteral("photos"));
        QVERIFY(model.file(6).isEmpty());
    }

    // A video the scan put back together from pieces: how, for the row and its details.
    void readsHowAFileWasRebuilt()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("rebuilt.jsonl"),
            "{\"id\":1,\"name\":\"f0002048.jpg\",\"ext\":\"jpg\",\"format\":0,\"size\":300,\"runs\":[[1048576,300]]}\n"
            "{\"id\":2,\"name\":\"r4096.mkv\",\"ext\":\"mkv\",\"format\":1,\"size\":5769659,"
            "\"head\":\"rebuilt/2.head\",\"runs\":[[2097392,429840],[4194304,552960]],"
            "\"rebuilt\":{\"header\":\"own\",\"pieces\":2,\"proven\":1,\"likely\":0,\"start\":0,\"end\":59.95,\"duration\":60}}\n"));
        QCOMPARE(model.total(), 2);
        QVERIFY(model.data(model.index(0), FoundFilesModel::RebuiltRole).toMap().isEmpty());
        const QVariantMap how = model.data(model.index(1), FoundFilesModel::RebuiltRole).toMap();
        QCOMPARE(how.value(QStringLiteral("header")).toString(), QStringLiteral("own"));
        QCOMPARE(how.value(QStringLiteral("pieces")).toInt(), 2);
        QCOMPARE(how.value(QStringLiteral("proven")).toInt(), 1);
        QCOMPARE(how.value(QStringLiteral("end")).toDouble(), 59.95);
        QCOMPARE(model.file(1).value(QStringLiteral("rebuilt")).toMap(), how);
        QCOMPARE(model.data(model.index(1), FoundFilesModel::KindRole).toString(), QStringLiteral("video"));
    }

    // A two-part extension the engine gives (tar.gz, xml.gz) stays whole: it names the
    // file's type and kind, and renaming keeps it. One the name doesn't end with doesn't.
    void twoPartExtensionsStayWhole()
    {
        FoundFilesModel model;
        // (kinds other than archives' "other", to show each saved type is found)
        QVariantMap saved = kSavedTypes;
        saved.insert(QStringLiteral("xml.gz"), QVariantList{QStringLiteral("Compressed XML file"), QStringLiteral("documents")});
        saved.insert(QStringLiteral("rdata"), QVariantList{QStringLiteral("R data file"), QStringLiteral("audio")});
        model.setFormats(kFormats);
        model.setSavedTypes(saved);
        model.setCatalogue(catalogue(QStringLiteral("twopart.jsonl"),
            "{\"id\":1,\"name\":\"r2904.xml.gz\",\"ext\":\"xml.gz\",\"format\":3,\"size\":100,\"runs\":[[4096,100]]}\n"
            "{\"id\":2,\"name\":\"f0003080.tar.gz\",\"ext\":\"gz\",\"format\":3,\"size\":100,\"runs\":[[8192,100]]}\n"
            "{\"id\":3,\"name\":\"f0004096.RData\",\"ext\":\"RData\",\"format\":3,\"size\":100,\"runs\":[[12288,100]]}\n"));
        QCOMPARE(model.total(), 3);
        QCOMPARE(model.data(model.index(0), FoundFilesModel::ExtRole).toString(), QStringLiteral("xml.gz"));
        QCOMPARE(model.data(model.index(0), FoundFilesModel::StemRole).toString(), QStringLiteral("r2904"));
        QCOMPARE(model.data(model.index(0), FoundFilesModel::KindRole).toString(), QStringLiteral("documents"));
        QCOMPARE(model.data(model.index(1), FoundFilesModel::ExtRole).toString(), QStringLiteral("gz"));
        QCOMPARE(model.data(model.index(1), FoundFilesModel::StemRole).toString(), QStringLiteral("f0003080.tar"));
        QCOMPARE(model.data(model.index(1), FoundFilesModel::KindRole).toString(), QStringLiteral("other"));
        // saved types are looked up in lower case
        QCOMPARE(model.data(model.index(2), FoundFilesModel::KindRole).toString(), QStringLiteral("audio"));
        QVERIFY(model.rename(0, QStringLiteral("books")).isEmpty());
        QCOMPARE(model.data(model.index(0), FoundFilesModel::NameRole).toString(), QStringLiteral("books.xml.gz"));
    }

    // A photo rebuilt from pieces takes the place of PhotoRec's file that starts where
    // it does: that one isn't shown, counted or saved any more.
    void aRebuiltFileReplacesPhotoRecs()
    {
        const QByteArray photorecs =
            "{\"id\":1,\"name\":\"f0002048.jpg\",\"ext\":\"jpg\",\"format\":0,\"size\":300,\"runs\":[[1048576,300]]}\n"
            "{\"id\":2,\"name\":\"f0004096.mov\",\"ext\":\"mov\",\"format\":1,\"size\":500,\"runs\":[[2097152,500]]}\n";
        const QByteArray rebuilt =
            "{\"id\":3,\"name\":\"r2048.jpg\",\"ext\":\"jpg\",\"format\":0,\"size\":9000,\"replaces\":1,"
            "\"runs\":[[1048576,4096],[3145728,4904]],"
            "\"rebuilt\":{\"header\":\"own\",\"pieces\":2,\"proven\":0,\"likely\":1,\"picture\":1}}\n";
        const QString path = catalogue(QStringLiteral("rebuiltphoto.jsonl"), photorecs);
        FoundFilesModel model;
        setUp(model, path);
        model.setChosen(rowOf(model, 1), true);
        QCOMPARE(model.chosenCount(), 1);
        QSignalSpy counts(&model, &FoundFilesModel::countsChanged);
        QVERIFY(write(path, rebuilt, QIODevice::Append));
        model.refresh();
        QCOMPARE(ids(model), (QList<int>{2, 3}));
        QCOMPARE(model.total(), 2);
        QCOMPARE(model.totalBytes(), 9500.0);
        QCOMPARE(model.kindCounts().value(QStringLiteral("photos")).toInt(), 1);
        QCOMPARE(model.chosenCount(), 0);
        QCOMPARE(model.chosenBytes(), 0.0);
        QVERIFY(model.chosenFiles().isEmpty());
        QCOMPARE(model.rowOfId(1), -1);
        QVERIFY(counts.size() > 0);
        // Read from the start, the same.
        FoundFilesModel again;
        setUp(again, path);
        QCOMPARE(ids(again), (QList<int>{2, 3}));
        QCOMPARE(again.total(), 2);
        again.setKind(QStringLiteral("photos"));
        QCOMPARE(ids(again), (QList<int>{3}));
    }

    void eachFileHasOneKind()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("kinds.jsonl"), sixFiles()));
        // The AVI's format is video and audio: video comes first. The WAV shares that
        // format, but its saved extension says audio. The PNG's format isn't known, and
        // its extension says photos. Archives aren't a kind of their own.
        QCOMPARE(model.kindCounts(), (QVariantMap{{QStringLiteral("photos"), 2},
                                                  {QStringLiteral("video"), 1},
                                                  {QStringLiteral("audio"), 1},
                                                  {QStringLiteral("documents"), 1},
                                                  {QStringLiteral("other"), 1}}));
        // Someone who asked for audio sees the AVI as audio: what they asked for first.
        model.setKindOrder({QStringLiteral("audio")});
        QCOMPARE(model.kindCounts().value(QStringLiteral("audio")).toInt(), 2);
        QCOMPARE(model.kindCounts().value(QStringLiteral("video")).toInt(), 0);
        QCOMPARE(model.data(model.index(rowOf(model, 2)), FoundFilesModel::KindRole).toString(), QStringLiteral("audio"));
    }

    void filters()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("filters.jsonl"), sixFiles()));
        model.setKind(QStringLiteral("photos"));
        QCOMPARE(ids(model), (QList<int>{1, 6}));
        QCOMPARE(model.total(), 6);
        // Not a kind: nothing changes.
        model.setKind(QStringLiteral("spreadsheets"));
        QCOMPARE(model.kind(), QStringLiteral("photos"));
        model.setKind(QString());
        QCOMPARE(model.count(), 6);

        model.setSearch(QStringLiteral("AVI"));
        QCOMPARE(ids(model), QList<int>{2});
        model.setSearch(QStringLiteral("f00"));
        QCOMPARE(model.count(), 6);
        model.setKind(QStringLiteral("documents"));
        QCOMPARE(ids(model), QList<int>{4});
    }

    void orders()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("orders.jsonl"), sixFiles()));
        model.setSort(QStringLiteral("name"));
        QCOMPARE(ids(model), (QList<int>{6, 1, 2, 3, 4, 5}));
        // Biggest first.
        model.setSort(QStringLiteral("size"));
        QCOMPARE(ids(model), (QList<int>{2, 3, 5, 1, 4, 6}));
        // Newest first, then the files without a date in the order found.
        model.setSort(QStringLiteral("date"));
        QCOMPARE(ids(model), (QList<int>{4, 6, 1, 2, 3, 5}));
        model.setSort(QStringLiteral("type"));
        QCOMPARE(ids(model), (QList<int>{2, 1, 4, 6, 3, 5}));
        model.setSort(QStringLiteral("colour"));
        QCOMPARE(model.sort(), QStringLiteral("type"));
        model.setSort(QStringLiteral("found"));
        QCOMPARE(ids(model), (QList<int>{1, 2, 3, 4, 5, 6}));
    }

    // Names with numbers in them sort as people count: 2 before 10.
    void namesSortByTheirNumbers()
    {
        QCollator collator;
        collator.setNumericMode(true);
        if (collator.compare(QStringLiteral("a2"), QStringLiteral("a10")) >= 0)
            QSKIP("this Qt sorts without ICU, so not by numbers");
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("numbers.jsonl"), sixFiles()));
        model.setSort(QStringLiteral("name"));
        QCOMPARE(model.rename(rowOf(model, 2), QStringLiteral("Holiday 10")), QString());
        QCOMPARE(model.rename(rowOf(model, 4), QStringLiteral("holiday 2")), QString());
        // A rename doesn't move the row while someone looks at it; the next sort does.
        model.setSort(QStringLiteral("found"));
        model.setSort(QStringLiteral("name"));
        QCOMPARE(ids(model).mid(4), (QList<int>{4, 2}));
    }

    void renaming()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("rename.jsonl"), sixFiles()));
        QSignalSpy chosen(&model, &FoundFilesModel::chosenChanged);
        const QModelIndex first = model.index(0);

        QCOMPARE(model.rename(0, QStringLiteral("  Holiday at the lake ")), QString());
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("Holiday at the lake.jpg"));
        QCOMPARE(model.data(first, FoundFilesModel::StemRole).toString(), QStringLiteral("Holiday at the lake"));
        QCOMPARE(model.data(first, FoundFilesModel::FoundNameRole).toString(), QStringLiteral("f0002048.jpg"));
        QVERIFY(model.data(first, FoundFilesModel::RenamedRole).toBool());
        // A file someone names is one they want.
        QVERIFY(model.data(first, FoundFilesModel::ChosenRole).toBool());
        QCOMPARE(model.chosenCount(), 1);
        QCOMPARE(chosen.size(), 1);

        // A name that won't do leaves the file as it was.
        QVERIFY(!model.rename(0, QStringLiteral("Lake/2019")).isEmpty());
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("Holiday at the lake.jpg"));

        // The name it was found with, or none, puts that name back; it stays chosen.
        QCOMPARE(model.rename(0, QStringLiteral("f0002048")), QString());
        QVERIFY(!model.data(first, FoundFilesModel::RenamedRole).toBool());
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("f0002048.jpg"));
        QCOMPARE(model.rename(0, QStringLiteral("Lake")), QString());
        QCOMPARE(model.rename(0, QStringLiteral("   ")), QString());
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("f0002048.jpg"));
        QCOMPARE(model.chosenCount(), 1);

        // The extension stays: the name is checked with it.
        QVERIFY(!model.rename(0, QStringLiteral("con")).isEmpty());
        QCOMPARE(model.rename(0, QStringLiteral("console")), QString());
        QCOMPARE(model.data(first, FoundFilesModel::NameRole).toString(), QStringLiteral("console.jpg"));
    }

    // The engine's own rules (recover_found), so a name the list takes is one it saves.
    void namesThatWontDo_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("fine");
        QTest::newRow("plain") << QStringLiteral("Holiday at the lake.jpg") << true;
        QTest::newRow("accents") << QStringLiteral("Été à Durban.jpg") << true;
        QTest::newRow("dots inside") << QStringLiteral("v1.2 final.docx") << true;
        QTest::newRow("starts with a dot") << QStringLiteral(".hidden") << true;
        QTest::newRow("a device's name in a word") << QStringLiteral("console.txt") << true;
        QTest::newRow("240 bytes") << QString(120, QChar(0xe9)) << true;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("dot") << QStringLiteral(".") << false;
        QTest::newRow("dot dot") << QStringLiteral("..") << false;
        QTest::newRow("241 bytes") << QString(120, QChar(0xe9)) + u'a' << false;
        QTest::newRow("slash") << QStringLiteral("a/b.jpg") << false;
        QTest::newRow("backslash") << QStringLiteral("a\\b.jpg") << false;
        QTest::newRow("colon") << QStringLiteral("10:30.jpg") << false;
        QTest::newRow("star") << QStringLiteral("*.jpg") << false;
        QTest::newRow("question mark") << QStringLiteral("why?.jpg") << false;
        QTest::newRow("quote") << QStringLiteral("\"a\".jpg") << false;
        QTest::newRow("angle brackets") << QStringLiteral("<a>.jpg") << false;
        QTest::newRow("bar") << QStringLiteral("a|b.jpg") << false;
        QTest::newRow("tab") << QStringLiteral("a\tb.jpg") << false;
        QTest::newRow("delete") << QStringLiteral("a\x7f.jpg") << false;
        QTest::newRow("ends with a dot") << QStringLiteral("photo.") << false;
        QTest::newRow("ends with a space") << QStringLiteral("photo ") << false;
        QTest::newRow("CON") << QStringLiteral("CON") << false;
        QTest::newRow("nul.txt") << QStringLiteral("nul.txt") << false;
        QTest::newRow("Com1.jpg") << QStringLiteral("Com1.jpg") << false;
        QTest::newRow("lpt9.tar.gz") << QStringLiteral("lpt9.tar.gz") << false;
    }
    void namesThatWontDo()
    {
        QFETCH(QString, name);
        QFETCH(bool, fine);
        const QString problem = FoundFilesModel::nameProblem(name);
        QVERIFY2(problem.isEmpty() == fine, qPrintable(name + u' ' + problem));
    }

    void choosing()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("choose.jsonl"), sixFiles()));
        model.setKind(QStringLiteral("photos"));
        QVERIFY(!model.allShownChosen());
        model.chooseShown(true);
        QVERIFY(model.allShownChosen());
        QCOMPARE(model.chosenCount(), 2);
        QCOMPARE(model.chosenBytes(), 350.0);
        // Chosen files stay chosen while they're out of sight.
        model.setKind(QString());
        QVERIFY(!model.allShownChosen());
        QCOMPARE(model.chosenCount(), 2);
        model.setChosen(rowOf(model, 3), true);
        model.setChosen(rowOf(model, 3), true);
        QCOMPARE(model.chosenCount(), 3);
        model.setChosen(rowOf(model, 6), false);
        QCOMPARE(model.chosenBytes(), 2300.0);
        model.chooseNone();
        QCOMPARE(model.chosenCount(), 0);
        QCOMPARE(model.chosenBytes(), 0.0);
        // Out of range: nothing happens.
        model.setChosen(-1, true);
        model.setChosen(6, true);
        QCOMPARE(model.chosenCount(), 0);
    }

    // What recover_found is given: the ids, in the order found, and a name only for a
    // file that has a new one.
    void theFilesToSave()
    {
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("save.jsonl"), sixFiles()));
        model.setSort(QStringLiteral("size"));
        model.setChosen(rowOf(model, 3), true);
        QCOMPARE(model.rename(rowOf(model, 1), QStringLiteral("Holiday")), QString());
        const QVariantList files = model.chosenFiles();
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.at(0).toMap(), (QVariantMap{{QStringLiteral("id"), 1u}, {QStringLiteral("name"), QStringLiteral("Holiday.jpg")}}));
        QCOMPARE(files.at(1).toMap(), (QVariantMap{{QStringLiteral("id"), 3u}}));

        // What was saved is marked, and no longer chosen; the engine's numbers arrive
        // as JSON's.
        model.markSaved({QVariantMap{{QStringLiteral("id"), 1.0}, {QStringLiteral("name"), QStringLiteral("Holiday (2).jpg")}},
                         QVariantMap{{QStringLiteral("id"), 3.0}, {QStringLiteral("name"), QStringLiteral("f0006144.wav")},
                                     {QStringLiteral("damaged"), true}},
                         QVariantMap{{QStringLiteral("id"), 99.0}, {QStringLiteral("name"), QStringLiteral("gone.jpg")}}});
        QCOMPARE(model.savedCount(), 2);
        QCOMPARE(model.chosenCount(), 0);
        QVERIFY(model.chosenFiles().isEmpty());
        const QModelIndex holiday = model.index(rowOf(model, 1));
        QCOMPARE(model.data(holiday, FoundFilesModel::SavedAsRole).toString(), QStringLiteral("Holiday (2).jpg"));
        QVERIFY(!model.data(holiday, FoundFilesModel::DamagedRole).toBool());
        QVERIFY(model.data(model.index(rowOf(model, 3)), FoundFilesModel::DamagedRole).toBool());
        // Saved again: still two files saved.
        model.markSaved({QVariantMap{{QStringLiteral("id"), 1.0}, {QStringLiteral("name"), QStringLiteral("Holiday.jpg")}}});
        QCOMPARE(model.savedCount(), 2);
    }

    // While a search runs, the list grows: only whole lines are read, and new files are
    // added to the rows already there rather than the list being made again.
    void readsWhatASearchAdds()
    {
        const QByteArray all = sixFiles();
        const qsizetype half = all.indexOf("f0000010.png");
        const QString path = catalogue(QStringLiteral("growing.jsonl"), all.left(half));
        FoundFilesModel model;
        setUp(model, path);
        QCOMPARE(model.total(), 5);
        model.setChosen(0, true);

        QSignalSpy reset(&model, &FoundFilesModel::modelReset);
        QSignalSpy inserted(&model, &FoundFilesModel::rowsInserted);
        model.refresh();
        QCOMPARE(model.total(), 5);
        QVERIFY(write(path, all.mid(half), QIODevice::Append));
        model.refresh();
        QCOMPARE(model.total(), 6);
        QCOMPARE(ids(model), (QList<int>{1, 2, 3, 4, 5, 6}));
        QCOMPARE(reset.size(), 0);
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(model.kindCounts().value(QStringLiteral("photos")).toInt(), 2);
        // What was chosen stays chosen.
        QCOMPARE(model.chosenCount(), 1);

        // In another order, a new file goes where it belongs.
        model.setSort(QStringLiteral("size"));
        const QByteArray more = line(7, QStringLiteral("f0012288.mov"), 1000, 1);
        QVERIFY(write(path, more, QIODevice::Append));
        reset.clear();
        model.refresh();
        QCOMPARE(reset.size(), 0);
        QCOMPARE(ids(model), (QList<int>{2, 3, 7, 5, 1, 4, 6}));

        // A line read twice isn't a second file.
        QVERIFY(write(path, more, QIODevice::Append));
        model.refresh();
        QCOMPARE(model.total(), 7);
    }

    // A list shorter than what was read is a new search's: read from the start.
    void aReplacedListIsReadAgain()
    {
        const QString path = catalogue(QStringLiteral("replaced.jsonl"), sixFiles());
        FoundFilesModel model;
        setUp(model, path);
        model.setChosen(0, true);
        QVERIFY(write(path, line(1, QStringLiteral("f0099999.gif"), 10, 0)));
        model.refresh();
        QCOMPARE(model.total(), 1);
        QCOMPARE(model.chosenCount(), 0);
        QCOMPARE(model.data(model.index(0), FoundFilesModel::NameRole).toString(), QStringLiteral("f0099999.gif"));
    }

    void aFileIsFoundByItsId()
    {
        FoundFilesModel model;
        setUp(model, catalogue(u"ids"_s, sixFiles()));
        model.setSort(u"size"_s);
        for (int id = 1; id <= 6; ++id)
            QCOMPARE(model.rowOfId(id), rowOf(model, id));
        // Not shown, or not there.
        model.setKind(u"photos"_s);
        QCOMPARE(model.rowOfId(2), -1);
        QCOMPARE(model.rowOfId(99), -1);
    }

    // The engine notes each file it saves in saved.jsonl, beside the list, with the
    // folder it went to: the list shows those as saved, and no longer chosen, whenever
    // it's read. Only whole lines count.
    void whatWasSavedIsReadFromBesideTheList()
    {
        const QString path = catalogue(u"saved"_s, sixFiles());
        const QString saved = besideIt(path, u"saved.jsonl"_s);
        {
            FoundFilesModel model;
            setUp(model, path);
            model.setChosen(rowOf(model, 1), true);
            model.setChosen(rowOf(model, 4), true);
            QVERIFY(write(saved, R"({"id":1,"name":"Holiday.jpg","folder":"/media/stick/Photos"})"
                                 "\n"
                                 R"({"id":4,"na)"));
            model.refresh();
            QCOMPARE(model.savedCount(), 1);
            const QModelIndex one = model.index(rowOf(model, 1));
            QCOMPARE(model.data(one, FoundFilesModel::SavedAsRole).toString(), u"Holiday.jpg"_s);
            QCOMPARE(model.data(one, FoundFilesModel::SavedInRole).toString(), u"/media/stick/Photos"_s);
            QVERIFY(!model.data(one, FoundFilesModel::ChosenRole).toBool());
            QCOMPARE(model.chosenCount(), 1);
            QVERIFY(write(saved, R"(me":"f0008192.pdf","damaged":true,"folder":"/media/stick/Photos"})"
                                 "\n",
                          QIODevice::Append));
            model.refresh();
            QCOMPARE(model.savedCount(), 2);
            QCOMPARE(model.chosenCount(), 0);
            QVERIFY(model.data(model.index(rowOf(model, 4)), FoundFilesModel::DamagedRole).toBool());
        }
        // Read again, as after a restart.
        FoundFilesModel again;
        setUp(again, path);
        QCOMPARE(again.savedCount(), 2);
        QCOMPARE(again.chosenCount(), 0);
        QCOMPARE(again.data(again.index(rowOf(again, 1)), FoundFilesModel::SavedAsRole).toString(), u"Holiday.jpg"_s);
    }

    // The files chosen and their new names are kept beside the list (choices.json),
    // written a moment after a change and when the list goes, so they're there when
    // the search is looked at again.
    void choicesAreKeptBesideTheList()
    {
        const QString path = catalogue(u"choices"_s, sixFiles());
        const QString choices = besideIt(path, u"choices.json"_s);
        {
            FoundFilesModel model;
            setUp(model, path);
            model.setChosen(rowOf(model, 2), true);
            QTRY_VERIFY(QFile::exists(choices));
            QCOMPARE(model.rename(rowOf(model, 4), u"Tax return"_s), QString());
        }
        FoundFilesModel again;
        setUp(again, path);
        QCOMPARE(again.chosenCount(), 2);
        QCOMPARE(again.data(again.index(again.rowOfId(4)), FoundFilesModel::NameRole).toString(), u"Tax return.pdf"_s);
        QCOMPARE(again.chosenFiles(),
                 (QVariantList{QVariantMap{{u"id"_s, 2u}}, QVariantMap{{u"id"_s, 4u}, {u"name"_s, u"Tax return.pdf"_s}}}));
        again.chooseNone();
        again.saveChoices();
        FoundFilesModel cleared;
        setUp(cleared, path);
        QCOMPARE(cleared.chosenCount(), 0);
        // The name stays.
        QCOMPARE(cleared.data(cleared.index(cleared.rowOfId(4)), FoundFilesModel::NameRole).toString(), u"Tax return.pdf"_s);
    }

    // Choices for files a list doesn't have yet (the search hadn't listed them when it
    // was read) wait for them, and aren't lost when the choices are written meanwhile.
    // A name that won't do is left out.
    void choicesWaitForTheirFiles()
    {
        const QByteArray all = sixFiles();
        // Three whole lines, and part of the fourth.
        const qsizetype half = all.indexOf("f0008192.pdf");
        const QString path = catalogue(u"waiting"_s, all.left(half));
        QVERIFY(write(besideIt(path, u"choices.json"_s),
                      R"({"chosen":[2,5],"names":{"5":"Old letters","6":"bad/name"},"saved":0})"));
        FoundFilesModel model;
        setUp(model, path);
        QCOMPARE(model.total(), 3);
        QCOMPARE(model.chosenCount(), 1);
        model.setChosen(rowOf(model, 1), true);
        model.saveChoices();
        QVERIFY(write(path, all.mid(half), QIODevice::Append));
        model.refresh();
        QCOMPARE(model.total(), 6);
        QCOMPARE(ids(model), (QList<int>{1, 2, 3, 4, 5, 6}));
        QCOMPARE(model.chosenCount(), 3);
        QCOMPARE(model.data(model.index(rowOf(model, 5)), FoundFilesModel::NameRole).toString(), u"Old letters.zip"_s);
        QCOMPARE(model.data(model.index(rowOf(model, 6)), FoundFilesModel::NameRole).toString(), u"f0000010.png"_s);
    }

    // A file saved and then chosen again, to save another copy somewhere else, stays
    // chosen when the list is read again; a save the choices never took in (Salvor quit
    // while saving) still unchooses its files.
    void aSavedFileChosenAgainStaysChosen()
    {
        const QString path = catalogue(u"again"_s, sixFiles());
        const QString saved = besideIt(path, u"saved.jsonl"_s);
        {
            FoundFilesModel model;
            setUp(model, path);
            model.setChosen(rowOf(model, 1), true);
            QVERIFY(write(saved, R"({"id":1,"name":"f0002048.jpg","folder":"/media/a"})"
                                 "\n"));
            model.markSaved({QVariantMap{{u"id"_s, 1.0}, {u"name"_s, u"f0002048.jpg"_s}}}, u"/media/a"_s);
            QCOMPARE(model.chosenCount(), 0);
            QCOMPARE(model.data(model.index(rowOf(model, 1)), FoundFilesModel::SavedInRole).toString(), u"/media/a"_s);
            model.setChosen(rowOf(model, 1), true);
            model.setChosen(rowOf(model, 3), true);
        }
        {
            FoundFilesModel again;
            setUp(again, path);
            QCOMPARE(again.savedCount(), 1);
            QCOMPARE(again.chosenCount(), 2);
        }
        QVERIFY(write(saved, R"({"id":3,"name":"f0006144.wav","folder":"/media/b"})"
                             "\n",
                      QIODevice::Append));
        FoundFilesModel later;
        setUp(later, path);
        QCOMPARE(later.savedCount(), 2);
        QCOMPARE(later.chosenCount(), 1);
        QVERIFY(later.data(later.index(rowOf(later, 1)), FoundFilesModel::ChosenRole).toBool());
    }

    // Lines that aren't a file's are left out, not shown as nameless rows.
    void linesThatArentFiles()
    {
        const QByteArray lines = QByteArrayLiteral("not json\n{}\n{\"id\":0,\"name\":\"zero.jpg\"}\n{\"id\":5}\n")
                                 + line(2, QStringLiteral("f0004096.avi"), 5000, 1);
        FoundFilesModel model;
        setUp(model, catalogue(QStringLiteral("odd.jsonl"), lines));
        QCOMPARE(ids(model), QList<int>{2});

        // No list, or one that isn't there: an empty list.
        model.setCatalogue(m_dir.filePath(QStringLiteral("not-there.jsonl")));
        QCOMPARE(model.total(), 0);
        model.setCatalogue(QString());
        QCOMPARE(model.total(), 0);
        model.refresh();
        QCOMPARE(model.total(), 0);
    }
};

QTEST_GUILESS_MAIN(FoundTest)
#include "tst_found.moc"
