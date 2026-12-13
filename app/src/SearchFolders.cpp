// SPDX-License-Identifier: GPL-3.0-or-later
#include "SearchFolders.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "Desktop.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

const QString kNote = QStringLiteral("search.json");
const QString kCatalogue = QStringLiteral("found.jsonl");
// PhotoRec's notes of where a scan stopped (docs/protocol.md, deep_scan's resume_from).
const QString kSession = QStringLiteral("photorec.ses");

QJsonObject readNote(const QString &folder)
{
    QFile file(QDir(folder).filePath(kNote));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return {};
    const QJsonObject note = QJsonDocument::fromJson(file.readAll()).object();
    return note.value(QStringLiteral("salvor")).toString() == QStringLiteral("search") ? note : QJsonObject{};
}

bool writeNote(const QString &folder, const QJsonObject &note)
{
    QSaveFile file(QDir(folder).filePath(kNote));
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(note).toJson()) > 0 && file.commit();
}

QDateTime started(const QJsonObject &note)
{
    return QDateTime::fromString(note.value(QStringLiteral("started")).toString(), Qt::ISODate);
}

bool same(const QString &a, const QString &b)
{
    return QDir::cleanPath(QFileInfo(a).absoluteFilePath()) == QDir::cleanPath(QFileInfo(b).absoluteFilePath());
}

bool kept(const QString &folder, const QStringList &keep)
{
    return std::any_of(keep.cbegin(), keep.cend(), [&folder](const QString &k) { return same(folder, k); });
}

// The search folders in these places, each with its note: only folders Salvor made are
// ever touched.
QList<QPair<QString, QJsonObject>> searches(const QStringList &places)
{
    QList<QPair<QString, QJsonObject>> found;
    for (const QString &place : places) {
        const QDir dir(place);
        for (const QString &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString folder = dir.filePath(name);
            const QJsonObject note = readNote(folder);
            if (!note.isEmpty())
                found.append({folder, note});
        }
    }
    return found;
}

// How many places chosen for searches Salvor remembers.
constexpr int kPlaces = 10;

QString text(const QVariant &value)
{
    return value.isNull() ? QString() : value.toString().trimmed();
}

// Whether a search (its note) is of this drive: see SearchFolders::latest().
bool ofDrive(const QJsonObject &note, const QString &source, const QVariantMap &drive)
{
    const double size = drive.value(QStringLiteral("size")).toDouble();
    const double noted = note.value(QStringLiteral("size")).toDouble();
    if (size > 0 && noted > 0 && size != noted)
        return false;
    const QString model = text(drive.value(QStringLiteral("model")));
    const QString notedModel = note.value(QStringLiteral("model")).toString();
    if (!model.isEmpty() && !notedModel.isEmpty() && model != notedModel)
        return false;
    const QString serial = text(drive.value(QStringLiteral("serial")));
    const QString notedSerial = note.value(QStringLiteral("serial")).toString();
    if (!serial.isEmpty() && !notedSerial.isEmpty())
        return serial == notedSerial;
    return note.value(QStringLiteral("source")).toString() == source;
}

// Whether a search listed any files: a found.jsonl with something in it.
bool listedAny(const QString &folder)
{
    QFile file(QDir(folder).filePath(kCatalogue));
    return file.open(QIODevice::ReadOnly) && file.size() > 0;
}

bool canCarryOn(const QString &folder)
{
    return QFileInfo(QDir(folder).filePath(kSession)).isFile();
}

