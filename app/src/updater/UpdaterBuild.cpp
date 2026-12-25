// SPDX-License-Identifier: GPL-3.0-or-later
// The app's own updater setup, from the build: the keys in packaging/update-keys.txt,
// the feed and release addresses, and how this copy was installed. Tests leave this
// file out and make their own setup.
#include "Updater.h"

#include "AppSettings.h"
#include "UpdateKeys.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

UpdaterSetup UpdaterSetup::fromBuild()
{
    UpdaterSetup setup;
    for (const char *line : kUpdateKeys) {
        if (!line)
            break;
        if (const auto key = parseMinisignKey(QByteArray(line)))
            setup.keys.append(*key);
    }
    setup.feedUrl = QStringLiteral(SALVOR_UPDATE_FEED_URL);
    setup.releasesUrl = QStringLiteral(SALVOR_RELEASES_URL);
    // GitHub's list of the same releases: https://github.com/<owner>/<repo>/releases/download/
    // is listed at https://api.github.com/repos/<owner>/<repo>/releases.
    static const QRegularExpression github(QStringLiteral(R"(^https://github\.com/([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)/releases/download/$)"));
    if (const QRegularExpressionMatch match = github.match(setup.releasesUrl); match.hasMatch())
        setup.listUrl = QStringLiteral("https://api.github.com/repos/%1/%2/releases?per_page=100").arg(match.captured(1), match.captured(2));
    setup.installed = Version::parse(QStringLiteral(SALVOR_VERSION)).value_or(Version());
#if defined(SALVOR_UPDATER_OFF)
    setup.kind = QStringLiteral("off");
#elif defined(SALVOR_UPDATER_PACKAGED)
    setup.kind = QStringLiteral("package");
#elif defined(Q_OS_WIN)
    // Under the launcher: installed if Inno Setup's uninstaller is beside it, otherwise
    // a portable copy. Anything else (a build folder) can't update itself.
    if (AppSettings::underLauncher()) {
        setup.root = AppSettings::installRoot();
        setup.kind = QFile::exists(QDir(setup.root).filePath(QStringLiteral("unins000.exe"))) ? QStringLiteral("setup")
                                                                                             : QStringLiteral("portable");
    } else {
        setup.kind = QStringLiteral("other");
    }
#else
    // The AppImage runtime names the file it runs from; it counts only if this program
    // is inside that AppImage's mount, not merely started from it.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QString appDir = qEnvironmentVariable("APPDIR");
    if (!appImage.isEmpty() && !appDir.isEmpty() && QFileInfo(appImage).isFile()
        && QCoreApplication::applicationFilePath().startsWith(appDir + QLatin1Char('/'))) {
        setup.kind = QStringLiteral("appimage");
        setup.appImage = QFileInfo(appImage).absoluteFilePath();
    } else if (QFile::exists(QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("../share/salvor/updated-by-package-manager")))) {
        // The AppImage's files installed by a package, such as the AUR's salvor-bin.
        setup.kind = QStringLiteral("package");
    } else {
        setup.kind = QStringLiteral("other");
    }
#endif
    return setup;
}

Updater::Updater(QObject *parent) : Updater(UpdaterSetup::fromBuild(), parent)
{
    const QString pretendState = qEnvironmentVariable("SALVOR_DEV_UPDATE");
    if (!pretendState.isEmpty())
        pretend(pretendState);
}
