// SPDX-License-Identifier: GPL-3.0-or-later
#include "Licences.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantMap>

namespace {
QVariantMap entry(const QString &name, const QString &licence, const QString &group, const QString &file)
{
    return {{QStringLiteral("name"), name}, {QStringLiteral("licence"), licence},
            {QStringLiteral("group"), group}, {QStringLiteral("file"), file}};
}
}

Licences::Licences(QObject *parent)
    : QObject(parent), m_entries(list(bundledFolder(QCoreApplication::applicationDirPath())))
{
}

QString Licences::bundledFolder(const QString &appFolder)
{
    // Beside salvor.exe in the Windows builds, under usr/share in the AppImage.
    for (const char *place : {"licences", "../share/licenses/salvor"}) {
        const QDir folder(QDir::cleanPath(appFolder + QLatin1Char('/') + QLatin1String(place)));
        if (folder.exists(QStringLiteral("licences.json")))
            return folder.path();
    }
    return {};
}

QVariantList Licences::list(const QString &bundled)
{
    const QString salvor = QStringLiteral("salvor");
    QVariantList out{
        entry(QStringLiteral("Salvor"), QStringLiteral("GPL-3.0-or-later"), salvor, QStringLiteral(":/licences/GPL-3.0.txt")),
        entry(QStringLiteral("TestDisk, PhotoRec"), QStringLiteral("GPL-2.0-or-later"), salvor, QStringLiteral(":/licences/GPL-2.0.txt")),
        entry(QStringLiteral("cJSON"), QStringLiteral("MIT"), salvor, QStringLiteral(":/licences/cJSON.txt")),
        entry(QStringLiteral("IBM Plex"), QStringLiteral("OFL-1.1"), salvor, QStringLiteral(":/licences/IBM-Plex.txt")),
    };
    QFile index(bundled + QStringLiteral("/licences.json"));
    if (bundled.isEmpty() || !index.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject all = QJsonDocument::fromJson(index.readAll()).object();
    const auto path = [&](const QJsonObject &o) { return bundled + QLatin1Char('/') + o.value(QLatin1String("file")).toString(); };
    for (const QJsonValue &v : all.value(QLatin1String("components")).toArray()) {
        const QJsonObject o = v.toObject();
        out.append(entry(o.value(QLatin1String("name")).toString(), o.value(QLatin1String("licence")).toString(),
                         QStringLiteral("bundled"), path(o)));
    }
    for (const QJsonValue &v : all.value(QLatin1String("texts")).toArray()) {
        const QJsonObject o = v.toObject();
        out.append(entry(o.value(QLatin1String("name")).toString(), QString(), QStringLiteral("texts"), path(o)));
    }
    return out;
}

QString Licences::text(const QString &file) const
{
    for (const QVariant &e : m_entries) {
        if (e.toMap().value(QStringLiteral("file")).toString() != file)
            continue;
        QFile f(file);
        if (f.open(QIODevice::ReadOnly))
            return QString::fromUtf8(f.readAll());
    }
    return {};
}