// Which drive a search or scan is of, as search.json notes it.
QJsonObject driveNote(const QString &source, const QString &sourceName, const QVariantMap &drive)
{
    QJsonObject note{{QStringLiteral("salvor"), QStringLiteral("search")},
                     {QStringLiteral("source"), source},
                     {QStringLiteral("source_name"), sourceName},
                     {QStringLiteral("started"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    if (drive.value(QStringLiteral("size")).toDouble() > 0)
        note.insert(QStringLiteral("size"), drive.value(QStringLiteral("size")).toDouble());
    for (const char *key : {"model", "serial"}) {
        const QString value = text(drive.value(QString::fromLatin1(key)));
        if (!value.isEmpty())
            note.insert(QString::fromLatin1(key), value);
    }
    return note;
}

// Scans that save every file, newest first: each a drive note with its folder and request.
QJsonArray scanNotes()
{
    return QJsonDocument::fromJson(AppSettings().scanNotes().toUtf8()).array();
}

void setScanNotes(const QJsonArray &notes)
{
    AppSettings().setScanNotes(QString::fromUtf8(QJsonDocument(notes).toJson(QJsonDocument::Compact)));
}

bool remove(const QString &folder, const QString &why)
{
    const bool gone = QDir(folder).removeRecursively();
    AppLog::write(gone ? QStringLiteral("removed the search folder %1 (%2)").arg(folder, why)
                       : QStringLiteral("couldn't remove the search folder %1").arg(folder));
    return gone;
}

} // namespace

SearchFolders::SearchFolders(QObject *parent) : QObject(parent) {}

QString SearchFolders::root() const
{
    const QString dev = qEnvironmentVariable("SALVOR_DEV_DEEPSCAN_FOLDER");
    QString base;
    if (!dev.isEmpty())
        base = dev;
    else if (AppSettings::portableMode())
        base = AppSettings::installRoot();
    else
        base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return QDir::toNativeSeparators(QDir(base).filePath(QStringLiteral("searches")));
}

QStringList SearchFolders::places() const
{
    QStringList all{root()};
    for (const QString &place : AppSettings().searchPlaces()) {
        if (!kept(place, all))
            all << place;
    }
    return all;
}

QString SearchFolders::holding(const QString &path)
{
    if (path.isEmpty())
        return {};
    QString folder = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (;;) {
        if (!readNote(folder).isEmpty())
            return QDir::toNativeSeparators(folder);
        const QString up = QFileInfo(folder).path();
        if (up == folder)
            return {};
        folder = up;
    }
}

QVariantMap SearchFolders::placeInfo(const QString &place, const QString &source) const
{
    const QString folder = place.isEmpty() ? root() : place;
    // The cache's folder may not be there yet: what matters is the drive it would be on.
    QString existing = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    while (!QFileInfo(existing).isDir()) {
        const QString up = QFileInfo(existing).path();
        if (up == existing)
            break;
        existing = up;
    }
    QVariantMap info = Desktop::inspectFolder(existing, source);
    info.insert(QStringLiteral("folder"), folder);
    if (!info.contains(QStringLiteral("problem")) && info.contains(QStringLiteral("free"))
        && info.value(QStringLiteral("free")).toDouble() < double(kMinimumRoom))
        info.insert(QStringLiteral("problem"),
                    tr("Salvor needs at least 1 GB free there while it searches: it checks each file it finds there "
                       "before listing it. Choose a place on a drive with more room."));
    return info;
}

QString SearchFolders::create(const QString &place, const QString &name, const QString &source,
                              const QString &sourceName, const QVariantMap &drive) const
{
    const QDir base(place.isEmpty() ? root() : place);
    if (!base.mkpath(QStringLiteral("."))) {
        AppLog::write(QStringLiteral("couldn't make the folder %1").arg(base.path()));
        return {};
    }
    QString folder;
    for (int n = 1; n < 1000 && folder.isEmpty(); ++n) {
        const QString candidate = base.filePath(n == 1 ? name : QStringLiteral("%1 (%2)").arg(name).arg(n));
        if (!QFileInfo::exists(candidate) && QDir().mkdir(candidate))
            folder = candidate;
    }
    const QJsonObject note = driveNote(source, sourceName, drive);
    if (folder.isEmpty() || !writeNote(folder, note)) {
        AppLog::write(QStringLiteral("couldn't make a search folder in %1").arg(base.path()));
        if (!folder.isEmpty())
            QDir().rmdir(folder);
        return {};
    }
    if (!place.isEmpty() && !same(place, root())) {
        AppSettings settings;
        QStringList chosen = settings.searchPlaces();
        chosen.removeIf([&place](const QString &p) { return same(p, place); });
        chosen.prepend(QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(place).absoluteFilePath())));
        while (chosen.size() > kPlaces)
            chosen.removeLast();
        settings.setSearchPlaces(chosen);
    }
    AppLog::write(QStringLiteral("search folder %1").arg(folder));
    return QDir::toNativeSeparators(folder);
}

