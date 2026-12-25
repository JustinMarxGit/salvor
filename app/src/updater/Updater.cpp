// SPDX-License-Identifier: GPL-3.0-or-later
#include "Updater.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "SameDrive.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#if defined(Q_OS_WIN)
#include <QWinEventNotifier>
#include <qt_windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#endif

namespace {

constexpr int kFirstCheckDelayMs = 15 * 1000;
constexpr int kRecheckMs = 60 * 60 * 1000;
constexpr qint64 kCheckEverySecs = 24 * 60 * 60;
constexpr int kTransferTimeoutMs = 60 * 1000;
// Long enough for the previous version to have closed after handing over.
constexpr int kTidyUpDelayMs = 60 * 1000;

QString keyFor(const char *name)
{
    return QStringLiteral("updates/") + QLatin1String(name);
}

// The versions that didn't start properly, oldest first: updates/failedVersions, separated
// by spaces, which the Windows launcher reads too (app/launcher/launcher.c).
constexpr int kFailedVersionsKept = 8;

QStringList failedVersions(const QSettings &settings)
{
    return settings.value(keyFor("failedVersions")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

void setFailed(QSettings &settings, const QString &version, bool failed)
{
    QStringList list = failedVersions(settings);
    list.removeAll(version);
    if (failed)
        list.append(version);
    while (list.size() > kFailedVersionsKept)
        list.removeFirst();
    if (list.isEmpty())
        settings.remove(keyFor("failedVersions"));
    else
        settings.setValue(keyFor("failedVersions"), list.join(QLatin1Char(' ')));
    settings.sync();
}

QString native(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

QByteArray sha256Of(const QString &path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray();
}

void stopProcess(qint64 pid)
{
#if defined(Q_OS_WIN)
    if (HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, DWORD(pid))) {
        TerminateProcess(process, 1);
        // So its files can be removed.
        WaitForSingleObject(process, 5000);
        CloseHandle(process);
    }
#else
    ::kill(pid_t(pid), SIGTERM);
#endif
}

bool processGone(qint64 pid)
{
#if defined(Q_OS_WIN)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process)
        return true;
    DWORD code = 0;
    const bool gone = GetExitCodeProcess(process, &code) && code != STILL_ACTIVE;
    CloseHandle(process);
    return gone;
#else
    return ::kill(pid_t(pid), 0) != 0 && errno == ESRCH;
#endif
}

#if defined(Q_OS_WIN)
// tar.exe has come with Windows since 10 version 1803, and it reads zip files.
QString systemTar()
{
    wchar_t folder[MAX_PATH];
    const UINT length = GetSystemDirectoryW(folder, MAX_PATH);
    return QString::fromWCharArray(folder, int(length)) + QStringLiteral("\\tar.exe");
}

// app-<version> in an unpacked portable zip: at its top, or one folder down.
QString findAppFolder(const QString &unpacked, const QString &version)
{
    const QString name = QStringLiteral("app-") + version;
    const QDir top(unpacked);
    if (QFile::exists(top.filePath(name + QStringLiteral("/salvor.exe"))))
        return top.filePath(name);
    const QStringList folders = top.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &folder : folders) {
        const QString candidate = top.filePath(folder + QLatin1Char('/') + name);
        if (QFile::exists(candidate + QStringLiteral("/salvor.exe")))
            return candidate;
    }
    return {};
}
#endif

#if defined(Q_OS_UNIX)
// rename(2): atomic, and it replaces the target. QFile::rename does neither.
bool moveOver(const QString &from, const QString &to, QString *why)
{
    if (::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0)
        return true;
    if (why)
        *why = QString::fromLocal8Bit(std::strerror(errno));
    return false;
}
#endif

} // namespace

// One download: the lambdas that feed it keep it alive, so a download that's been
// replaced still tidies up after itself.
struct Updater::Download
{
    enum class Stop { None, Cancelled, TooBig, WriteFailed };
    UpdateAsset asset;  // for a chosen version, size is only the most it may be
    QString target;  // where the checked file ends up; it arrives as target.part
    // Install a specific version: the feed it becomes once its .minisig holds.
    std::optional<UpdateFeed> chosen;
    QByteArray minisig;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    Stop stop = Stop::None;
};

Updater::Updater(const UpdaterSetup &setup, QObject *parent)
    : QObject(parent), m_setup(setup),
      m_settings(setup.settingsFile.isEmpty() ? AppSettings::openSettings()
                                              : std::make_unique<QSettings>(setup.settingsFile, QSettings::IniFormat)),
      m_network(new QNetworkAccessManager(this)), m_handOverTimer(new QTimer(this)), m_watchTimer(new QTimer(this))
{
    m_handOverTimer->setSingleShot(true);
    connect(m_handOverTimer, &QTimer::timeout, this, [this] {
        handOverFailed(tr("its window didn't open within %n seconds", nullptr, m_setup.handOverSeconds));
    });
    connect(m_watchTimer, &QTimer::timeout, this, [this] {
        if (m_newPid > 0 && processGone(m_newPid))
            handOverFailed(tr("it closed before its window opened"));
    });

    if (m_setup.kind == QStringLiteral("off")) {
        m_state = Disabled;
        m_problem = tr("This copy of Salvor was built without the updater.");
        return;
    }
    if (m_setup.keys.isEmpty()) {
        m_state = Disabled;
        m_problem = tr("This copy of Salvor was built without the keys that check updates, so it can't look for them.");
        return;
    }
    QTimer::singleShot(kFirstCheckDelayMs, this, &Updater::maybeCheck);
    QTimer::singleShot(kTidyUpDelayMs, this, &Updater::tidyUp);
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &Updater::maybeCheck);
    timer->start(kRecheckMs);
}

Updater::~Updater() = default;

QString Updater::channel() const
{
    const QString value = m_settings->value(keyFor("channel")).toString();
    if (value == QStringLiteral("stable") || value == QStringLiteral("test"))
        return value;
    // A test build follows test builds until told otherwise.
    return m_setup.installed.isPrerelease() ? QStringLiteral("test") : QStringLiteral("stable");
}

