// SPDX-License-Identifier: GPL-3.0-or-later
#include "ToolLog.h"

#include <QDir>
#include <QFileInfo>

void ToolLog::write(const QString &level, const QString &text, const QString &mode, bool debug,
                    const QString &heading)
{
    if (mode == QLatin1String("none"))
        return;
    if (level == QLatin1String("debug") && !debug)
        return;
    if (!m_file.isOpen()) {
        QDir().mkpath(QFileInfo(m_path).absolutePath());
        m_file.setFileName(m_path);
        // Create starts the log again, once a session: later lines in it are added.
        const bool fresh = !m_started && mode == QLatin1String("create");
        if (!m_file.open(QIODevice::WriteOnly | QIODevice::Text | (fresh ? QIODevice::Truncate : QIODevice::Append)))
            return;
        if (!m_started) {
            m_file.write((m_file.size() > 0 ? "\n" : "") + heading.toUtf8() + '\n');
            m_started = true;
        }
    }
    // As TestDisk wrote it, as its own testdisk.log has it.
    m_file.write(text.toUtf8() + '\n');
    // Kept whole if Salvor stops: what led up to a problem is what the log is for.
    m_file.flush();
}

QString ToolLog::heading(const QDateTime &when, const QString &salvor, const QString &testdisk)
{
    QString out = when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) + QStringLiteral(" Salvor");
    if (!salvor.isEmpty())
        out += QLatin1Char(' ') + salvor;
    if (!testdisk.isEmpty())
        out += QStringLiteral(", TestDisk ") + testdisk;
    return out;
}
