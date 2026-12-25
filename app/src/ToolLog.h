// SPDX-License-Identifier: GPL-3.0-or-later
// testdisk.log: TestDisk's own log, as TestDisk keeps it, from the lines the engine sends
// while Salvor reads, searches and repairs drives (docs/protocol.md, "Events"). Written by
// the app, as the user, in Salvor's own folder beside the backups of what's written: never
// on a drive being recovered. Settings → Logging's choice applies, as to photorec.log:
// append adds to it, create starts it again the first time each session, none keeps none.
#pragma once

#include <QDateTime>
#include <QFile>
#include <QString>

class ToolLog
{
public:
    explicit ToolLog(const QString &path) : m_path(path) {}

    QString path() const { return m_path; }
    // level: debug, info, warning or error; debug lines only with debug (TestDisk's /debug).
    // heading: the line that starts this session's part of the log.
    void write(const QString &level, const QString &text, const QString &mode, bool debug,
               const QString &heading);
    // Each session's part starts with a blank line, then this: when, and which versions.
    static QString heading(const QDateTime &when, const QString &salvor, const QString &testdisk);

private:
    QString m_path;
    QFile m_file;
    bool m_started = false;
};