void Updater::setChannel(const QString &channel)
{
    if (channel == this->channel() || (channel != QStringLiteral("stable") && channel != QStringLiteral("test"))
        || m_state == Installing)
        return;
    m_settings->setValue(keyFor("channel"), channel);
    AppLog::write(QStringLiteral("update: channel %1").arg(channel));
    if (m_state == Disabled) {
        emit changed();
        return;
    }
    // Whatever was on its way belongs to the other channel.
    if (QNetworkReply *reply = m_reply.data()) {
        m_reply = nullptr;
        m_download.reset();
        reply->abort();
    }
    m_feed.reset();
    setState(Idle);
    check();
}

bool Updater::autoCheck() const
{
    return m_settings->value(keyFor("autoCheck"), true).toBool();
}

void Updater::setAutoCheck(bool on)
{
    if (on == autoCheck())
        return;
    m_settings->setValue(keyFor("autoCheck"), on);
    emit changed();
}

QDateTime Updater::lastChecked() const
{
    return m_settings->value(keyFor("lastChecked")).toDateTime();
}

QString Updater::location() const
{
    if (m_setup.kind == QStringLiteral("appimage"))
        return m_setup.appImage;
    if (!m_setup.root.isEmpty())
        return native(m_setup.root);
    return native(QCoreApplication::applicationDirPath());
}

QUrl Updater::releasesPage() const
{
    // GitHub's downloads are under <repository>/releases/download/.
    QString page = m_setup.releasesUrl;
    if (page.endsWith(QStringLiteral("/download/")))
        page.chop(int(qstrlen("download/")));
    return QUrl(page);
}

QString Updater::assetKind() const
{
    if (m_setup.kind == QStringLiteral("appimage"))
        return QStringLiteral("linux-x86_64-appimage");
    if (m_setup.kind == QStringLiteral("portable"))
        return QStringLiteral("windows-x64-portable");
    if (m_setup.kind == QStringLiteral("setup"))
        return QStringLiteral("windows-x64-setup");
    return QString();
}

bool Updater::canDownload() const
{
    return m_feed && !assetKind().isEmpty() && m_feed->assets.contains(assetKind());
}

bool Updater::rolledBack() const
{
    return m_feed && failedVersions(*m_settings).contains(newVersion());
}

bool Updater::attention() const
{
    switch (m_state) {
    case Downloading:
    case Installing:
        return true;
    case Available:
    case Ready:
        return m_alert || (m_settings->value(keyFor("dismissed")).toString() != newVersion() && !rolledBack());
    default:
        return false;
    }
}

void Updater::dismiss()
{
    m_alert = false;
    if (m_feed)
        m_settings->setValue(keyFor("dismissed"), newVersion());
    emit changed();
}

void Updater::setSourcesInUse(const QStringList &sources)
{
    if (sources == m_sourcesInUse)
        return;
    m_sourcesInUse = sources;
    emit sourcesInUseChanged();
}

void Updater::setState(State state, const QString &problem, bool alert)
{
    m_state = state;
    m_problem = problem;
    m_alert = alert;
    if (!problem.isEmpty())
        AppLog::write(QStringLiteral("update: %1").arg(problem));
    emit changed();
}

void Updater::maybeCheck()
{
    if (!autoCheck() || m_alert
        || (m_state != Idle && m_state != UpToDate && m_state != Available && m_state != Failed))
        return;
    const QDateTime last = lastChecked();
    const qint64 age = last.isValid() ? last.secsTo(QDateTime::currentDateTimeUtc()) : kCheckEverySecs;
    // A clock that went back more than an hour shouldn't stop the checks.
    if (age >= kCheckEverySecs || age < -3600)
        check();
}

QString Updater::shownVersion() const
{
    if (m_download && m_download->chosen)
        return m_download->chosen->version.toString();
    return newVersion();
}

QUrl Updater::shownNotes() const
{
    if (m_download && m_download->chosen)
        return m_download->chosen->notes;
    return notes();
}

bool Updater::refusedWhilePretending()
{
    if (!m_pretend)
        return false;
    setState(m_state, tr("Nothing is downloaded or installed while Salvor shows made-up updates (SALVOR_DEV_UPDATE)."), true);
    return true;
}

void Updater::check()
{
    if (m_state == Disabled || m_state == Checking || m_state == Downloading || m_state == Installing)
        return;
    if (refusedWhilePretending())
        return;
    const QUrl url(QString(m_setup.feedUrl).replace(QStringLiteral("{channel}"), channel()));
    AppLog::write(QStringLiteral("update: checking %1").arg(url.toString()));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Salvor/%1").arg(installedVersion()));
    request.setTransferTimeout(kTransferTimeoutMs);
    QNetworkReply *reply = m_network->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] { feedArrived(reply); });
    setState(Checking);
}

void Updater::feedArrived(QNetworkReply *reply)
{
    reply->deleteLater();
    if (reply != m_reply)
        return;
    m_reply = nullptr;
    // No feed for the channel: nothing has been released on it yet (Releases, before the
    // first release). The server was reached, so it isn't a failed check.
    if (reply->error() == QNetworkReply::ContentNotFoundError) {
        m_feed.reset();
        m_settings->setValue(keyFor("lastChecked"), QDateTime::currentDateTimeUtc());
        setState(UpToDate, channel() == QStringLiteral("stable")
                               ? tr("Nothing has been released on this channel yet: so far there are only test builds.")
                               : tr("Nothing has been released on this channel yet."));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        setState(Failed, tr("Couldn't reach the update server: %1").arg(reply->errorString()));
        return;
    }
    QString why;
    auto feed = readUpdateFeed(reply->readAll(), channel(), m_setup.keys, m_setup.releasesUrl, &why);
    if (!feed) {
        setState(Failed, tr("The update information was refused: %1.").arg(why));
        return;
    }
    // Older than a feed already seen: an old copy served again, which could hold back a
    // fix. Refused.
    const QString seenKey = keyFor("newestSeen/") + channel();
    const auto seen = Version::parse(m_settings->value(seenKey).toString());
    if (seen && feed->version < *seen) {
        setState(Failed, tr("The update information names %1, but Salvor has already seen %2 on this channel, so it was refused.")
                             .arg(feed->version.toString(), seen->toString()));
        return;
    }
    m_settings->setValue(seenKey, feed->version.toString());
    m_settings->setValue(keyFor("lastChecked"), QDateTime::currentDateTimeUtc());

    if (feed->version <= m_setup.installed) {
        m_feed.reset();
        AppLog::write(QStringLiteral("update: %1 is the newest on the %2 channel").arg(installedVersion(), channel()));
        setState(UpToDate);
        return;
    }
    m_feed = std::move(feed);
    AppLog::write(QStringLiteral("update: %1 is out on the %2 channel").arg(newVersion(), channel()));
    if (!assetKind().isEmpty() && !canDownload()) {
        setState(Available, tr("This version has no download for this kind of copy; get it from its release page."));
        return;
    }
    setState(alreadyDownloaded() ? Ready : Available);
}

