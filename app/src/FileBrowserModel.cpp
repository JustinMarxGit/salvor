// SPDX-License-Identifier: GPL-3.0-or-later
#include "FileBrowserModel.h"

#include <QDateTime>
#include <QRegularExpression>

#include <algorithm>

// Names as people read them, the same in every locale: case doesn't matter, and numbers
// go by their value, so IMG_9 comes before IMG_10. Ties go by case, so the order is fixed.
static int naturalCompare(const QString &a, const QString &b)
{
    const QString x = a.toCaseFolded();
    const QString y = b.toCaseFolded();
    qsizetype i = 0;
    qsizetype j = 0;
    while (i < x.size() && j < y.size()) {
        if (x.at(i).isDigit() && y.at(j).isDigit()) {
            qsizetype ei = i;
            qsizetype ej = j;
            while (ei < x.size() && x.at(ei).isDigit())
                ei++;
            while (ej < y.size() && y.at(ej).isDigit())
                ej++;
            // Leading zeros don't change the value.
            qsizetype si = i;
            qsizetype sj = j;
            while (si < ei - 1 && x.at(si) == u'0')
                si++;
            while (sj < ej - 1 && y.at(sj) == u'0')
                sj++;
            if (ei - si != ej - sj)
                return ei - si < ej - sj ? -1 : 1;
            const int digits = QStringView(x).mid(si, ei - si).compare(QStringView(y).mid(sj, ej - sj));
            if (digits != 0)
                return digits;
            i = ei;
            j = ej;
            continue;
        }
        if (x.at(i) != y.at(j))
            return x.at(i) < y.at(j) ? -1 : 1;
        i++;
        j++;
    }
    if (i < x.size() || j < y.size())
        return i < x.size() ? 1 : -1;
    return a.compare(b);
}

// What a tick is kept by: the path from the root, or for a deleted NTFS file the
// record it's in (two deleted files can have had the same name).
static QString keyOf(const QVariantMap &e)
{
    const QString key = e.value(QStringLiteral("key")).toString();
    return key.isEmpty() ? e.value(QStringLiteral("path")).toString() : key;
}

FileBrowserModel::FileBrowserModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int FileBrowserModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant FileBrowserModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const QVariantMap &e = m_rows.at(index.row());
    switch (role) {
    case NameRole: return e.value(QStringLiteral("name"));
    case InodeRole: return e.value(QStringLiteral("inode"));
    case KindRole: return e.value(QStringLiteral("kind"));
    case SizeRole: return e.value(QStringLiteral("size"), 0);
    case DateRole: {
        const qint64 t = e.value(QStringLiteral("time")).toLongLong();
        return t > 0 ? QVariant(QDateTime::fromSecsSinceEpoch(t)) : QVariant();
    }
    case DeletedRole: return e.value(QStringLiteral("deleted")).toBool();
    case StreamRole: return e.value(QStringLiteral("stream")).toBool();
    case PathRole: return e.value(QStringLiteral("path"));
    case ChosenRole: return m_chosen.contains(keyOf(e));
    case FolderRole: return e.value(QStringLiteral("folder"), QString());
    default: return {};
    }
}

QHash<int, QByteArray> FileBrowserModel::roleNames() const
{
    return {{NameRole, "name"}, {InodeRole, "inode"}, {KindRole, "kind"}, {SizeRole, "size"},
            {DateRole, "date"}, {DeletedRole, "deleted"}, {StreamRole, "stream"}, {PathRole, "path"},
            {ChosenRole, "chosen"}, {FolderRole, "parentName"}};
}

QString FileBrowserModel::childPath(const QString &folder, const QString &name)
{
    return (folder.isEmpty() || folder == QLatin1String("/") ? QStringLiteral("/") : folder + QLatin1Char('/')) + name;
}

void FileBrowserModel::show(const QString &folder, const QVariantList &entries)
{
    beginResetModel();
    m_folder = folder.isEmpty() ? QStringLiteral("/") : folder;
    m_rows.clear();
    for (const QVariant &v : entries) {
        QVariantMap e = v.toMap();
        e.insert(QStringLiteral("path"), childPath(m_folder, e.value(QStringLiteral("name")).toString()));
        m_rows.append(e);
    }
    arrange();
    endResetModel();
    emit entriesChanged();
    emit chosenChanged();
}

