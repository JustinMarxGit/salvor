// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppLog.h"

#include "AppSettings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

namespace {

bool g_debug = false;
constexpr qint64 kMaxLogSize = 5 * 1024 * 1024;

} // namespace

namespace AppLog {

QString folder()
{
    if (AppSettings::portableMode())
        return QCoreApplication::applicationDirPath() + QStringLiteral("/logs");
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/logs");
}

QString file()
{
    return folder() + QStringLiteral("/salvor.log");
}

void setDebug(bool on)
{
    g_debug = on;
}

void write(const QString &line)
{
    QDir().mkpath(folder());
    QFile log(file());
    if (log.size() > kMaxLogSize) {
        const QString previous = folder() + QStringLiteral("/salvor.1.log");
        QFile::remove(previous);
        QFile::rename(file(), previous);
    }
    if (!log.open(QIODevice::Append | QIODevice::Text))
        return;
    log.write(QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8());
    log.write("  ");
    log.write(line.toUtf8());
    log.write("\n");
}

void debug(const QString &line)
{
    if (g_debug)
        write(line);
}

} // namespace AppLog