void SearchFolders::finish(const QString &folder, const QVariantMap &finished, const QStringList &keep) const
{
    QJsonObject end;
    for (const char *key : {"result", "files", "bytes", "elapsed"}) {
        const QString k = QString::fromLatin1(key);
        if (finished.contains(k))
            end.insert(k, QJsonValue::fromVariant(finished.value(k)));
    }
    QJsonObject note = readNote(folder);
    if (note.isEmpty()) {
        // A scan that saves every file: noted while it can carry on.
        QJsonArray notes = scanNotes();
        for (qsizetype i = 0; i < notes.size(); ++i) {
            QJsonObject scan = notes.at(i).toObject();
            if (!same(scan.value(QStringLiteral("folder")).toString(), folder))
                continue;
            if (canCarryOn(folder)) {
                scan.insert(QStringLiteral("finished"), end);
                notes.replace(i, scan);
            } else {
                notes.removeAt(i);
            }
            setScanNotes(notes);
            break;
        }
        return;
    }
    // A search that found nothing (or couldn't start) leaves nothing to come back to,
    // unless it stopped and can carry on; the drive's earlier searches, which may have
    // found something, stay.
    if (!listedAny(folder) && !canCarryOn(folder)) {
        remove(folder, QStringLiteral("nothing was found"));
        return;
    }
    note.insert(QStringLiteral("finished"), end);
    if (!listedAny(folder)) {
        if (!writeNote(folder, note))
            AppLog::write(QStringLiteral("couldn't note the end of the search in %1").arg(folder));
        return;
    }
    if (!writeNote(folder, note))
        AppLog::write(QStringLiteral("couldn't note the end of the search in %1").arg(folder));
    // The drive's earlier searches, which this one replaces.
    const QString source = note.value(QStringLiteral("source")).toString();
    const QVariantMap drive = note.toVariantMap();
    for (const auto &[other, otherNote] : searches(places())) {
        if (!same(other, folder) && !kept(other, keep) && ofDrive(otherNote, source, drive))
            remove(other, QStringLiteral("the drive was searched again"));
    }
}

void SearchFolders::discard(const QString &folder) const
{
    if (!readNote(folder).isEmpty() && !listedAny(folder) && !canCarryOn(folder))
        remove(folder, QStringLiteral("the search didn't start"));
}

void SearchFolders::noteScan(const QVariantMap &request, const QString &sourceName, const QVariantMap &drive) const
{
    const QString folder = request.value(QStringLiteral("destination")).toString();
    const QJsonObject asked = QJsonObject::fromVariantMap(request);
    if (request.value(QStringLiteral("save")).toString() == QStringLiteral("list")) {
        QJsonObject note = readNote(folder);
        if (note.isEmpty())
            return;
        note.insert(QStringLiteral("request"), asked);
        note.remove(QStringLiteral("finished"));
        if (!writeNote(folder, note))
            AppLog::write(QStringLiteral("couldn't note the search's settings in %1").arg(folder));
        return;
    }
    QJsonObject note = driveNote(request.value(QStringLiteral("path")).toString(), sourceName, drive);
    note.insert(QStringLiteral("folder"), QDir::toNativeSeparators(folder));
    note.insert(QStringLiteral("request"), asked);
    QJsonArray notes = scanNotes();
    for (qsizetype i = notes.size() - 1; i >= 0; --i) {
        if (same(notes.at(i).toObject().value(QStringLiteral("folder")).toString(), folder))
            notes.removeAt(i);
    }
    notes.prepend(note);
    while (notes.size() > kScans)
        notes.removeLast();
    setScanNotes(notes);
}

