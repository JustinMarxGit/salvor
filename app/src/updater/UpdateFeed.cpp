// SPDX-License-Identifier: GPL-3.0-or-later
#include "UpdateFeed.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace {

constexpr qint64 kMaxAssetSize = qint64(2) * 1024 * 1024 * 1024;

std::optional<UpdateFeed> refuse(QString *error, const QString &why)
{
    if (error)
        *error = why;
    return std::nullopt;
}

} // namespace

std::optional<UpdateFeed> readUpdateFeed(const QByteArray &file, const QString &channel,
                                         const QList<MinisignKey> &keys, const QString &releasesUrl,
                                         QString *error)
{
    const QJsonDocument envelope = QJsonDocument::fromJson(file);
    const QString signedText = envelope.object().value(QStringLiteral("feed")).toString();
    const QString minisig = envelope.object().value(QStringLiteral("minisig")).toString();
    if (signedText.isEmpty() || minisig.isEmpty())
        return refuse(error, QStringLiteral("the feed isn't in the expected form"));

    const QByteArray payload = signedText.toUtf8();
    const MinisignResult signature = verifyMinisign(payload, minisig.toUtf8(), keys);
    if (!signature.ok)
        return refuse(error, QStringLiteral("the feed's signature was refused: %1").arg(signature.error));

    // Signed, so from here on it's the release workflow's own output.
    QJsonParseError parseError;
    const QJsonObject feed = QJsonDocument::fromJson(payload, &parseError).object();
    if (parseError.error != QJsonParseError::NoError)
        return refuse(error, QStringLiteral("the feed isn't valid JSON"));
    if (feed.value(QStringLiteral("format")).toInt() != 1)
        return refuse(error, QStringLiteral("the feed is in a newer format; download the new version from the website"));

    UpdateFeed result;
    result.channel = feed.value(QStringLiteral("channel")).toString();
    if (result.channel != channel)
        return refuse(error, QStringLiteral("the feed is for the %1 channel, not %2").arg(result.channel, channel));
    const auto version = Version::parse(feed.value(QStringLiteral("version")).toString());
    if (!version)
        return refuse(error, QStringLiteral("the feed's version isn't valid"));
    result.version = *version;
    result.date = QDateTime::fromString(feed.value(QStringLiteral("date")).toString(), Qt::ISODate);
    const QUrl notes(feed.value(QStringLiteral("notes")).toString());
    if (notes.scheme() == QStringLiteral("https"))
        result.notes = notes;

    static const QRegularExpression hex64(QStringLiteral("^[0-9a-f]{64}$"));
    static const QRegularExpression fileName(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._+-]*$)"));
    // <releasesUrl>v<version>/<name>: a release tag of this project, and nothing that
    // could climb out of it.
    static const QRegularExpression tagAndFile(QStringLiteral(R"(^v[0-9][0-9A-Za-z.+-]*/([A-Za-z0-9][A-Za-z0-9._+-]*)$)"));
    const QJsonObject assets = feed.value(QStringLiteral("assets")).toObject();
    for (auto it = assets.begin(); it != assets.end(); ++it) {
        const QJsonObject asset = it.value().toObject();
        UpdateAsset entry;
        entry.name = asset.value(QStringLiteral("name")).toString();
        const QString url = asset.value(QStringLiteral("url")).toString();
        entry.url = QUrl(url, QUrl::StrictMode);
        entry.size = asset.value(QStringLiteral("size")).toInteger();
        const QString sha256 = asset.value(QStringLiteral("sha256")).toString();
        const QRegularExpressionMatch place = tagAndFile.match(url.mid(releasesUrl.size()));
        if (!fileName.match(entry.name).hasMatch() || !url.startsWith(releasesUrl) || !place.hasMatch()
            || place.captured(1) != entry.name || url.contains(QStringLiteral("..")) || !entry.url.isValid()
            || entry.size <= 0 || entry.size > kMaxAssetSize || !hex64.match(sha256).hasMatch())
            return refuse(error, QStringLiteral("the feed's entry for %1 isn't valid").arg(it.key()));
        entry.sha256 = QByteArray::fromHex(sha256.toLatin1());
        result.assets.insert(it.key(), entry);
    }
    return result;
}