// Beside the AppImage, or inside the portable folder, so the new version lands on the
// drive it will run from. An installer goes to the user's own app data.
QString Updater::downloadFolder() const
{
    if (m_setup.kind == QStringLiteral("appimage"))
        return QFileInfo(m_setup.appImage).absolutePath();
    if (m_setup.kind == QStringLiteral("portable"))
        return QDir(m_setup.root).filePath(QStringLiteral("updates"));
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/updates");
}

QString Updater::downloadedPath() const
{
    return pathFor(m_feed ? m_feed->assets.value(assetKind()).name : QString());
}

QString Updater::pathFor(const QString &name) const
{
    // Hidden beside the AppImage until it takes its place.
    const QString prefix = m_setup.kind == QStringLiteral("appimage") ? QStringLiteral(".") : QString();
    return QDir(downloadFolder()).filePath(prefix + name);
}

bool Updater::alreadyDownloaded() const
{
    if (!canDownload())
        return false;
    const UpdateAsset asset = m_feed->assets.value(assetKind());
    QFile file(downloadedPath());
    if (file.size() != asset.size || !file.open(QIODevice::ReadOnly))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) && hash.result() == asset.sha256;
}

QString Updater::refusedBecauseOfSource(const QString &folder) const
{
    const QString source = SameDrive::sourceUnder(folder, m_sourcesInUse);
    if (source.isEmpty())
        return {};
    return tr("The update would be saved in %1, which is on %2, the drive you're recovering from. "
              "Close that drive first, or keep Salvor on another drive.")
        .arg(native(folder), source);
}

void Updater::download()
{
    if ((m_state != Available && m_state != Ready) || !canDownload())
        return;
    if (refusedWhilePretending())
        return;
    if (alreadyDownloaded()) {
        setState(Ready);
        return;
    }
    const QString folder = downloadFolder();
    if (const QString refused = refusedBecauseOfSource(folder); !refused.isEmpty()) {
        setState(Available, refused, true);
        return;
    }
    auto download = std::make_shared<Download>();
    download->asset = m_feed->assets.value(assetKind());
    download->target = downloadedPath();
    startDownload(download);
}

void Updater::startDownload(const std::shared_ptr<Download> &download)
{
    const QString folder = QFileInfo(download->target).absolutePath();
    download->file.setFileName(download->target + QStringLiteral(".part"));
    if (!QDir().mkpath(folder) || !download->file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Unbuffered)) {
        setState(download->chosen ? restState() : Available,
                 tr("Salvor can't write to %1, so it can't download the update there.").arg(native(folder)), true);
        return;
    }
    m_download = download;
    m_progress = 0;
    emit progressChanged();
    AppLog::write(QStringLiteral("update: downloading %1").arg(download->asset.url.toString()));
    QNetworkRequest request(download->asset.url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Salvor/%1").arg(installedVersion()));
    request.setTransferTimeout(kTransferTimeoutMs);
    QNetworkReply *reply = m_network->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, download] {
        const QByteArray chunk = reply->readAll();
        if (download->stop != Download::Stop::None)
            return;
        // Never more than the signed feed said (for a chosen version, than the list said).
        if (download->file.pos() + chunk.size() > download->asset.size) {
            download->stop = Download::Stop::TooBig;
            reply->abort();
            return;
        }
        if (download->file.write(chunk) != chunk.size()) {
            download->stop = Download::Stop::WriteFailed;
            reply->abort();
            return;
        }
        download->hash.addData(chunk);
        if (download == m_download) {
            m_progress = double(download->file.pos()) / double(download->asset.size);
            emit progressChanged();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, download] { downloadFinished(reply, download); });
    setState(Downloading);
}

void Updater::cancel()
{
    if (m_state != Downloading || !m_download || !m_reply)
        return;
    m_download->stop = Download::Stop::Cancelled;
    m_reply->abort();
}

void Updater::downloadFinished(QNetworkReply *reply, const std::shared_ptr<Download> &download)
{
    reply->deleteLater();
    const qint64 size = download->file.pos();
    download->file.close();
    const bool written = download->file.error() == QFileDevice::NoError;
    const QString part = download->file.fileName();
    if (download != m_download) {
        QFile::remove(part);
        return;
    }
    m_download.reset();
    m_reply = nullptr;
    using Stop = Download::Stop;
    const State back = download->chosen ? restState() : Available;
    if (download->stop == Stop::Cancelled) {
        QFile::remove(part);
        AppLog::write(QStringLiteral("update: download cancelled"));
        setState(back);
        return;
    }
    QString why;
    if (download->stop == Stop::WriteFailed || !written)
        why = tr("Salvor couldn't write the file (is the drive full?)");
    else if (download->stop == Stop::TooBig)
        why = download->chosen ? tr("the server sent more than the list of releases said")
                               : tr("the server sent more than the signed update information allows");
    else if (reply->error() != QNetworkReply::NoError)
        why = reply->errorString();
    else if (download->chosen) {
        // Checked against its own .minisig: the signed comment names this version and file.
        const UpdateAsset wanted = download->chosen->assets.value(assetKind());
        QString refused;
        const auto checked = signedRelease(part, download->minisig, &refused);
        if (!checked)
            why = refused;
        else if (checked->version != download->chosen->version || checked->name != wanted.name)
            why = tr("its signature is for %1, not %2").arg(checked->name, wanted.name);
        else {
            UpdateAsset asset = wanted;
            asset.size = checked->size;
            asset.sha256 = checked->sha256;
            download->chosen->assets.insert(assetKind(), asset);
        }
    } else if (size != download->asset.size || download->hash.result() != download->asset.sha256)
        why = tr("the file isn't the one the signed update information describes");
    if (!why.isEmpty()) {
        QFile::remove(part);
        setState(back, tr("The download didn't work: %1.").arg(why), true);
        return;
    }
    if (download->chosen)
        m_feed = download->chosen;
    QFile::remove(download->target);
    if (!QFile::rename(part, download->target)) {
        QFile::remove(part);
        setState(Available, tr("Salvor couldn't keep the downloaded file in %1.").arg(native(downloadFolder())), true);
        return;
    }
    AppLog::write(QStringLiteral("update: %1 downloaded and checked: %2").arg(newVersion(), download->target));
    setState(Ready, QString(), download->chosen.has_value());
}

