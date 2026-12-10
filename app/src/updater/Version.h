// SPDX-License-Identifier: GPL-3.0-or-later
// Version numbers as Salvor's tags use them: X.Y.Z, optionally with a pre-release part
// (0.1.0-test.2), ordered the way semantic versioning orders them: 0.1.0-test.1 <
// 0.1.0-test.2 < 0.1.0 < 0.1.1.
#pragma once

#include <QString>
#include <QStringList>
#include <optional>

class Version
{
public:
    // Accepts an optional leading "v"; build metadata (+...) is ignored.
    static std::optional<Version> parse(const QString &text);

    QString toString() const;
    bool isPrerelease() const { return !m_prerelease.isEmpty(); }
    // Negative, zero or positive, like strcmp.
    int compare(const Version &other) const;

    friend bool operator<(const Version &a, const Version &b) { return a.compare(b) < 0; }
    friend bool operator>(const Version &a, const Version &b) { return a.compare(b) > 0; }
    friend bool operator<=(const Version &a, const Version &b) { return a.compare(b) <= 0; }
    friend bool operator>=(const Version &a, const Version &b) { return a.compare(b) >= 0; }
    friend bool operator==(const Version &a, const Version &b) { return a.compare(b) == 0; }
    friend bool operator!=(const Version &a, const Version &b) { return a.compare(b) != 0; }

private:
    quint64 m_major = 0;
    quint64 m_minor = 0;
    quint64 m_patch = 0;
    QStringList m_prerelease;
};
