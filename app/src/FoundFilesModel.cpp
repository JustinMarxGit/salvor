// SPDX-License-Identifier: GPL-3.0-or-later
#include "FoundFilesModel.h"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <algorithm>

namespace {

// Above this many new files at once, the list is made again rather than added to row
// by row.
constexpr int kRebuildAbove = 500;

const QStringList kSortings{QStringLiteral("found"), QStringLiteral("name"), QStringLiteral("size"),
                            QStringLiteral("date"), QStringLiteral("type")};

} // namespace

const QStringList FoundFilesModel::kinds{QStringLiteral("photos"), QStringLiteral("video"), QStringLiteral("audio"),
                                         QStringLiteral("documents"), QStringLiteral("other")};

FoundFilesModel::FoundFilesModel(QObject *parent) : QAbstractListModel(parent)
{
    m_kindCounts.fill(0, kinds.size());
}

int FoundFilesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_shown.size());
}

QHash<int, QByteArray> FoundFilesModel::roleNames() const
{
    return {{IdRole, "fileId"},           {NameRole, "name"},       {StemRole, "stem"},
            {ExtRole, "ext"},         {FoundNameRole, "foundName"}, {RenamedRole, "renamed"},
            {SizeRole, "size"},       {DateRole, "date"},       {KindRole, "kind"},
            {ChosenRole, "chosen"},   {BrokenRole, "broken"},   {PreviewRole, "preview"},
            {SavedAsRole, "savedAs"}, {DamagedRole, "damaged"}};
}

QString FoundFilesModel::foundStem(const Entry &entry)
{
    return entry.ext.isEmpty() ? entry.name : entry.name.left(entry.name.size() - entry.ext.size() - 1);
}

QString FoundFilesModel::nameOf(const Entry &entry)
{
    if (entry.stem.isEmpty())
        return entry.name;
    return entry.ext.isEmpty() ? entry.stem : entry.stem + u'.' + entry.ext;
}

QVariant FoundFilesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_shown.size())
        return {};
    const Entry &e = m_all.at(m_shown.at(index.row()));
    switch (role) {
    case Qt::DisplayRole:
    case NameRole: return nameOf(e);
    case IdRole: return e.id;
    case StemRole: return e.stem.isEmpty() ? foundStem(e) : e.stem;
    case ExtRole: return e.ext;
    case FoundNameRole: return e.name;
    case RenamedRole: return !e.stem.isEmpty();
    case SizeRole: return double(e.size);
    case DateRole: return e.time > 0 ? QVariant(QDateTime::fromSecsSinceEpoch(e.time)) : QVariant();
    case KindRole: return kinds.at(e.kind);
    case ChosenRole: return e.chosen;
    case BrokenRole: return e.broken;
    case PreviewRole:
        return e.preview.isEmpty() ? QUrl() : QUrl::fromLocalFile(QDir(m_folder).filePath(e.preview));
    case SavedAsRole: return e.savedAs;
    case DamagedRole: return e.damaged;
    default: return {};
    }
}

QVariantMap FoundFilesModel::file(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= m_shown.size())
        return map;
    const QHash<int, QByteArray> names = roleNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        map.insert(QString::fromLatin1(it.value()), data(index(row), it.key()));
    return map;
}

// ---- reading the list -------------------------------------------------------------------

void FoundFilesModel::setCatalogue(const QString &catalogue)
{
    if (catalogue == m_catalogue)
        return;
    m_catalogue = catalogue;
    m_folder = catalogue.isEmpty() ? QString() : QFileInfo(catalogue).absolutePath();
    read(true);
    emit catalogueChanged();
}

void FoundFilesModel::refresh()
{
    read(false);
}

