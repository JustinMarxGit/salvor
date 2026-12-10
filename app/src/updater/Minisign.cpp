// SPDX-License-Identifier: GPL-3.0-or-later
#include "Minisign.h"

#include <sodium.h>

#include <algorithm>

namespace {

constexpr qsizetype kKeyIdSize = 8;
constexpr qsizetype kPublicKeySize = crypto_sign_PUBLICKEYBYTES;  // 32
constexpr qsizetype kSignatureSize = crypto_sign_BYTES;           // 64

bool sodiumReady()
{
    static const bool ready = sodium_init() >= 0;
    return ready;
}

std::optional<QByteArray> base64(const QByteArray &text, qsizetype expectedSize)
{
    const auto decoded = QByteArray::fromBase64Encoding(text.trimmed(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.size() != expectedSize)
        return std::nullopt;
    return decoded.decoded;
}

QList<QByteArray> lines(const QByteArray &text)
{
    QList<QByteArray> result;
    for (QByteArray line : text.split('\n')) {
        if (line.endsWith('\r'))
            line.chop(1);
        if (!line.trimmed().isEmpty())
            result.append(line);
    }
    return result;
}

bool verify(const QByteArray &signature, const QByteArray &message, const QByteArray &publicKey)
{
    return crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(signature.constData()),
                                       reinterpret_cast<const unsigned char *>(message.constData()),
                                       static_cast<unsigned long long>(message.size()),
                                       reinterpret_cast<const unsigned char *>(publicKey.constData())) == 0;
}

} // namespace

std::optional<MinisignKey> parseMinisignKey(const QByteArray &text)
{
    const QList<QByteArray> keyLines = lines(text);
    if (keyLines.isEmpty())
        return std::nullopt;
    const auto decoded = base64(keyLines.constLast(), 2 + kKeyIdSize + kPublicKeySize);
    if (!decoded || !decoded->startsWith("Ed"))
        return std::nullopt;
    return MinisignKey{decoded->mid(2, kKeyIdSize), decoded->mid(2 + kKeyIdSize)};
}

MinisignResult verifyMinisign(const QByteArray &message, const QByteArray &signatureFile,
                              const QList<MinisignKey> &keys)
{
    MinisignResult result;
    if (!sodiumReady()) {
        result.error = QStringLiteral("libsodium couldn't start");
        return result;
    }
    // untrusted comment / signature / trusted comment / global signature
    const QList<QByteArray> sigLines = lines(signatureFile);
    static const QByteArray trustedPrefix("trusted comment: ");
    if (sigLines.size() != 4 || !sigLines.at(0).startsWith("untrusted comment:")
        || !sigLines.at(2).startsWith(trustedPrefix)) {
        result.error = QStringLiteral("the signature isn't in minisign's format");
        return result;
    }
    const auto signature = base64(sigLines.at(1), 2 + kKeyIdSize + kSignatureSize);
    const auto globalSignature = base64(sigLines.at(3), kSignatureSize);
    if (!signature || !globalSignature) {
        result.error = QStringLiteral("the signature isn't in minisign's format");
        return result;
    }
    const QByteArray algorithm = signature->left(2);
    const QByteArray keyId = signature->mid(2, kKeyIdSize);
    const QByteArray sig = signature->mid(2 + kKeyIdSize);

    const MinisignKey *key = nullptr;
    for (const MinisignKey &candidate : keys) {
        if (candidate.keyId == keyId)
            key = &candidate;
    }
    if (!key) {
        // minisign shows key ids as a little-endian number.
        QByteArray shown = keyId;
        std::reverse(shown.begin(), shown.end());
        result.error = QStringLiteral("signed with key %1, which this copy of Salvor doesn't trust")
                           .arg(QString::fromLatin1(shown.toHex().toUpper()));
        return result;
    }

    // "Ed" signs the file itself; "ED" (minisign's default) signs its BLAKE2b-512 hash.
    QByteArray signedData;
    if (algorithm == "Ed") {
        signedData = message;
    } else if (algorithm == "ED") {
        signedData.resize(crypto_generichash_BYTES_MAX);
        crypto_generichash(reinterpret_cast<unsigned char *>(signedData.data()), signedData.size(),
                           reinterpret_cast<const unsigned char *>(message.constData()),
                           static_cast<unsigned long long>(message.size()), nullptr, 0);
    } else {
        result.error = QStringLiteral("unknown signature algorithm");
        return result;
    }
    if (!verify(sig, signedData, key->publicKey)) {
        result.error = QStringLiteral("the signature doesn't match the file");
        return result;
    }
    const QByteArray trustedComment = sigLines.at(2).mid(trustedPrefix.size());
    if (!verify(*globalSignature, sig + trustedComment, key->publicKey)) {
        result.error = QStringLiteral("the signature's trusted comment was changed");
        return result;
    }
    result.ok = true;
    result.keyId = keyId;
    result.trustedComment = QString::fromUtf8(trustedComment);
    return result;
}