QVariantMap SearchFolders::stopped(const QString &source, const QVariantMap &drive) const
{
    QList<QPair<QString, QJsonObject>> candidates = searches(places());
    for (const QJsonValue &value : scanNotes())
        candidates.append({value.toObject().value(QStringLiteral("folder")).toString(), value.toObject()});
    QVariantMap best;
    QDateTime bestStart;
    for (const auto &[folder, note] : candidates) {
        const QJsonObject request = note.value(QStringLiteral("request")).toObject();
        const QDateTime when = started(note);
        if (request.isEmpty() || !when.isValid() || !ofDrive(note, source, drive) || !canCarryOn(folder)
            || (bestStart.isValid() && when <= bestStart))
            continue;
        bestStart = when;
        best = QVariantMap{{QStringLiteral("folder"), QDir::toNativeSeparators(folder)},
                           {QStringLiteral("request"), request.toVariantMap()},
                           {QStringLiteral("started"), when},
                           {QStringLiteral("listed"), request.value(QStringLiteral("save")).toString() == QStringLiteral("list")},
                           {QStringLiteral("result"),
                            note.value(QStringLiteral("finished")).toObject().value(QStringLiteral("result")).toString()}};
    }
    return best;
}

void SearchFolders::forgetScan(const QString &folder) const
{
    // A search folder is Salvor's own: PhotoRec's notes go, and so does the folder when
    // it listed nothing. A scan that saved every file is the person's folder: only
    // Salvor's note of it goes.
    if (!readNote(folder).isEmpty()) {
        QFile::remove(QDir(folder).filePath(kSession));
        if (!listedAny(folder))
            remove(folder, QStringLiteral("the stopped search was forgotten"));
        return;
    }
    QJsonArray notes = scanNotes();
    for (qsizetype i = notes.size() - 1; i >= 0; --i) {
        if (same(notes.at(i).toObject().value(QStringLiteral("folder")).toString(), folder))
            notes.removeAt(i);
    }
    setScanNotes(notes);
}

QVariantMap SearchFolders::latest(const QString &source, const QVariantMap &drive) const
{
    QVariantMap best;
    QDateTime bestStart;
    for (const auto &[folder, note] : searches(places())) {
        if (!ofDrive(note, source, drive))
            continue;
        const QString catalogue = QDir(folder).filePath(kCatalogue);
        const QDateTime when = started(note);
        if (!listedAny(folder) || !when.isValid() || (bestStart.isValid() && when <= bestStart))
            continue;
        const QJsonObject end = note.value(QStringLiteral("finished")).toObject();
        bestStart = when;
        best = QVariantMap{{QStringLiteral("folder"), QDir::toNativeSeparators(folder)},
                           {QStringLiteral("catalogue"), QDir::toNativeSeparators(catalogue)},
                           {QStringLiteral("started"), when},
                           {QStringLiteral("files"), end.value(QStringLiteral("files")).toInt()},
                           {QStringLiteral("result"), end.value(QStringLiteral("result")).toString()}};
    }
    return best;
}

int SearchFolders::tidy(const QStringList &keep) const
{
    const QDateTime limit = QDateTime::currentDateTimeUtc().addDays(-kKeepDays);
    int removed = 0;
    for (const auto &[folder, note] : searches(places())) {
        const QDateTime when = started(note);
        if (when.isValid() && when < limit && !kept(folder, keep)
            && remove(folder, QStringLiteral("more than %1 days old").arg(kKeepDays)))
            ++removed;
    }
    // A chosen place that's there and holds no search has done its job. One that isn't
    // there may be on a drive that's unplugged: it's kept, to be tidied when it's back.
    AppSettings settings;
    QStringList chosen = settings.searchPlaces();
    const qsizetype before = chosen.size();
    chosen.removeIf([](const QString &place) { return QFileInfo(place).isDir() && searches({place}).isEmpty(); });
    if (chosen.size() != before)
        settings.setSearchPlaces(chosen);
    return removed;
}