void FoundFilesModel::read(bool fromStart)
{
    QFile file(m_catalogue);
    const bool open = !m_catalogue.isEmpty() && file.open(QIODevice::ReadOnly);
    // A list shorter than what was read has been replaced.
    if (fromStart || (open && file.size() < m_offset)) {
        beginResetModel();
        m_all.clear();
        m_shown.clear();
        m_byId.clear();
        m_kindCounts.fill(0, kinds.size());
        m_offset = 0;
        m_totalBytes = 0;
        m_chosenCount = 0;
        m_chosenBytes = 0;
        m_savedCount = 0;
        endResetModel();
        emit countsChanged();
        emit chosenChanged();
    }
    if (!open || !file.seek(m_offset))
        return;
    const QByteArray data = file.readAll();
    // Only whole lines: the search may be writing the next one.
    const qsizetype end = data.lastIndexOf('\n');
    if (end < 0)
        return;
    m_offset += end + 1;

    const qsizetype first = m_all.size();
    for (const QByteArray &line : data.left(end).split('\n')) {
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        Entry e;
        e.id = quint32(o.value(QStringLiteral("id")).toDouble());
        e.name = o.value(QStringLiteral("name")).toString();
        if (e.id == 0 || e.name.isEmpty() || m_byId.contains(e.id))
            continue;
        const qsizetype dot = e.name.lastIndexOf(u'.');
        if (dot > 0 && dot < e.name.size() - 1)
            e.ext = e.name.mid(dot + 1);
        e.preview = o.value(QStringLiteral("preview")).toString();
        e.size = qint64(o.value(QStringLiteral("size")).toDouble());
        e.time = qint64(o.value(QStringLiteral("time")).toDouble());
        e.format = o.value(QStringLiteral("format")).toInt(-1);
        e.broken = o.value(QStringLiteral("broken")).toBool();
        e.kind = kindOf(e);
        m_byId.insert(e.id, int(m_all.size()));
        m_kindCounts[e.kind]++;
        m_totalBytes += double(e.size);
        m_all.append(e);
    }
    if (m_all.size() == first)
        return;
    if (m_shown.isEmpty()) {
        rebuild();
        return;
    }
    // In the order found, new files go at the end, and the list stays where it was.
    if (m_sort == QStringLiteral("found")) {
        QList<int> added;
        for (int i = int(first); i < m_all.size(); ++i) {
            if (shows(m_all.at(i)))
                added.append(i);
        }
        if (!added.isEmpty()) {
            beginInsertRows({}, int(m_shown.size()), int(m_shown.size() + added.size()) - 1);
            m_shown.append(added);
            endInsertRows();
        }
        emit countsChanged();
        emit chosenChanged();
        return;
    }
    if (m_all.size() - first > kRebuildAbove) {
        rebuild();
        return;
    }
    for (int i = int(first); i < m_all.size(); ++i) {
        if (!shows(m_all.at(i)))
            continue;
        const auto at = std::upper_bound(m_shown.begin(), m_shown.end(), i, [this](int a, int b) { return before(a, b); });
        const int row = int(at - m_shown.begin());
        beginInsertRows({}, row, row);
        m_shown.insert(row, i);
        endInsertRows();
    }
    emit countsChanged();
    emit chosenChanged();
}

// ---- kinds, filters and order -----------------------------------------------------------

int FoundFilesModel::kindOf(const Entry &entry) const
{
    QStringList categories;
    const QVariant saved = m_savedTypes.value(entry.ext.toLower());
    if (saved.isValid()) {
        const QVariantList pair = saved.toList();
        if (pair.size() > 1)
            categories << pair.at(1).toString();
    } else {
        categories = m_categories.value(entry.format);
    }
    QStringList order = m_kindOrder;
    for (qsizetype k = 0; k < kinds.size() - 1; ++k) {
        if (!order.contains(kinds.at(k)))
            order << kinds.at(k);
    }
    for (const QString &k : std::as_const(order)) {
        const qsizetype at = kinds.indexOf(k);
        if (at >= 0 && at < kinds.size() - 1 && categories.contains(k))
            return int(at);
    }
    return int(kinds.size() - 1);
}

void FoundFilesModel::setFormats(const QVariantList &formats)
{
    m_formats = formats;
    m_categories.clear();
    for (const QVariant &f : formats) {
        const QVariantMap format = f.toMap();
        m_categories.insert(format.value(QStringLiteral("index")).toInt(),
                            format.value(QStringLiteral("categories")).toStringList());
    }
    reclassify();
}

void FoundFilesModel::setSavedTypes(const QVariantMap &types)
{
    if (types == m_savedTypes)
        return;
    m_savedTypes = types;
    reclassify();
}

void FoundFilesModel::setKindOrder(const QStringList &order)
{
    if (order == m_kindOrder)
        return;
    m_kindOrder = order;
    reclassify();
}