void FileBrowserModel::showDeleted(const QVariantList &entries)
{
    beginResetModel();
    m_folder = QString();
    m_rows.clear();
    for (const QVariant &v : entries) {
        QVariantMap e = v.toMap();
        // Each is copied by itself into its old folder's name, if it had one.
        const QString parent = e.value(QStringLiteral("folder")).toString();
        const bool named = !parent.isEmpty() && parent != QLatin1String(".") && !parent.contains(QLatin1Char('/'));
        e.insert(QStringLiteral("path"), childPath(named ? QLatin1Char('/') + parent : QString(),
                                                   e.value(QStringLiteral("name")).toString()));
        e.insert(QStringLiteral("key"), QStringLiteral("#%1").arg(e.value(QStringLiteral("inode")).toLongLong()));
        e.insert(QStringLiteral("deleted"), true);
        e.insert(QStringLiteral("undelete"), true);
        m_rows.append(e);
    }
    arrange();
    endResetModel();
    emit entriesChanged();
    emit chosenChanged();
}

void FileBrowserModel::clear()
{
    beginResetModel();
    m_rows.clear();
    m_folder = QStringLiteral("/");
    endResetModel();
    m_chosen.clear();
    emit entriesChanged();
    emit chosenChanged();
}

void FileBrowserModel::setSort(const QString &sort)
{
    if (sort == m_sort || (sort != QLatin1String("name") && sort != QLatin1String("size") && sort != QLatin1String("date")))
        return;
    m_sort = sort;
    beginResetModel();
    arrange();
    endResetModel();
    emit entriesChanged();
}

void FileBrowserModel::arrange()
{
    const QString sort = m_sort;
    std::stable_sort(m_rows.begin(), m_rows.end(), [&](const QVariantMap &a, const QVariantMap &b) {
        const bool fa = a.value(QStringLiteral("kind")) == QLatin1String("folder");
        const bool fb = b.value(QStringLiteral("kind")) == QLatin1String("folder");
        if (fa != fb)
            return fa;
        if (sort == QLatin1String("size")) {
            const qint64 sa = a.value(QStringLiteral("size")).toLongLong();
            const qint64 sb = b.value(QStringLiteral("size")).toLongLong();
            if (sa != sb)
                return sa > sb;
        } else if (sort == QLatin1String("date")) {
            const qint64 ta = a.value(QStringLiteral("time")).toLongLong();
            const qint64 tb = b.value(QStringLiteral("time")).toLongLong();
            if (ta != tb)
                return ta > tb;
        }
        return naturalCompare(a.value(QStringLiteral("name")).toString(), b.value(QStringLiteral("name")).toString()) < 0;
    });
}

int FileBrowserModel::deletedCount() const
{
    return int(std::count_if(m_rows.cbegin(), m_rows.cend(),
                             [](const QVariantMap &e) { return e.value(QStringLiteral("deleted")).toBool(); }));
}

int FileBrowserModel::chosenFolders() const
{
    return int(std::count_if(m_chosen.cbegin(), m_chosen.cend(),
                             [](const QVariantMap &e) { return e.value(QStringLiteral("kind")) == QLatin1String("folder"); }));
}

double FileBrowserModel::chosenBytes() const
{
    double bytes = 0;
    for (const QVariantMap &e : m_chosen)
        bytes += e.value(QStringLiteral("size")).toDouble();
    return bytes;
}

bool FileBrowserModel::allShownChosen() const
{
    if (m_rows.isEmpty())
        return false;
    return std::all_of(m_rows.cbegin(), m_rows.cend(),
                       [this](const QVariantMap &e) { return m_chosen.contains(keyOf(e)); });
}

int FileBrowserModel::chosenElsewhere() const
{
    int here = 0;
    for (const QVariantMap &e : m_rows) {
        if (m_chosen.contains(keyOf(e)))
            here++;
    }
    return int(m_chosen.size()) - here;
}

QVariantMap FileBrowserModel::entry(int row) const
{
    if (row < 0 || row >= m_rows.size())
        return {};
    QVariantMap e = m_rows.at(row);
    e.insert(QStringLiteral("chosen"), m_chosen.contains(keyOf(e)));
    return e;
}

