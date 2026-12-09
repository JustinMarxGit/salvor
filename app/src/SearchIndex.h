// SPDX-License-Identifier: GPL-3.0-or-later
// Ctrl K: finds every feature and setting by plain name and by TestDisk/PhotoRec
// terms. Built from docs/feature-map.yaml (tools/make_search_index.py).
#pragma once

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class SearchIndex : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(int count READ count CONSTANT)

public:
    explicit SearchIndex(QObject *parent = nullptr);

    int count() const { return int(m_features.size()); }
    // Best matches first. Each: id, title, place, milestone, status, writes, expert,
    // available (built in this version) and terms.
    Q_INVOKABLE QVariantList find(const QString &query, int limit = 12) const;
    // Every feature whose place starts with the given text, e.g. "Partitions".
    Q_INVOKABLE QVariantList inPlace(const QString &prefix) const;

private:
    QVariantList m_features;
};