void FoundFilesModel::reclassify()
{
    m_kindCounts.fill(0, kinds.size());
    for (Entry &e : m_all) {
        e.kind = kindOf(e);
        m_kindCounts[e.kind]++;
    }
    emit kindsChanged();
    rebuild();
}

QVariantMap FoundFilesModel::kindCounts() const
{
    QVariantMap counts;
    for (qsizetype k = 0; k < kinds.size(); ++k)
        counts.insert(kinds.at(k), m_kindCounts.at(k));
    return counts;
}

bool FoundFilesModel::shows(const Entry &entry) const
{
    if (!m_kind.isEmpty() && kinds.at(entry.kind) != m_kind)
        return false;
    return m_search.isEmpty() || nameOf(entry).contains(m_search, Qt::CaseInsensitive);
}

bool FoundFilesModel::before(int a, int b) const
{
    const Entry &x = m_all.at(a);
    const Entry &y = m_all.at(b);
    if (m_sort == QStringLiteral("name")) {
        static const QCollator collator = [] {
            QCollator c;
            c.setNumericMode(true);
            c.setCaseSensitivity(Qt::CaseInsensitive);
            return c;
        }();
        const int order = collator.compare(nameOf(x), nameOf(y));
        if (order != 0)
            return order < 0;
    } else if (m_sort == QStringLiteral("size")) {
        if (x.size != y.size)
            return x.size > y.size;
    } else if (m_sort == QStringLiteral("date")) {
        // Newest first; files without a date last.
        if (x.time != y.time)
            return y.time == 0 || (x.time != 0 && x.time > y.time);
    } else if (m_sort == QStringLiteral("type")) {
        const int order = QString::compare(x.ext, y.ext, Qt::CaseInsensitive);
        if (order != 0)
            return order < 0;
    }
    return x.id < y.id;
}

void FoundFilesModel::rebuild()
{
    beginResetModel();
    m_shown.clear();
    for (int i = 0; i < m_all.size(); ++i) {
        if (shows(m_all.at(i)))
            m_shown.append(i);
    }
    std::stable_sort(m_shown.begin(), m_shown.end(), [this](int a, int b) { return before(a, b); });
    endResetModel();
    emit countsChanged();
    emit chosenChanged();
}

void FoundFilesModel::setKind(const QString &kind)
{
    if (kind == m_kind || (!kind.isEmpty() && !kinds.contains(kind)))
        return;
    m_kind = kind;
    rebuild();
    emit viewChanged();
}

void FoundFilesModel::setSearch(const QString &search)
{
    if (search == m_search)
        return;
    m_search = search;
    rebuild();
    emit viewChanged();
}

void FoundFilesModel::setSort(const QString &sort)
{
    if (sort == m_sort || !kSortings.contains(sort))
        return;
    m_sort = sort;
    rebuild();
    emit viewChanged();
}

// ---- choosing and naming ------------------------------------------------------------------

bool FoundFilesModel::allShownChosen() const
{
    return !m_shown.isEmpty()
           && std::all_of(m_shown.cbegin(), m_shown.cend(), [this](int i) { return m_all.at(i).chosen; });
}

void FoundFilesModel::setChosen(int row, bool chosen)
{
    if (row < 0 || row >= m_shown.size())
        return;
    Entry &e = m_all[m_shown.at(row)];
    if (e.chosen == chosen)
        return;
    e.chosen = chosen;
    m_chosenCount += chosen ? 1 : -1;
    m_chosenBytes += chosen ? double(e.size) : -double(e.size);
    emit dataChanged(index(row), index(row), {ChosenRole});
    emit chosenChanged();
}

void FoundFilesModel::chooseShown(bool chosen)
{
    for (int i : std::as_const(m_shown)) {
        Entry &e = m_all[i];
        if (e.chosen == chosen)
            continue;
        e.chosen = chosen;
        m_chosenCount += chosen ? 1 : -1;
        m_chosenBytes += chosen ? double(e.size) : -double(e.size);
    }
    if (!m_shown.isEmpty())
        emit dataChanged(index(0), index(int(m_shown.size()) - 1), {ChosenRole});
    emit chosenChanged();
}

void FoundFilesModel::chooseNone()
{
    for (Entry &e : m_all)
        e.chosen = false;
    m_chosenCount = 0;
    m_chosenBytes = 0;
    if (!m_shown.isEmpty())
        emit dataChanged(index(0), index(int(m_shown.size()) - 1), {ChosenRole});
    emit chosenChanged();
}

