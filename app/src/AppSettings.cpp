// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppSettings.h"

#include "AppLog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>

namespace {

QString portableIni()
{
    return AppSettings::installRoot() + QStringLiteral("/salvor.ini");
}

const QStringList kThemes{QStringLiteral("system"), QStringLiteral("light"), QStringLiteral("dark")};
const QStringList kStartScreens{QStringLiteral("guided"), QStringLiteral("drives")};
constexpr int kRecentImages = 8;

} // namespace

AppSettings::AppSettings(QObject *parent) : AppSettings(openSettings(), parent)
{
}

AppSettings::AppSettings(std::unique_ptr<QSettings> settings, QObject *parent)
    : QObject(parent), m_settings(std::move(settings))
{
    AppLog::setDebug(debugLog());
}

std::unique_ptr<QSettings> AppSettings::openSettings()
{
    return portableMode() ? std::make_unique<QSettings>(portableIni(), QSettings::IniFormat)
                          : std::make_unique<QSettings>();
}

bool AppSettings::portableMode()
{
    return QFile::exists(portableIni());
}

bool AppSettings::underLauncher()
{
#if defined(Q_OS_WIN)
    QDir dir(QCoreApplication::applicationDirPath());
    return dir.dirName().startsWith(QLatin1String("app-")) && dir.cdUp()
           && QFile::exists(dir.filePath(QStringLiteral("salvor.exe")));
#else
    return false;
#endif
}

QString AppSettings::installRoot()
{
    QDir dir(QCoreApplication::applicationDirPath());
    if (underLauncher())
        dir.cdUp();
    return dir.absolutePath();
}

QString AppSettings::theme() const
{
    const QString value = m_settings->value(QStringLiteral("General/theme")).toString();
    return kThemes.contains(value) ? value : QStringLiteral("system");
}

QString AppSettings::recoveryFolder() const
{
    return m_settings->value(QStringLiteral("DeepScan/folder")).toString();
}

void AppSettings::setRecoveryFolder(const QString &folder)
{
    if (folder != recoveryFolder())
        set(QStringLiteral("DeepScan/folder"), folder);
}

void AppSettings::setTheme(const QString &theme)
{
    if (kThemes.contains(theme))
        set(QStringLiteral("General/theme"), theme);
}

QString AppSettings::startScreen() const
{
    const QString value = m_settings->value(QStringLiteral("General/startScreen")).toString();
    return kStartScreens.contains(value) ? value : QStringLiteral("guided");
}

void AppSettings::setStartScreen(const QString &screen)
{
    if (kStartScreens.contains(screen))
        set(QStringLiteral("General/startScreen"), screen);
}

bool AppSettings::expertMode() const
{
    return m_settings->value(QStringLiteral("General/expertMode"), false).toBool();
}

void AppSettings::setExpertMode(bool on)
{
    set(QStringLiteral("General/expertMode"), on);
}

bool AppSettings::debugLog() const
{
    return m_settings->value(QStringLiteral("logging/debug"), false).toBool();
}

void AppSettings::setDebugLog(bool on)
{
    AppLog::setDebug(on);
    set(QStringLiteral("logging/debug"), on);
}

QStringList AppSettings::recentImages() const
{
    return m_settings->value(QStringLiteral("sources/recentImages")).toStringList();
}

void AppSettings::addRecentImage(const QString &path)
{
    QStringList images = recentImages();
    images.removeAll(path);
    images.prepend(path);
    while (images.size() > kRecentImages)
        images.removeLast();
    set(QStringLiteral("sources/recentImages"), images);
}

void AppSettings::forgetRecentImage(const QString &path)
{
    QStringList images = recentImages();
    if (images.removeAll(path) > 0)
        set(QStringLiteral("sources/recentImages"), images);
}

QString AppSettings::logFile() const
{
    return AppLog::file();
}

void AppSettings::set(const QString &key, const QVariant &value)
{
    if (m_settings->value(key) == value)
        return;
    m_settings->setValue(key, value);
    m_settings->sync();
    emit changed();
}
