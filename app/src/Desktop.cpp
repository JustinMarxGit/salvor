// SPDX-License-Identifier: GPL-3.0-or-later
#include "Desktop.h"

#include "AppLog.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>

namespace {
QString g_startupPath;
}

Desktop::Desktop(QObject *parent) : QObject(parent) {}

QString Desktop::startupPath() const
{
    return g_startupPath;
}

void Desktop::setStartupPath(const QString &path)
{
    g_startupPath = path;
}

QString Desktop::version() const
{
    return QCoreApplication::applicationVersion();
}

QString Desktop::buildId() const
{
    return QStringLiteral(SALVOR_BUILD_ID);
}

QString Desktop::platform() const
{
#ifdef Q_OS_WIN
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}

QString Desktop::qtVersion() const
{
    return QString::fromLatin1(qVersion());
}

void Desktop::copyText(const QString &text) const
{
    QGuiApplication::clipboard()->setText(text);
}

QString Desktop::localPath(const QUrl &url) const
{
    return QDir::toNativeSeparators(url.toLocalFile());
}

QString Desktop::fileName(const QString &path) const
{
    return QFileInfo(path).fileName();
}

void Desktop::openLog() const
{
    AppLog::write(QStringLiteral("log opened"));
    QDesktopServices::openUrl(QUrl::fromLocalFile(AppLog::file()));
}

QString Desktop::devOption(const QString &name) const
{
    return qEnvironmentVariable(("SALVOR_DEV_" + name.toUpper()).toLatin1().constData());
}

void Desktop::openLogFolder() const
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(AppLog::folder()));
}
