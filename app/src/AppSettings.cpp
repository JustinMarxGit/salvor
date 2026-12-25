// SPDX-License-Identifier: GPL-3.0-or-later
#include "AppSettings.h"

#include "AppLog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace {

QString portableIni()
{
    return AppSettings::installRoot() + QStringLiteral("/salvor.ini");
}

const QStringList kThemes{QStringLiteral("system"), QStringLiteral("light"), QStringLiteral("dark")};
// A language code as translation files name them: "de", "pt_BR".
const QRegularExpression kLanguage(QStringLiteral("^[a-z]{2,3}(_[A-Z]{2})?$"));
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
    auto usual = portableMode() ? std::make_unique<QSettings>(portableIni(), QSettings::IniFormat)
                                : std::make_unique<QSettings>();
    // A screenshot run (docs/building.md) reads the settings as usual but keeps what it
    // changes in a copy that goes when it quits: a development aid such as
    // SALVOR_DEV_DEEPSCAN_FOLDER mustn't become the recovery folder of whoever runs it.
    if (!qEnvironmentVariableIsSet("SALVOR_SCREENSHOT"))
        return usual;
    // Copied once: the updater opens the settings too, and mustn't undo the run's changes.
    static QTemporaryDir scratch;
    static bool copied = false;
    auto copy = std::make_unique<QSettings>(scratch.filePath(QStringLiteral("salvor.ini")), QSettings::IniFormat);
    if (!copied) {
        for (const QString &key : usual->allKeys())
            copy->setValue(key, usual->value(key));
        copied = true;
    }
    return copy;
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

QProcessEnvironment AppSettings::freshEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString appDir = env.value(QStringLiteral("APPDIR"));
    const QStringList keys = env.keys();
    for (const QString &key : keys) {
        if (!appDir.isEmpty() && env.value(key).contains(appDir))
            env.remove(key);
    }
    for (const char *key : {"APPIMAGE", "APPDIR", "ARGV0", "OWD"})
        env.remove(QLatin1String(key));
    return env;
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

QString AppSettings::language() const
{
    const QString value = m_settings->value(QStringLiteral("General/language")).toString();
    return kLanguage.match(value).hasMatch() ? value : QString();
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

QString AppSettings::saveFolder() const
{
    return m_settings->value(QStringLiteral("Save/folder")).toString();
}

void AppSettings::setSaveFolder(const QString &folder)
{
    set(QStringLiteral("Save/folder"), folder);
}

bool AppSettings::saveAlways() const
{
    return m_settings->value(QStringLiteral("Save/always"), false).toBool();
}

void AppSettings::setSaveAlways(bool on)
{
    set(QStringLiteral("Save/always"), on);
}

QString AppSettings::scanFormats() const
{
    return m_settings->value(QStringLiteral("DeepScan/formats")).toString();
}

void AppSettings::setScanFormats(const QString &cfg)
{
    set(QStringLiteral("DeepScan/formats"), cfg);
}

int AppSettings::scanParanoid() const
{
    bool ok = false;
    const int level = m_settings->value(QStringLiteral("DeepScan/paranoid")).toInt(&ok);
    return ok && level >= 0 && level <= 2 ? level : 1;
}

void AppSettings::setScanParanoid(int level)
{
    if (level >= 0 && level <= 2)
        set(QStringLiteral("DeepScan/paranoid"), level);
}

bool AppSettings::scanKeepCorrupted() const
{
    return m_settings->value(QStringLiteral("DeepScan/keepCorrupted"), false).toBool();
}

void AppSettings::setScanKeepCorrupted(bool on)
{
    set(QStringLiteral("DeepScan/keepCorrupted"), on);
}

bool AppSettings::scanLowMemory() const
{
    return m_settings->value(QStringLiteral("DeepScan/lowMemory"), false).toBool();
}

void AppSettings::setScanLowMemory(bool on)
{
    set(QStringLiteral("DeepScan/lowMemory"), on);
}

QString AppSettings::signatures() const
{
    return m_settings->value(QStringLiteral("DeepScan/signatures")).toString();
}

void AppSettings::setSignatures(const QString &text)
{
    set(QStringLiteral("DeepScan/signatures"), text);
}

QString AppSettings::imagesBegun() const
{
    return m_settings->value(QStringLiteral("Image/begun")).toString();
}

void AppSettings::setImagesBegun(const QString &json)
{
    set(QStringLiteral("Image/begun"), json);
}

QStringList AppSettings::searchPlaces() const
{
    return m_settings->value(QStringLiteral("Searches/places")).toStringList();
}

void AppSettings::setSearchPlaces(const QStringList &places)
{
    set(QStringLiteral("Searches/places"), places);
}

QString AppSettings::scanNotes() const
{
    return m_settings->value(QStringLiteral("Searches/scans")).toString();
}

void AppSettings::setScanNotes(const QString &json)
{
    set(QStringLiteral("Searches/scans"), json);
}

QString AppSettings::toolLog() const
{
    const QString mode = m_settings->value(QStringLiteral("Logging/tool")).toString();
    return mode == QLatin1String("create") || mode == QLatin1String("none") ? mode : QStringLiteral("append");
}

void AppSettings::setToolLog(const QString &mode)
{
    if (mode != QLatin1String("append") && mode != QLatin1String("create") && mode != QLatin1String("none"))
        return;
    set(QStringLiteral("Logging/tool"), mode);
}

QString AppSettings::toolLogName() const
{
    const QString name = m_settings->value(QStringLiteral("Logging/name")).toString();
    return goodLogName(name) ? name : QStringLiteral("photorec.log");
}

void AppSettings::setToolLogName(const QString &name)
{
    if (goodLogName(name))
        set(QStringLiteral("Logging/name"), name);
}

bool AppSettings::goodLogName(const QString &name)
{
    if (name.size() <= 4 || name.toUtf8().size() > 100 || name.startsWith(QLatin1Char('.'))
        || !name.endsWith(QLatin1String(".log")))
        return false;
    for (const QChar c : name) {
        if (c.unicode() < 0x20 || QStringLiteral("/\\:<>\"|?*").contains(c))
            return false;
    }
    return true;
}

QString AppSettings::diskTables() const
{
    return m_settings->value(QStringLiteral("Disks/tables")).toString();
}

void AppSettings::setDiskTables(const QString &json)
{
    set(QStringLiteral("Disks/tables"), json);
}

QString AppSettings::diskOptions() const
{
    return m_settings->value(QStringLiteral("Disks/options")).toString();
}

void AppSettings::setDiskOptions(const QString &json)
{
    set(QStringLiteral("Disks/options"), json);
}

void AppSettings::setTheme(const QString &theme)
{
    if (kThemes.contains(theme))
        set(QStringLiteral("General/theme"), theme);
}

void AppSettings::setLanguage(const QString &code)
{
    if (code.isEmpty() || kLanguage.match(code).hasMatch())
        set(QStringLiteral("General/language"), code);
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

bool AppSettings::readOnly() const
{
    return m_settings->value(QStringLiteral("safety/readOnly"), false).toBool();
}

void AppSettings::setReadOnly(bool on)
{
    set(QStringLiteral("safety/readOnly"), on);
}

bool AppSettings::partitionAlign() const
{
    return m_settings->value(QStringLiteral("partitions/align"), true).toBool();
}

void AppSettings::setPartitionAlign(bool on)
{
    set(QStringLiteral("partitions/align"), on);
}

bool AppSettings::partitionDump() const
{
    return m_settings->value(QStringLiteral("partitions/dump"), false).toBool();
}

void AppSettings::setPartitionDump(bool on)
{
    set(QStringLiteral("partitions/dump"), on);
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