void Updater::setJobRunning(bool running)
{
    if (running == m_jobRunning)
        return;
    m_jobRunning = running;
    emit sourcesInUseChanged();
}

void Updater::install()
{
    if (m_state != Ready)
        return;
    if (refusedWhilePretending())
        return;
    if (m_jobRunning) {
        setState(Ready, tr("A deep scan is running. Install the update when it has finished: installing restarts Salvor."), true);
        return;
    }
    // Checked again: the file sat in a folder others could write to.
    if (!alreadyDownloaded()) {
        QFile::remove(downloadedPath());
        setState(Available, tr("The downloaded file changed after it was checked, so Salvor deleted it. Download it again."), true);
        return;
    }
    if (const QString refused = refusedBecauseOfSource(downloadFolder()); !refused.isEmpty()) {
        setState(Ready, refused, true);
        return;
    }
    // Going back on purpose: the older copy shouldn't offer this version straight back.
    if (m_feed->version < m_setup.installed)
        m_settings->setValue(keyFor("dismissed"), installedVersion());
    if (m_setup.kind == QStringLiteral("appimage"))
        installAppImage();
    else if (m_setup.kind == QStringLiteral("portable"))
        installPortable();
    else if (m_setup.kind == QStringLiteral("setup"))
        installSetup();
    else
        setState(Ready, tr("This copy of Salvor can't install updates itself. Get the new version from its release page."), true);
}

// The new AppImage takes the old one's name, so menus and shortcuts keep working; the
// old one waits beside it, hidden, until the new one says it started properly.
void Updater::installAppImage()
{
#if defined(Q_OS_UNIX)
    const QString current = m_setup.appImage;
    const QString fresh = downloadedPath();
    const QFileInfo info(current);
    m_previous = info.dir().filePath(QStringLiteral(".%1.previous").arg(info.fileName()));
    QFile::setPermissions(fresh, QFile::permissions(current) | QFileDevice::ReadOwner | QFileDevice::ExeOwner
                                     | QFileDevice::ReadUser | QFileDevice::ExeUser);
    QFile::remove(m_previous);
    QString why;
    if (!moveOver(current, m_previous, &why)) {
        setState(Ready, tr("Salvor couldn't replace %1: %2. Get the new version from its release page, or keep Salvor in a folder you own.")
                            .arg(current, why), true);
        return;
    }
    if (!moveOver(fresh, current, &why)) {
        moveOver(m_previous, current, nullptr);
        setState(Ready, tr("Salvor couldn't replace %1: %2.").arg(current, why), true);
        return;
    }
    AppLog::write(QStringLiteral("update: %1 replaced by %2; the old one is kept as %3 until the new one starts")
                      .arg(current, newVersion(), m_previous));
    startNewCopy(current);
#endif
}

// The new app-<version> folder goes beside this one; the launcher starts the newest.
void Updater::installPortable()
{
#if defined(Q_OS_WIN)
    const QString version = newVersion();
    const QDir root(m_setup.root);
    const QString unpacked = root.filePath(QStringLiteral("updates/unpacked-") + version);
    QDir(unpacked).removeRecursively();
    if (!QDir().mkpath(unpacked)) {
        setState(Ready, tr("Salvor can't write to %1, so it can't install the update.").arg(native(unpacked)), true);
        return;
    }
    setState(Installing);
    auto *tar = new QProcess(this);
    tar->setProgram(systemTar());
    tar->setArguments({QStringLiteral("-xf"), native(downloadedPath()), QStringLiteral("-C"), native(unpacked)});
    const auto failed = [this, tar, unpacked](const QString &why) {
        tar->deleteLater();
        QDir(unpacked).removeRecursively();
        setState(Ready, tr("Salvor couldn't unpack the update: %1.").arg(why), true);
    };
    connect(tar, &QProcess::errorOccurred, this, [tar, failed](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            failed(tar->errorString());
    });
    connect(tar, &QProcess::finished, this, [this, tar, unpacked, version, root, failed](int code, QProcess::ExitStatus status) {
        if (status != QProcess::NormalExit || code != 0) {
            failed(QString::fromLocal8Bit(tar->readAllStandardError()).trimmed());
            return;
        }
        tar->deleteLater();
        const QString found = findAppFolder(unpacked, version);
        const QString target = root.filePath(QStringLiteral("app-") + version);
        QDir(target).removeRecursively();
        if (found.isEmpty() || !QDir().rename(found, target)) {
            QDir(unpacked).removeRecursively();
            setState(Ready, tr("The update's files aren't laid out as expected, or %1 couldn't be made.").arg(native(target)), true);
            return;
        }
        // A newer launcher, if the release has one: the running one can be renamed aside.
        const QString launcher = root.filePath(QStringLiteral("salvor.exe"));
        const QString newLauncher = QFileInfo(found).dir().filePath(QStringLiteral("salvor.exe"));
        if (QFile::exists(newLauncher) && sha256Of(newLauncher) != sha256Of(launcher)) {
            const QString old = launcher + QStringLiteral(".old");
            QFile::remove(old);
            if (QFile::rename(launcher, old) && !QFile::rename(newLauncher, launcher))
                QFile::rename(old, launcher);
        }
        QDir(unpacked).removeRecursively();
        m_newFolder = target;
        AppLog::write(QStringLiteral("update: unpacked %1 into %2").arg(version, native(target)));
        startNewCopy(target + QStringLiteral("/salvor.exe"));
    });
    tar->start();
#endif
}

