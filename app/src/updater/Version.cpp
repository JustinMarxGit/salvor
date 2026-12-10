// SPDX-License-Identifier: GPL-3.0-or-later
#include "Version.h"

#include <QRegularExpression>

namespace {

// Each part is all digits without leading zeros, or letters, digits and hyphens.
int compareIdentifiers(const QString &a, const QString &b)
{
    bool aNumeric = false;
    bool bNumeric = false;
    const quint64 an = a.toULongLong(&aNumeric);
    const quint64 bn = b.toULongLong(&bNumeric);
    if (aNumeric && bNumeric)
        return an < bn ? -1 : (an > bn ? 1 : 0);
    if (aNumeric != bNumeric)
        return aNumeric ? -1 : 1;  // numbers sort before words
    return QString::compare(a, b, Qt::CaseSensitive) < 0 ? -1 : (a == b ? 0 : 1);
}

} // namespace

std::optional<Version> Version::parse(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral(
        R"(^v?(0|[1-9]\d{0,9})\.(0|[1-9]\d{0,9})\.(0|[1-9]\d{0,9}))"
        R"((?:-((?:0|[1-9]\d{0,9}|\d*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9]\d{0,9}|\d*[A-Za-z-][0-9A-Za-z-]*))*))?)"
        R"((?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$)"));
    const QRegularExpressionMatch match = pattern.match(text.trimmed());
    if (!match.hasMatch())
        return std::nullopt;
    Version version;
    version.m_major = match.captured(1).toULongLong();
    version.m_minor = match.captured(2).toULongLong();
    version.m_patch = match.captured(3).toULongLong();
    if (match.hasCaptured(4))
        version.m_prerelease = match.captured(4).split(QLatin1Char('.'));
    return version;
}

QString Version::toString() const
{
    QString text = QStringLiteral("%1.%2.%3").arg(m_major).arg(m_minor).arg(m_patch);
    if (!m_prerelease.isEmpty())
        text += QLatin1Char('-') + m_prerelease.join(QLatin1Char('.'));
    return text;
}

int Version::compare(const Version &other) const
{
    for (const auto &[a, b] : {std::pair{m_major, other.m_major}, std::pair{m_minor, other.m_minor},
                               std::pair{m_patch, other.m_patch}}) {
        if (a != b)
            return a < b ? -1 : 1;
    }
    // A release sorts after its own pre-releases.
    if (m_prerelease.isEmpty() || other.m_prerelease.isEmpty())
        return m_prerelease.isEmpty() == other.m_prerelease.isEmpty() ? 0 : (m_prerelease.isEmpty() ? 1 : -1);
    for (qsizetype i = 0; i < m_prerelease.size() && i < other.m_prerelease.size(); ++i) {
        if (const int c = compareIdentifiers(m_prerelease.at(i), other.m_prerelease.at(i)))
            return c;
    }
    return m_prerelease.size() < other.m_prerelease.size() ? -1 : (m_prerelease.size() > other.m_prerelease.size() ? 1 : 0);
}
