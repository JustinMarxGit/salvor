// SPDX-License-Identifier: GPL-3.0-or-later
#include "FormatCatalog.h"

#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

QString key(const QJsonObject &format)
{
    return format.value(QStringLiteral("extension")).toString() + QChar(0x1f)
           + format.value(QStringLiteral("description")).toString();
}

} // namespace

namespace FormatCatalog {

QByteArray builtIn()
{
    QFile file(QStringLiteral(":/qt/qml/Salvor/resources/format-categories.json"));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QVariantList categories(const QByteArray &catalog)
{
    QVariantList list;
    const QJsonArray array = QJsonDocument::fromJson(catalog).object().value(QStringLiteral("categories")).toArray();
    for (const QJsonValue &value : array)
        list << value.toObject().toVariantMap();
    return list;
}

QVariantList annotate(const QJsonArray &formats, const QByteArray &catalog)
{
    QHash<QString, QJsonArray> placed;
    const QJsonArray known = QJsonDocument::fromJson(catalog).object().value(QStringLiteral("formats")).toArray();
    for (const QJsonValue &value : known) {
        const QJsonObject format = value.toObject();
        placed.insert(key(format), format.value(QStringLiteral("categories")).toArray());
    }
    QVariantList list;
    for (const QJsonValue &value : formats) {
        QJsonObject format = value.toObject();
        // The engine sends null for a format upstream gives no description.
        if (!format.value(QStringLiteral("description")).isString())
            format.insert(QStringLiteral("description"), QString());
        const QJsonArray categories = placed.value(key(format));
        format.insert(QStringLiteral("categories"),
                      categories.isEmpty() ? QJsonArray{QStringLiteral("other")} : categories);
        list << format.toVariantMap();
    }
    return list;
}

} // namespace FormatCatalog
