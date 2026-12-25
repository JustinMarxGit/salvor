// SPDX-License-Identifier: GPL-3.0-or-later
#include "Desktop.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "SearchFolders.h"
#include "updater/SameDrive.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPalette>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>

#include <algorithm>

namespace {
QString g_startupPath;
bool g_restart = false;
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

void Desktop::openFolder(const QString &folder) const
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void Desktop::shareColours(QObject *palette) const
{
    // A QML palette's colour roles, by their names there.
    static const QList<QPair<const char *, QPalette::ColorRole>> roles{
        {"window", QPalette::Window},           {"windowText", QPalette::WindowText},
        {"base", QPalette::Base},               {"alternateBase", QPalette::AlternateBase},
        {"text", QPalette::Text},               {"button", QPalette::Button},
        {"buttonText", QPalette::ButtonText},   {"brightText", QPalette::BrightText},
        {"highlight", QPalette::Highlight},     {"highlightedText", QPalette::HighlightedText},
        {"placeholderText", QPalette::PlaceholderText},
        {"toolTipBase", QPalette::ToolTipBase}, {"toolTipText", QPalette::ToolTipText},
        {"light", QPalette::Light},             {"midlight", QPalette::Midlight},
        {"mid", QPalette::Mid},                 {"dark", QPalette::Dark},
        {"shadow", QPalette::Shadow},           {"link", QPalette::Link},
        {"linkVisited", QPalette::LinkVisited}, {"accent", QPalette::Accent}};
    if (!palette)
        return;
    QPalette shared = QGuiApplication::palette();
    for (const auto &[name, role] : roles) {
        const QColor colour = palette->property(name).value<QColor>();
        if (colour.isValid())
            shared.setColor(role, colour);
    }
    QGuiApplication::setPalette(shared);
}

QString Desktop::homeFolder() const
{
    return QDir::toNativeSeparators(QDir::homePath());
}

QString Desktop::downloadsFolder() const
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return QDir::toNativeSeparators(!folder.isEmpty() && QFileInfo(folder).isDir() ? folder : QDir::homePath());
}

QString Desktop::joinPath(const QString &folder, const QString &name) const
{
    return QDir::toNativeSeparators(QDir(folder).filePath(name));
}

QString Desktop::parentFolder(const QString &path) const
{
    return QDir::toNativeSeparators(QFileInfo(QDir::cleanPath(path)).path());
}

bool Desktop::makeFolder(const QString &path) const
{
    const bool made = !path.isEmpty() && QDir().mkpath(path);
    if (!made)
        AppLog::write(QStringLiteral("couldn't make the folder %1").arg(path));
    return made;
}

QUrl Desktop::fileUrl(const QString &path) const
{
    return QUrl::fromLocalFile(path);
}

void Desktop::openFile(const QString &path) const
{
    AppLog::write(QStringLiteral("opened %1").arg(path));
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

QString Desktop::readText(const QString &path) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return {};
    return QString::fromUtf8(file.readAll());
}

bool Desktop::writeText(const QString &path, const QString &text) const
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text.toUtf8()) >= 0 && file.commit();
}

bool Desktop::fileExists(const QString &path) const
{
    return !path.isEmpty() && QFileInfo(path).isFile();
}

double Desktop::fileSize(const QString &path) const
{
    const QFileInfo info(path);
    return !path.isEmpty() && info.isFile() ? double(info.size()) : -1;
}

QVariantMap Desktop::folderInfo(const QString &folder, const QString &source) const
{
    return inspectFolder(folder, source);
}