// The installer needs administrator permission, so Windows asks. It adds the new
// app-<version> folder beside this one; then this copy starts it, as the user.
void Updater::installSetup()
{
#if defined(Q_OS_WIN)
    const QString path = native(downloadedPath());
    // Held open so nothing can change the file from this check until the installer is
    // done with it.
    const HANDLE lock = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        setState(Ready, tr("Salvor couldn't open the downloaded installer: %1.").arg(qt_error_string(int(GetLastError()))), true);
        return;
    }
    if (!alreadyDownloaded()) {
        CloseHandle(lock);
        QFile::remove(downloadedPath());
        setState(Available, tr("The downloaded file changed after it was checked, so Salvor deleted it. Download it again."), true);
        return;
    }
    // Silent, and never closing a running Salvor: it may be in the middle of a recovery.
    // The installer's own log goes beside Salvor's.
    const QString parameters = QStringLiteral("/SILENT /SUPPRESSMSGBOXES /NORESTART /NOCANCEL /SP- "
                                              "/NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /LOG=\"%1\"")
                                   .arg(native(QDir(AppLog::folder()).filePath(QStringLiteral("installer.log"))));
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = reinterpret_cast<LPCWSTR>(path.utf16());
    info.lpParameters = reinterpret_cast<LPCWSTR>(parameters.utf16());
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        const DWORD error = GetLastError();
        CloseHandle(lock);
        setState(Ready, error == ERROR_CANCELLED
                            ? tr("Installing the update needs administrator permission, and it wasn't given.")
                            : tr("The installer couldn't be started: %1.").arg(qt_error_string(int(error))), true);
        return;
    }
    AppLog::write(QStringLiteral("update: running the installer %1").arg(path));
    setState(Installing);
    auto *done = new QWinEventNotifier(info.hProcess, this);
    connect(done, &QWinEventNotifier::activated, this, [this, done, lock](HANDLE process) {
        done->setEnabled(false);
        done->deleteLater();
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        CloseHandle(lock);
        const QString program = QDir(m_setup.root).filePath(QStringLiteral("app-%1/salvor.exe").arg(newVersion()));
        if (code != 0) {
            setState(Ready, tr("The installer stopped before it finished (code %1). Its log is %2.")
                                .arg(code).arg(native(QDir(AppLog::folder()).filePath(QStringLiteral("installer.log")))), true);
            return;
        }
        if (!QFile::exists(program)) {
            setState(Ready, tr("The installer finished, but %1 isn't there.").arg(native(program)), true);
            return;
        }
        startNewCopy(program);
    });
#endif
}

// Starts the new version with --update-pipe and waits for it to report.
void Updater::startNewCopy(const QString &program)
{
    setState(Installing);
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &Updater::newCopyConnected);
    const QString name = QStringLiteral("salvor-update-%1").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0'));
    if (!m_server->listen(name)) {
        handOverFailed(tr("Salvor couldn't wait for it: %1").arg(m_server->errorString()));
        return;
    }
    QProcess process;
    process.setProgram(program);
    process.setArguments({QStringLiteral("--update-pipe"), m_server->fullServerName()});
#if defined(Q_OS_UNIX)
    process.setProcessEnvironment(AppSettings::freshEnvironment());
#endif
    if (!process.startDetached(&m_newPid)) {
        m_newPid = 0;
        handOverFailed(tr("it couldn't be started: %1").arg(process.errorString()));
        return;
    }
    AppLog::write(QStringLiteral("update: started Salvor %1 (process %2)").arg(newVersion()).arg(m_newPid));
    m_handOverTimer->start(m_setup.handOverSeconds * 1000);
    m_watchTimer->start(1000);
}

void Updater::newCopyConnected()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        if (m_newCopy || m_state != Installing) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        m_newCopy = socket;
        const auto readLines = [this, socket] {
            while (m_state == Installing && socket->canReadLine())
                newCopySaid(socket->readLine().trimmed());
        };
        connect(socket, &QLocalSocket::readyRead, this, readLines);
        connect(socket, &QLocalSocket::disconnected, this, [this, readLines] {
            readLines();
            handOverFailed(tr("it closed before its window opened"));
        });
    }
}

void Updater::newCopySaid(const QByteArray &line)
{
    if (line.startsWith("hello "))
        AppLog::write(QStringLiteral("update: Salvor %1 is starting").arg(QString::fromUtf8(line.mid(6))));
    else if (line == "healthy")
        handOverDone();
    else if (line.startsWith("unhealthy "))
        handOverFailed(tr("it reported a problem: %1").arg(QString::fromUtf8(line.mid(10))));
}

void Updater::handOverDone()
{
    if (m_state != Installing)
        return;
    m_handOverTimer->stop();
    m_watchTimer->stop();
    if (!m_previous.isEmpty())
        QFile::remove(m_previous);
    setFailed(*m_settings, newVersion(), false);
    AppLog::write(QStringLiteral("update: Salvor %1 started properly; %2 closes").arg(newVersion(), installedVersion()));
    if (m_newCopy)
        m_newCopy->disconnect(this);
    m_server->close();
    m_state = Idle;
    emit handedOver();
}

void Updater::handOverFailed(const QString &why)
{
    if (m_state != Installing)
        return;
    m_handOverTimer->stop();
    m_watchTimer->stop();
    if (m_newPid > 0)
        stopProcess(m_newPid);
    m_newPid = 0;
    if (m_newCopy)
        m_newCopy->disconnect(this);
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
    // The launcher skips this version from now on, even if its folder stays (an
    // installed copy can't remove it without administrator permission).
    setFailed(*m_settings, newVersion(), true);
    if (!m_newFolder.isEmpty()) {
        QDir(m_newFolder).removeRecursively();
        m_newFolder.clear();
    }
#if defined(Q_OS_UNIX)
    QString moveWhy;
    if (m_setup.kind == QStringLiteral("appimage") && !moveOver(m_previous, m_setup.appImage, &moveWhy)) {
        setState(Available, tr("Salvor %1 didn't start properly (%2), and the old version couldn't be put back (%3). "
                               "It is kept as %4: rename it to %5.")
                                .arg(newVersion(), why, moveWhy, m_previous, QFileInfo(m_setup.appImage).fileName()), true);
        return;
    }
#endif
    setState(Available, tr("Salvor %1 didn't start properly (%2), so this copy stays on %3. The log has the details.")
                            .arg(newVersion(), why, installedVersion()), true);
}

