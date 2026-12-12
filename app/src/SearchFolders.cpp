// SPDX-License-Identifier: GPL-3.0-or-later
#include "SearchFolders.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "Desktop.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

const QString kNote = QStringLiteral("search.json");
const QString kCatalogue = QStringLiteral("found.jsonl");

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
                              const QString &sourceName, const QStringList &keep) const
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
    const QJsonObject note{{QStringLiteral("salvor"), QStringLiteral("search")},
                           {QStringLiteral("source"), source},
                           {QStringLiteral("source_name"), sourceName},
                           {QStringLiteral("started"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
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
    // The drive's earlier searches, which this one replaces.
    for (const auto &[other, otherNote] : searches(places())) {
        if (!same(other, folder) && !kept(other, keep) && otherNote.value(QStringLiteral("source")).toString() == source)
            remove(other, QStringLiteral("the drive is being searched again"));
    }
    AppLog::write(QStringLiteral("search folder %1").arg(folder));
    return QDir::toNativeSeparators(folder);
}

void SearchFolders::finish(const QString &folder, const QVariantMap &finished) const
{
    QJsonObject note = readNote(folder);
    if (note.isEmpty())
        return;
    QJsonObject end;
    for (const char *key : {"result", "files", "bytes", "elapsed"}) {
        const QString k = QString::fromLatin1(key);
        if (finished.contains(k))
            end.insert(k, QJsonValue::fromVariant(finished.value(k)));
    }
    note.insert(QStringLiteral("finished"), end);
    if (!writeNote(folder, note))
        AppLog::write(QStringLiteral("couldn't note the end of the search in %1").arg(folder));
}

QVariantMap SearchFolders::latest(const QString &source) const
{
    QVariantMap best;
    QDateTime bestStart;
    for (const auto &[folder, note] : searches(places())) {
        if (note.value(QStringLiteral("source")).toString() != source)
            continue;
        const QString catalogue = QDir(folder).filePath(kCatalogue);
        const QDateTime when = started(note);
        if (!QFileInfo(catalogue).isFile() || !when.isValid() || (bestStart.isValid() && when <= bestStart))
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
