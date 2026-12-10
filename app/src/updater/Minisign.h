// SPDX-License-Identifier: GPL-3.0-or-later
// Checks minisign signatures (https://jedisct1.github.io/minisign/), the format the
// release workflow signs update feeds with. Ed25519 through libsodium.
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>

struct MinisignKey
{
    QByteArray keyId;      // 8 bytes, as minisign prints it in hex
    QByteArray publicKey;  // 32 bytes
};

struct MinisignResult
{
    bool ok = false;
    QString error;           // why it was refused, for the log
    QString trustedComment;  // signed along with the file
    QByteArray keyId;        // the key that signed it
};

// A public key as minisign writes it: the base64 line, with or without the
// "untrusted comment:" line above it.
std::optional<MinisignKey> parseMinisignKey(const QByteArray &text);

// Checks signatureFile (the contents of a .minisig) over message, against keys.
// Both the signature and the trusted comment's signature must hold.
MinisignResult verifyMinisign(const QByteArray &message, const QByteArray &signatureFile,
                              const QList<MinisignKey> &keys);