// Leftovers: downloads of versions not newer than this one, the launcher an update
// replaced, and portable version folders older than the one before this.
void Updater::tidyUp()
{
    if (m_state == Downloading || m_state == Ready || m_state == Installing)
        return;
    const QDir downloads(downloadFolder());
    if (m_setup.kind == QStringLiteral("appimage")) {
        static const QRegularExpression ours(QStringLiteral(R"(^\.Salvor-.*\.AppImage(\.part)?$)"));
        const QStringList hidden = downloads.entryList(QDir::Files | QDir::Hidden);
        for (const QString &name : hidden) {
            if (ours.match(name).hasMatch() && downloads.filePath(name) != m_setup.appImage)
                QFile::remove(downloads.filePath(name));
        }
        return;
    }
    if (m_setup.kind != QStringLiteral("portable") && m_setup.kind != QStringLiteral("setup"))
        return;
    // Salvor's own folder: everything in it is a download or an unpacked one.
    const QStringList entries = downloads.entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : entries) {
        const QFileInfo info(downloads.filePath(name));
        if (info.isDir())
            QDir(info.filePath()).removeRecursively();
        else
            QFile::remove(info.filePath());
    }
    if (m_setup.kind != QStringLiteral("portable"))
        return;
    const QDir root(m_setup.root);
    QFile::remove(root.filePath(QStringLiteral("salvor.exe.old")));
    // Kept: this version and the newest older one, in case this one has to be left.
    const QStringList failed = failedVersions(*m_settings);
    std::optional<Version> previous;
    QList<std::pair<Version, QString>> older;
    const QStringList folders = root.entryList({QStringLiteral("app-*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : folders) {
        const auto version = Version::parse(name.mid(4));
        if (!version || *version == m_setup.installed)
            continue;
        if (*version > m_setup.installed || failed.contains(name.mid(4))) {
            // A newer folder is one that didn't start properly, or is still arriving.
            if (failed.contains(name.mid(4)))
                QDir(root.filePath(name)).removeRecursively();
            continue;
        }
        older.append({*version, name});
        if (!previous || *version > *previous)
            previous = *version;
    }
    for (const auto &[version, name] : older) {
        if (version != *previous) {
            AppLog::write(QStringLiteral("update: removing %1").arg(native(root.filePath(name))));
            QDir(root.filePath(name)).removeRecursively();
        }
    }
}

// ---- Install a specific version, Install from a file -----------------------------------

QString Updater::releaseFileName(const QString &kind, const QString &version)
{
    if (kind == QStringLiteral("appimage"))
        return QStringLiteral("Salvor-%1-x86_64.AppImage").arg(version);
    if (kind == QStringLiteral("portable"))
        return QStringLiteral("Salvor-%1-windows-x64-portable.zip").arg(version);
    if (kind == QStringLiteral("setup"))
        return QStringLiteral("Salvor-%1-windows-x64-setup.exe").arg(version);
    return QString();
}

bool Updater::canChooseVersion() const
{
    return m_state != Disabled && !assetKind().isEmpty();
}

bool Updater::canGoBack() const
{
    return canChooseVersion() && m_setup.kind == QStringLiteral("appimage");
}

Updater::State Updater::restState() const
{
    if (m_feed)
        return alreadyDownloaded() ? Ready : Available;
    return lastChecked().isValid() ? UpToDate : Idle;
}

// Signed by one of the keys, with the comment the release workflow gives each file
// ("salvor <version> <file>", tools/make_update_feed.py), for this kind of copy. The
// size and SHA-256 are of the same bytes the signature was checked over.
std::optional<Updater::SignedFile> Updater::signedRelease(const QString &path, const QByteArray &minisig,
                                                          QString *why) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *why = tr("Salvor can't read it");
        return std::nullopt;
    }
    const qint64 size = file.size();
    if (size <= 0 || size > kMaxUpdateSize) {
        *why = tr("it's too big to be one of Salvor's releases");
        return std::nullopt;
    }
    uchar *mapped = file.map(0, size);
    const QByteArray bytes = mapped ? QByteArray::fromRawData(reinterpret_cast<const char *>(mapped), size) : file.readAll();
    const MinisignResult signature = verifyMinisign(bytes, minisig, m_setup.keys);
    const QByteArray sha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    if (mapped)
        file.unmap(mapped);
    if (!signature.ok) {
        *why = tr("its signature was refused (%1)").arg(signature.error);
        return std::nullopt;
    }
    static const QRegularExpression comment(QStringLiteral(R"(^salvor (\S+) ([A-Za-z0-9][A-Za-z0-9._+-]*)$)"));
    const QRegularExpressionMatch match = comment.match(signature.trustedComment);
    const auto version = match.hasMatch() ? Version::parse(match.captured(1)) : std::nullopt;
    if (!version) {
        *why = tr("its signature isn't for one of Salvor's release files");
        return std::nullopt;
    }
    if (match.captured(2) != releaseFileName(m_setup.kind, version->toString())) {
        *why = tr("it's %1, which isn't for this kind of copy (this one needs %2)")
                   .arg(match.captured(2), releaseFileName(m_setup.kind, version->toString()));
        return std::nullopt;
    }
    return SignedFile{*version, match.captured(2), size, sha256};
}

// A one-file feed for a version chosen by hand, so the usual install, with its check
// just before and its way back, takes it from there.
UpdateFeed Updater::chosenFeed(const Version &version, const UpdateAsset &asset) const
{
    UpdateFeed feed;
    feed.channel = channel();
    feed.version = version;
    feed.date = QDateTime::currentDateTimeUtc();
    if (releasesPage().scheme() == QStringLiteral("https"))
        feed.notes = QUrl(releasesPage().toString() + QStringLiteral("tag/v") + version.toString());
    feed.assets.insert(assetKind(), asset);
    return feed;
}

QString Updater::refusedVersion(const Version &version) const
{
    if (version == m_setup.installed)
        return tr("Salvor %1 is the version already running.").arg(version.toString());
    if (version < m_setup.installed && !canGoBack())
        return tr("This copy can't go back to an older version by itself: Windows starts the newest version there is. "
                  "To go back to %1, uninstall Salvor (or delete the portable folder) and install %1 from its release page.")
            .arg(version.toString());
    if (const QString refused = refusedBecauseOfSource(downloadFolder()); !refused.isEmpty())
        return refused;
    return {};
}

