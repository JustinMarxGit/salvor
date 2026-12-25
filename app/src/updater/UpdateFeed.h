// SPDX-License-Identifier: GPL-3.0-or-later
// The signed update feed the release workflow publishes for each channel
// (docs/updates.md): the newest version and where its files are.
#pragma once

#include "Minisign.h"
#include "Version.h"

#include <QDateTime>
#include <QHash>
#include <QUrl>
#include <optional>

// No release file is bigger than this.
constexpr qint64 kMaxUpdateSize = qint64(2) * 1024 * 1024 * 1024;

struct UpdateAsset
{
    QString name;
    QUrl url;
    qint64 size = 0;
    QByteArray sha256;  // 32 bytes
};

struct UpdateFeed
{
    QString channel;
    Version version;
    QDateTime date;
    QUrl notes;
    // By kind: linux-x86_64-appimage, windows-x64-setup, windows-x64-portable.
    QHash<QString, UpdateAsset> assets;
};

// The file is {"feed": "<the signed JSON, as one string>", "minisig": "<its .minisig>"}.
// The signature is checked against keys before anything in the feed is read; then the
// feed must be for channel, and every download must lie under releasesUrl, so a leaked
// signing key alone can't point Salvor at someone else's files.
std::optional<UpdateFeed> readUpdateFeed(const QByteArray &file, const QString &channel,
                                         const QList<MinisignKey> &keys, const QString &releasesUrl,
                                         QString *error);
