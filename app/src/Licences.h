// SPDX-License-Identifier: GPL-3.0-or-later
// Settings → About → Licences: the licences of Salvor and of what's built into it (in the
// app's resources, :/licences), and of the libraries this copy carries, which the AppImage
// and the Windows builds gather when they're made (tools/collect_licences.py). A distro's
// package carries none: its libraries are packages of their own.
#pragma once

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class Licences : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // Each {name, licence, group: salvor | bundled | texts, file}, in the order shown.
    Q_PROPERTY(QVariantList entries READ entries CONSTANT)

public:
    explicit Licences(QObject *parent = nullptr);

    // Where this copy keeps its libraries' licences, "" when it has none.
    static QString bundledFolder(const QString &appFolder);
    static QVariantList list(const QString &bundled);

    QVariantList entries() const { return m_entries; }
    // The text of one of the entries' files; "" for any other file.
    Q_INVOKABLE QString text(const QString &file) const;

private:
    QVariantList m_entries;
};