void Updater::listVersions()
{
    if (!canChooseVersion() || m_listing)
        return;
    if (m_setup.listUrl.isEmpty()) {
        m_versionsProblem = tr("This copy doesn't know where Salvor's releases are listed.");
        emit versionsChanged();
        return;
    }
    QNetworkRequest request{QUrl(m_setup.listUrl)};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Salvor/%1").arg(installedVersion()));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setTransferTimeout(kTransferTimeoutMs);
    QNetworkReply *reply = m_network->get(request);
    m_listReply = reply;
    m_listing = true;
    m_versionsProblem.clear();
    emit versionsChanged();
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply != m_listReply)
            return;
        m_listReply = nullptr;
        m_listing = false;
        if (reply->error() != QNetworkReply::NoError) {
            m_versionsProblem = tr("Couldn't get the list of releases: %1").arg(reply->errorString());
            emit versionsChanged();
            return;
        }
        // GitHub's releases, newest first. Only a guide to what's there: whatever is
        // chosen is checked against its own signature.
        const QJsonArray releases = QJsonDocument::fromJson(reply->readAll()).array();
        const bool stableOnly = channel() == QStringLiteral("stable");
        const QStringList failed = failedVersions(*m_settings);
        QList<std::pair<Version, QVariantMap>> found;
        for (const QJsonValue &value : releases) {
            const QJsonObject release = value.toObject();
            const QString tag = release.value(QStringLiteral("tag_name")).toString();
            const auto version = tag.startsWith(QLatin1Char('v')) ? Version::parse(tag) : std::nullopt;
            if (!version || release.value(QStringLiteral("draft")).toBool() || (stableOnly && version->isPrerelease()))
                continue;
            const QString name = releaseFileName(m_setup.kind, version->toString());
            qint64 size = 0;
            bool signedToo = false;
            for (const QJsonValue &file : release.value(QStringLiteral("assets")).toArray()) {
                const QString fileName = file.toObject().value(QStringLiteral("name")).toString();
                if (fileName == name)
                    size = file.toObject().value(QStringLiteral("size")).toInteger();
                signedToo = signedToo || fileName == name + QStringLiteral(".minisig");
            }
            if (size <= 0 || size > kMaxUpdateSize || !signedToo)
                continue;
            const QUrl notes(release.value(QStringLiteral("html_url")).toString());
            found.append({*version, QVariantMap{
                {QStringLiteral("version"), version->toString()},
                {QStringLiteral("date"), QDateTime::fromString(release.value(QStringLiteral("published_at")).toString(), Qt::ISODate)},
                {QStringLiteral("prerelease"), version->isPrerelease()},
                {QStringLiteral("installed"), *version == m_setup.installed},
                {QStringLiteral("older"), *version < m_setup.installed},
                {QStringLiteral("failed"), failed.contains(version->toString())},
                {QStringLiteral("notes"), notes.scheme() == QStringLiteral("https") ? notes : QUrl()},
                {QStringLiteral("size"), size},
            }});
        }
        std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return b.first < a.first; });
        m_versions.clear();
        for (const auto &[version, entry] : found)
            m_versions.append(entry);
        if (m_versions.isEmpty())
            m_versionsProblem = tr("No releases for this kind of copy were found on this channel.");
        AppLog::write(QStringLiteral("update: %1 releases listed").arg(m_versions.size()));
        emit versionsChanged();
    });
}

void Updater::installVersion(const QString &text)
{
    if (!canChooseVersion() || m_state == Checking || m_state == Downloading || m_state == Installing)
        return;
    if (refusedWhilePretending())
        return;
    const auto version = Version::parse(text);
    qint64 listed = 0;
    for (const QVariant &entry : std::as_const(m_versions)) {
        if (entry.toMap().value(QStringLiteral("version")).toString() == text)
            listed = entry.toMap().value(QStringLiteral("size")).toLongLong();
    }
    if (!version || listed <= 0)
        return;
    if (const QString refused = refusedVersion(*version); !refused.isEmpty()) {
        setState(restState(), refused, true);
        return;
    }
    const QString name = releaseFileName(m_setup.kind, version->toString());
    const QString place = m_setup.releasesUrl + QStringLiteral("v%1/%2").arg(version->toString(), name);
    UpdateAsset asset;
    asset.name = name;
    asset.url = QUrl(place);
    auto download = std::make_shared<Download>();
    download->asset = asset;
    download->asset.size = listed;
    download->chosen = chosenFeed(*version, asset);
    download->target = pathFor(name);
    // The .minisig first: it's small, and without it the file can't be trusted.
    QNetworkRequest request{QUrl(place + QStringLiteral(".minisig"))};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Salvor/%1").arg(installedVersion()));
    request.setTransferTimeout(kTransferTimeoutMs);
    QNetworkReply *reply = m_network->get(request);
    m_reply = reply;
    m_download = download;
    m_progress = 0;
    emit progressChanged();
    AppLog::write(QStringLiteral("update: downloading %1 by choice").arg(place));
    connect(reply, &QNetworkReply::finished, this, [this, reply, download] {
        reply->deleteLater();
        if (download != m_download)
            return;
        m_download.reset();
        m_reply = nullptr;
        if (download->stop == Download::Stop::Cancelled) {
            setState(restState());
            return;
        }
        const QByteArray signature = reply->read(16 * 1024);
        if (reply->error() != QNetworkReply::NoError || signature.isEmpty()) {
            setState(restState(), tr("The download didn't work: its signature couldn't be fetched (%1).").arg(reply->errorString()), true);
            return;
        }
        download->minisig = signature;
        startDownload(download);
    });
    setState(Downloading);
}

QVariantMap Updater::checkFile(const QString &path) const
{
    QVariantMap out{{QStringLiteral("ok"), false}};
    QFile signatureFile(path + QStringLiteral(".minisig"));
    if (!signatureFile.open(QIODevice::ReadOnly)) {
        out.insert(QStringLiteral("problem"), tr("There's no %1 beside it. Download that too, from the same release, and keep it in the same folder.")
                                                  .arg(QFileInfo(path).fileName() + QStringLiteral(".minisig")));
        return out;
    }
    QString why;
    const auto checked = canChooseVersion() ? signedRelease(path, signatureFile.read(16 * 1024), &why) : std::nullopt;
    if (!checked) {
        out.insert(QStringLiteral("problem"), canChooseVersion() ? tr("It can't be used: %1.").arg(why)
                                                                 : tr("This copy of Salvor can't install updates itself."));
        return out;
    }
    out.insert(QStringLiteral("ok"), true);
    out.insert(QStringLiteral("version"), checked->version.toString());
    out.insert(QStringLiteral("older"), checked->version < m_setup.installed);
    out.insert(QStringLiteral("same"), checked->version == m_setup.installed);
    const QString refused = refusedVersion(checked->version);
    if (!refused.isEmpty()) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("problem"), refused);
    }
    return out;
}

