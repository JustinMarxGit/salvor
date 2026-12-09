// SPDX-License-Identifier: GPL-3.0-or-later
#include "SearchIndex.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

namespace {

// Every word of the query has to match something; whole-title and exact-term
// matches rank first.
int score(const QVariantMap &feature, const QString &query, const QStringList &words)
{
    const QString title = feature.value(QStringLiteral("title")).toString().toLower();
    const QString place = feature.value(QStringLiteral("place")).toString().toLower();
    const QString id = feature.value(QStringLiteral("id")).toString().toLower();
    QStringList terms;
    for (const QVariant &term : feature.value(QStringLiteral("terms")).toList())
        terms << term.toString().toLower();

    int total = 0;
    if (title == query)
        total += 200;
    else if (title.startsWith(query))
        total += 120;
    else if (title.contains(query))
        total += 80;
    for (const QString &term : terms) {
        if (term == query) {
            total += 150;
            break;
        }
        if (term.startsWith(query)) {
            total += 60;
            break;
        }
    }
    for (const QString &word : words) {
        int best = 0;
        if (title.contains(word))
            best = 30;
        for (const QString &term : terms) {
            if (term.contains(word))
                best = std::max(best, 20);
        }
        if (place.contains(word))
            best = std::max(best, 10);
        if (id.contains(word))
            best = std::max(best, 5);
        if (best == 0)
            return 0;
        total += best;
    }
    if (feature.value(QStringLiteral("available")).toBool())
        total += 5;
    return total;
}

} // namespace

SearchIndex::SearchIndex(QObject *parent) : QObject(parent)
{
    QFile file(QStringLiteral(":/qt/qml/Salvor/resources/search-index.json"));
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonArray features = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("features")).toArray();
    for (const QJsonValue &value : features) {
        QVariantMap feature = value.toObject().toVariantMap();
        feature.insert(QStringLiteral("available"),
                       feature.value(QStringLiteral("status")).toString() != QStringLiteral("planned"));
        m_features.append(feature);
    }
}

QVariantList SearchIndex::find(const QString &text, int limit) const
{
    const QString query = text.simplified().toLower();
    if (query.isEmpty())
        return {};
    const QStringList words = query.split(u' ', Qt::SkipEmptyParts);
    QList<std::pair<int, int>> ranked;  // score, index
    for (int i = 0; i < m_features.size(); ++i) {
        const int s = score(m_features.at(i).toMap(), query, words);
        if (s > 0)
            ranked.append({s, i});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    QVariantList result;
    for (const auto &[s, index] : ranked) {
        if (result.size() >= limit)
            break;
        result.append(m_features.at(index));
    }
    return result;
}

QVariantList SearchIndex::inPlace(const QString &prefix) const
{
    QVariantList result;
    for (const QVariant &feature : m_features) {
        if (feature.toMap().value(QStringLiteral("place")).toString().startsWith(prefix))
            result.append(feature);
    }
    return result;
}