// copy_files's item for an entry: only links and devices are left out (TestDisk
// doesn't copy them either).
QVariantMap FileBrowserModel::item(const QVariantMap &e)
{
    QVariantMap item;
    for (const char *key : {"inode", "name", "kind", "size", "time", "mode", "path"}) {
        const QString k = QString::fromLatin1(key);
        if (e.contains(k))
            item.insert(k, e.value(k));
    }
    for (const char *key : {"deleted", "stream", "undelete"}) {
        if (e.value(QString::fromLatin1(key)).toBool())
            item.insert(QString::fromLatin1(key), true);
    }
    return item;
}

static bool copyable(const QVariantMap &e)
{
    const QString kind = e.value(QStringLiteral("kind")).toString();
    return kind == QLatin1String("file") || kind == QLatin1String("folder");
}

void FileBrowserModel::setChosen(int row, bool chosen)
{
    if (row < 0 || row >= m_rows.size() || !copyable(m_rows.at(row)))
        return;
    const QString key = keyOf(m_rows.at(row));
    if (chosen == m_chosen.contains(key))
        return;
    if (chosen)
        m_chosen.insert(key, item(m_rows.at(row)));
    else
        m_chosen.remove(key);
    emit dataChanged(index(row), index(row), {ChosenRole});
    emit chosenChanged();
}

void FileBrowserModel::chooseShown(bool chosen)
{
    for (const QVariantMap &e : std::as_const(m_rows)) {
        if (!copyable(e))
            continue;
        if (chosen)
            m_chosen.insert(keyOf(e), item(e));
        else
            m_chosen.remove(keyOf(e));
    }
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(int(m_rows.size()) - 1), {ChosenRole});
    emit chosenChanged();
}

void FileBrowserModel::chooseNone()
{
    m_chosen.clear();
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(int(m_rows.size()) - 1), {ChosenRole});
    emit chosenChanged();
}

int FileBrowserModel::chooseMatching(const QString &pattern, bool chosen)
{
    const QString text = pattern.trimmed();
    if (text.isEmpty())
        return 0;
    const bool wildcard = text.contains(QLatin1Char('*')) || text.contains(QLatin1Char('?'));
    // The whole name must match, and * and ? match any character: these are names, not paths.
    const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(text, QRegularExpression::NonPathWildcardConversion),
                                QRegularExpression::CaseInsensitiveOption);
    int matched = 0;
    for (const QVariantMap &e : std::as_const(m_rows)) {
        const QString name = e.value(QStringLiteral("name")).toString();
        const bool match = wildcard ? re.match(name).hasMatch() : name.contains(text, Qt::CaseInsensitive);
        if (!match || !copyable(e))
            continue;
        matched++;
        if (chosen)
            m_chosen.insert(keyOf(e), item(e));
        else
            m_chosen.remove(keyOf(e));
    }
    if (matched > 0) {
        emit dataChanged(index(0), index(int(m_rows.size()) - 1), {ChosenRole});
        emit chosenChanged();
    }
    return matched;
}

int FileBrowserModel::find(const QString &text, int from, bool backwards) const
{
    const QString wanted = text.trimmed();
    const int n = int(m_rows.size());
    if (wanted.isEmpty() || n == 0)
        return -1;
    for (int step = 1; step <= n; step++) {
        const int row = ((from + (backwards ? -step : step)) % n + n) % n;
        if (m_rows.at(row).value(QStringLiteral("name")).toString().contains(wanted, Qt::CaseInsensitive))
            return row;
    }
    return -1;
}

QVariantList FileBrowserModel::chosenItems() const
{
    QList<QVariantMap> chosen = m_chosen.values();
    // By path, so a folder comes before what's inside it.
    std::sort(chosen.begin(), chosen.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("path")).toString() < b.value(QStringLiteral("path")).toString();
    });
    QVariantList items;
    QStringList folders;
    for (const QVariantMap &e : std::as_const(chosen)) {
        const QString path = e.value(QStringLiteral("path")).toString();
        const bool inside = std::any_of(folders.cbegin(), folders.cend(),
                                        [&](const QString &f) { return path.startsWith(f + QLatin1Char('/')); });
        if (inside)
            continue;
        if (e.value(QStringLiteral("kind")) == QLatin1String("folder"))
            folders.append(path);
        items.append(e);
    }
    return items;
}

QVariantList FileBrowserModel::itemsFor(int row) const
{
    if (row < 0 || row >= m_rows.size() || !copyable(m_rows.at(row)))
        return {};
    return {item(m_rows.at(row))};
}