void Updater::useFile(const QString &path)
{
    if (!canChooseVersion() || m_state == Checking || m_state == Downloading || m_state == Installing)
        return;
    if (refusedWhilePretending())
        return;
    QFile signatureFile(path + QStringLiteral(".minisig"));
    QString why = tr("there's no .minisig beside it");
    const auto checked = signatureFile.open(QIODevice::ReadOnly) ? signedRelease(path, signatureFile.read(16 * 1024), &why)
                                                                 : std::nullopt;
    if (!checked) {
        setState(restState(), tr("%1 can't be used: %2.").arg(QFileInfo(path).fileName(), why), true);
        return;
    }
    if (const QString refused = refusedVersion(checked->version); !refused.isEmpty()) {
        setState(restState(), refused, true);
        return;
    }
    UpdateAsset asset;
    asset.name = checked->name;
    asset.url = QUrl::fromLocalFile(path);
    asset.size = checked->size;
    asset.sha256 = checked->sha256;
    const std::optional<UpdateFeed> before = m_feed;
    m_feed = chosenFeed(checked->version, asset);
    // Copied to where downloads go, then checked again against what was signed.
    const QString target = downloadedPath();
    const QString part = target + QStringLiteral(".part");
    QFile::remove(part);
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (!QFile::copy(path, part) || (QFile::remove(target), !QFile::rename(part, target)) || !alreadyDownloaded()) {
        QFile::remove(part);
        QFile::remove(target);
        m_feed = before;
        setState(restState(), tr("Salvor couldn't copy %1 to %2, or it changed while it was copied.")
                                  .arg(QFileInfo(path).fileName(), native(downloadFolder())), true);
        return;
    }
    AppLog::write(QStringLiteral("update: %1 from %2, checked against its signature").arg(newVersion(), path));
    setState(Ready, QString(), true);
}

// Screenshot aid: SALVOR_DEV_UPDATE=available, downloading, ready, installing,
// rolledback, failed or disabled shows that state for a made-up version 9.9.0;
// versions (an AppImage) or versions-windows (a portable copy) shows a made-up list of
// releases in Settings → Updates → Another version, and versions+downloading or
// versions+ready as if one had been chosen (with SALVOR_DEV_UPDATE_CHOSEN in the window).
void Updater::pretend(const QString &state)
{
    // Its own settings, so the real ones aren't touched.
    m_settings = std::make_unique<QSettings>(QDir::temp().filePath(QStringLiteral("salvor-pretend-update.ini")),
                                             QSettings::IniFormat);
    m_settings->clear();
    m_pretend = true;
    // A made-up AppImage in the temporary folder, never a real copy.
    if (m_setup.kind == QStringLiteral("other") || m_setup.kind == QStringLiteral("appimage")) {
        m_setup.kind = QStringLiteral("appimage");
        m_setup.appImage = QDir::temp().filePath(QStringLiteral("salvor-pretend/Salvor.AppImage"));
    }
    m_setup.listUrl.clear();
    UpdateFeed feed;
    feed.channel = channel();
    feed.version = Version::parse(QStringLiteral("9.9.0")).value_or(Version());
    feed.notes = QUrl(QStringLiteral("https://github.com/JustinMarxGit/salvor/releases"));
    feed.assets.insert(assetKind(), UpdateAsset{QStringLiteral("Salvor.AppImage"), QUrl(), 1, QByteArray(32, 0)});
    m_feed = feed;
    m_progress = 0.42;
    m_setup.feedUrl.clear();
    if (state == QStringLiteral("downloading"))
        setState(Downloading);
    else if (state == QStringLiteral("ready"))
        setState(Ready);
    else if (state == QStringLiteral("installing"))
        setState(Installing);
    else if (state == QStringLiteral("rolledback") && (setFailed(*m_settings, newVersion(), true), true))
        setState(Available, tr("Salvor %1 didn't start properly (%2), so this copy stays on %3. The log has the details.")
                                .arg(newVersion(), tr("its window didn't open within 90 seconds"), installedVersion()), true);
    else if (state == QStringLiteral("failed"))
        setState(Failed, tr("Couldn't reach the update server: %1").arg(QStringLiteral("Host github.com not found")));
    else if (state == QStringLiteral("disabled"))
        setState(Disabled, tr("This copy of Salvor was built without the keys that check updates, so it can't look for them."));
    else if (state.startsWith(QStringLiteral("versions"))) {
        // Settings → Updates → Another version, with a made-up list around this version;
        // versions+downloading or versions+ready as if 0.1.0-test.7 had been chosen.
        const QString list = state.section(QLatin1Char('+'), 0, 0);
        const QString then = state.section(QLatin1Char('+'), 1, 1);
        if (list == QStringLiteral("versions-windows"))
            m_setup.kind = QStringLiteral("portable");
        if (then.isEmpty())
            m_feed.reset();
        else
            m_feed->version = Version::parse(QStringLiteral("0.1.0-test.7")).value_or(Version());
        const QStringList made = {QStringLiteral("0.1.0-test.8"), QStringLiteral("0.1.0-test.7"), installedVersion(),
                                  QStringLiteral("0.1.0-test.5"), QStringLiteral("0.1.0-test.4")};
        QDateTime date(QDate(2026, 12, 28), QTime(10, 0));
        m_versions.clear();
        for (const QString &text : made) {
            const Version version = Version::parse(text).value_or(Version());
            m_versions.append(QVariantMap{
                {QStringLiteral("version"), text},
                {QStringLiteral("date"), date},
                {QStringLiteral("prerelease"), version.isPrerelease()},
                {QStringLiteral("installed"), version == m_setup.installed},
                {QStringLiteral("older"), version < m_setup.installed},
                {QStringLiteral("failed"), text == made.first()},
                {QStringLiteral("notes"), QUrl(QStringLiteral("https://github.com/JustinMarxGit/salvor/releases"))},
                {QStringLiteral("size"), 90000000},
            });
            date = date.addDays(-4);
        }
        setState(then == QStringLiteral("downloading") ? Downloading : then == QStringLiteral("ready") ? Ready : UpToDate);
        emit versionsChanged();
    } else
        setState(Available);
}