QVariantMap Desktop::inspectFolder(const QString &folder, const QString &source)
{
    QVariantMap info;
    const QFileInfo file(folder);
    const bool exists = !folder.isEmpty() && file.isDir();
    info.insert(QStringLiteral("exists"), exists);
    if (!exists) {
        info.insert(QStringLiteral("problem"), tr("This folder doesn't exist."));
        return info;
    }
    const QString path = file.absoluteFilePath();
    const bool sameDrive = !source.isEmpty() && !SameDrive::sourceUnder(path, {source}).isEmpty();
    info.insert(QStringLiteral("sameDrive"), sameDrive);
    const QStorageInfo storage(path);
    if (storage.isValid()) {
        info.insert(QStringLiteral("free"), double(storage.bytesAvailable()));
        info.insert(QStringLiteral("total"), double(storage.bytesTotal()));
        QString name = storage.displayName();
        // An unnamed volume is called by its mount point, which means nothing to most people
        // when it's "/".
        if (storage.isRoot() && (name.isEmpty() || name == storage.rootPath()))
            name = tr("System drive (%1)").arg(QDir::toNativeSeparators(storage.rootPath()));
        info.insert(QStringLiteral("volume"), name);
        // "vfat", "ext4", "NTFS"…: Create image checks FAT's 4 GB file limit.
        info.insert(QStringLiteral("fs"), QString::fromLatin1(storage.fileSystemType()));
        // On the volume the system or the home folder is on, not a card or another drive:
        // Fix a video file warns before a copy goes beside a video on a card.
        const QString root = storage.rootPath();
        info.insert(QStringLiteral("ownDrive"), root == QStorageInfo::root().rootPath()
                                                    || root == QStorageInfo(QDir::homePath()).rootPath());
    }
    QString problem;
    if (sameDrive)
        problem = tr("This folder is on the drive you're recovering from. Saving there could overwrite the "
                     "files you want back: choose a folder on another drive.");
    // Salvor removes a search's folder later, with everything in it.
    else if (!SearchFolders::holding(path).isEmpty())
        problem = tr("This folder belongs to one of Salvor's searches, which Salvor removes later with "
                     "everything in it. Choose a folder outside it.");
    // /tmp on many Linux systems: kept in memory, so the files would go at the next restart,
    // and a scan can fill the memory long before a drive would fill.
    else if (storage.isValid() && (storage.fileSystemType() == "tmpfs" || storage.fileSystemType() == "ramfs"))
        problem = tr("This folder is in the computer's memory, not on a drive: anything saved there is lost "
                     "when the computer restarts. Choose a folder on a drive.");
    else if (storage.isValid() && storage.isReadOnly())
        problem = tr("This folder is on a drive that can't be written to.");
    else if (!file.isWritable())
        problem = tr("You can't save files in this folder.");
#ifdef Q_OS_WIN
    // TestDisk opens files through Windows' older, code-page file functions.
    else if (std::any_of(path.cbegin(), path.cend(), [](QChar c) { return c.unicode() > 0x7e; }))
        problem = tr("Salvor can't yet save to a folder whose path has letters outside A to Z (such as é "
                     "or ü). Choose or create a folder such as C:\\Recovered.");
#endif
    if (!problem.isEmpty())
        info.insert(QStringLiteral("problem"), problem);
    return info;
}

void Desktop::restartWhenClosed(bool restart) const
{
    g_restart = restart;
}

bool Desktop::restartWanted()
{
    return g_restart;
}

bool Desktop::startAgain()
{
    QProcess process;
    // Qt keeps the path it found at start, from before an update replaced the file.
    process.setProgram(QCoreApplication::applicationFilePath());
#if defined(Q_OS_WIN)
    if (AppSettings::underLauncher())
        process.setProgram(QDir(AppSettings::installRoot()).filePath(QStringLiteral("salvor.exe")));
#else
    // This copy's own file is inside its AppImage mount, which goes when it closes.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    if (!appImage.isEmpty()) {
        process.setProgram(appImage);
        process.setProcessEnvironment(AppSettings::freshEnvironment());
    }
#endif
    if (!g_startupPath.isEmpty())
        process.setArguments({g_startupPath});
    const bool started = process.startDetached();
    AppLog::write(started ? QStringLiteral("restart: started %1").arg(process.program())
                          : QStringLiteral("restart: %1 couldn't be started: %2").arg(process.program(), process.errorString()));
    return started;
}