QString FoundFilesModel::nameProblem(const QString &name)
{
    static const QStringList devices{
        QStringLiteral("con"),  QStringLiteral("prn"),  QStringLiteral("aux"),  QStringLiteral("nul"),
        QStringLiteral("com1"), QStringLiteral("com2"), QStringLiteral("com3"), QStringLiteral("com4"),
        QStringLiteral("com5"), QStringLiteral("com6"), QStringLiteral("com7"), QStringLiteral("com8"),
        QStringLiteral("com9"), QStringLiteral("lpt1"), QStringLiteral("lpt2"), QStringLiteral("lpt3"),
        QStringLiteral("lpt4"), QStringLiteral("lpt5"), QStringLiteral("lpt6"), QStringLiteral("lpt7"),
        QStringLiteral("lpt8"), QStringLiteral("lpt9")};
    if (name.isEmpty())
        return tr("A name can't be empty.");
    // recover_found refuses more than 240 bytes, leaving room for " (2)".
    if (name.toUtf8().size() > 240)
        return tr("That name is too long.");
    if (name == QStringLiteral(".") || name == QStringLiteral(".."))
        return tr("A file can't be called that.");
    for (const QChar c : name) {
        if (c.unicode() < 32 || c.unicode() == 127)
            return tr("A name can't contain control characters.");
        if (QStringLiteral("/\\:*?\"<>|").contains(c))
            return tr("A name can't contain / \\ : * ? \" < > |");
    }
    if (name.endsWith(u'.') || name.endsWith(u' '))
        return tr("A name can't end with a dot or a space.");
    if (devices.contains(name.section(u'.', 0, 0).toLower()))
        return tr("Windows keeps names such as CON, NUL and COM1 for itself.");
    return {};
}

QString FoundFilesModel::rename(int row, const QString &stem)
{
    if (row < 0 || row >= m_shown.size())
        return {};
    Entry &e = m_all[m_shown.at(row)];
    const QString wanted = stem.trimmed();
    QString chosen;
    if (!wanted.isEmpty() && wanted != foundStem(e)) {
        const QString problem = nameProblem(e.ext.isEmpty() ? wanted : wanted + u'.' + e.ext);
        if (!problem.isEmpty())
            return problem;
        chosen = wanted;
    }
    if (chosen == e.stem)
        return {};
    e.stem = chosen;
    QList<int> roles{NameRole, StemRole, RenamedRole};
    // A file given a name is one someone wants.
    if (!chosen.isEmpty() && !e.chosen) {
        e.chosen = true;
        m_chosenCount++;
        m_chosenBytes += double(e.size);
        roles << ChosenRole;
    }
    emit dataChanged(index(row), index(row), roles);
    if (roles.contains(ChosenRole))
        emit chosenChanged();
    return {};
}

QVariantList FoundFilesModel::chosenFiles() const
{
    QVariantList files;
    for (const Entry &e : m_all) {
        if (!e.chosen)
            continue;
        QVariantMap f{{QStringLiteral("id"), e.id}};
        if (!e.stem.isEmpty())
            f.insert(QStringLiteral("name"), nameOf(e));
        files << f;
    }
    return files;
}

void FoundFilesModel::markSaved(const QVariantList &saved)
{
    bool changed = false;
    for (const QVariant &item : saved) {
        const QVariantMap s = item.toMap();
        const auto at = m_byId.constFind(quint32(s.value(QStringLiteral("id")).toUInt()));
        if (at == m_byId.cend())
            continue;
        Entry &e = m_all[at.value()];
        if (e.savedAs.isEmpty())
            m_savedCount++;
        e.savedAs = s.value(QStringLiteral("name")).toString();
        e.damaged = s.value(QStringLiteral("damaged")).toBool();
        if (e.chosen) {
            e.chosen = false;
            m_chosenCount--;
            m_chosenBytes -= double(e.size);
        }
        changed = true;
    }
    if (!changed)
        return;
    if (!m_shown.isEmpty())
        emit dataChanged(index(0), index(int(m_shown.size()) - 1), {ChosenRole, SavedAsRole, DamagedRole});
    emit chosenChanged();
}
