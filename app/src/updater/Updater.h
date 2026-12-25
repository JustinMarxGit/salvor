// SPDX-License-Identifier: GPL-3.0-or-later
// Salvor's own updater (docs/updates.md). Reads the signed feed for the chosen channel
// once a day, offers a newer version, downloads and checks it, and installs it when
// the user says so. The new version has to show that it starts properly before the
// old one is deleted; if it doesn't, the old one is put back.
#pragma once

#include "UpdateFeed.h"

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <memory>

class QLocalServer;
class QLocalSocket;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// What the updater trusts and where it looks. The app's own comes from the build
// (packaging/update-keys.txt and the SALVOR_UPDATE_* settings); tests make their own.
struct UpdaterSetup
{
    QList<MinisignKey> keys;
    QString feedUrl;        // {channel} becomes stable or test
    QString releasesUrl;    // every download is <releasesUrl>v<version>/<file>
    // The list of releases (GitHub's releases API, or a file in tests), for Install a
    // specific version. It isn't signed: each file is checked against its .minisig.
    QString listUrl;
    Version installed;
    // How this copy was installed: appimage, portable, setup, package or other;
    // off when the build has no updater.
    QString kind;
    QString appImage;       // kind appimage: the file to replace
    QString root;           // kinds portable and setup: the launcher's folder
    QString settingsFile;   // empty: the app's own settings
    int handOverSeconds = 90;

    static UpdaterSetup fromBuild();
};

class Updater : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(State state READ state NOTIFY changed)
    // "stable" or "test"
    Q_PROPERTY(QString channel READ channel WRITE setChannel NOTIFY changed)
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY changed)
    Q_PROPERTY(QString installedVersion READ installedVersion CONSTANT)
    Q_PROPERTY(QString newVersion READ shownVersion NOTIFY changed)
    // The release's page: what's new, and the downloads for every system.
    Q_PROPERTY(QUrl notes READ shownNotes NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(QDateTime lastChecked READ lastChecked NOTIFY changed)
    // How this copy was installed: appimage, portable, setup, package, other or off.
    Q_PROPERTY(QString kind READ kind CONSTANT)
    // The AppImage file or the folder this copy runs from.
    Q_PROPERTY(QString location READ location CONSTANT)
    // newVersion can be downloaded and installed here, not just pointed to.
    Q_PROPERTY(bool canDownload READ canDownload NOTIFY changed)
    // newVersion was tried here and didn't start, so this copy was put back.
    Q_PROPERTY(bool rolledBack READ rolledBack NOTIFY changed)
    // The banner under the title bar should show.
    Q_PROPERTY(bool attention READ attention NOTIFY changed)
    // problem comes from something the user started (a download, an install), so the
    // banner shows it until dismissed.
    Q_PROPERTY(bool alert READ alert NOTIFY changed)
    // Where every release is listed, for copies that can't update themselves.
    Q_PROPERTY(QUrl releasesPage READ releasesPage CONSTANT)
    // Drives being recovered from: nothing is downloaded or installed onto them.
    Q_PROPERTY(QStringList sourcesInUse READ sourcesInUse WRITE setSourcesInUse NOTIFY sourcesInUseChanged)
    // A scan is running: installing restarts Salvor, which would end it, so install waits.
    Q_PROPERTY(bool jobRunning READ jobRunning WRITE setJobRunning NOTIFY sourcesInUseChanged)
    // Install a specific version, and Install from a file: this kind of copy can.
    Q_PROPERTY(bool canChooseVersion READ canChooseVersion CONSTANT)
    // An older version can be installed over this one (the AppImage). On Windows the
    // launcher runs the newest version there is, so going back means reinstalling.
    Q_PROPERTY(bool canGoBack READ canGoBack CONSTANT)
    // The releases there are for this channel and kind of copy, newest first:
    // [{version, date, prerelease, installed, older, failed, notes}], after listVersions().
    Q_PROPERTY(QVariantList versions READ versions NOTIFY versionsChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY versionsChanged)
    Q_PROPERTY(QString versionsProblem READ versionsProblem NOTIFY versionsChanged)

public:
    enum State {
        Idle,         // not checked yet
        Checking,
        UpToDate,
        Available,    // newVersion is out; problem may say why the last try didn't work
        Downloading,
        Ready,        // downloaded and checked; install() restarts into it
        Installing,   // the new version is starting; this copy waits to hear it's healthy
        Failed,       // the check didn't work; problem says why
        Disabled      // this build doesn't update; problem says why
    };
    Q_ENUM(State)

    explicit Updater(QObject *parent = nullptr);
    explicit Updater(const UpdaterSetup &setup, QObject *parent = nullptr);
    ~Updater() override;

    State state() const { return m_state; }
    QString channel() const;
    void setChannel(const QString &channel);
    bool autoCheck() const;
    void setAutoCheck(bool on);
    QString installedVersion() const { return m_setup.installed.toString(); }
    QString newVersion() const { return m_feed ? m_feed->version.toString() : QString(); }
    QUrl notes() const { return m_feed ? m_feed->notes : QUrl(); }
    // What the window names: the version being downloaded by choice while it downloads
    // (the feed's own newest version otherwise).
    QString shownVersion() const;
    QUrl shownNotes() const;
    double progress() const { return m_progress; }
    QString problem() const { return m_problem; }
    QDateTime lastChecked() const;
    QString kind() const { return m_setup.kind; }
    QString location() const;
    bool canDownload() const;
    bool rolledBack() const;
    bool attention() const;
    bool alert() const { return m_alert; }
    QUrl releasesPage() const;
    QStringList sourcesInUse() const { return m_sourcesInUse; }
    void setSourcesInUse(const QStringList &sources);
    bool jobRunning() const { return m_jobRunning; }
    void setJobRunning(bool running);
    bool canChooseVersion() const;
    bool canGoBack() const;
    QVariantList versions() const { return m_versions; }
    bool listing() const { return m_listing; }
    QString versionsProblem() const { return m_versionsProblem; }
    // The file a release of this kind of copy has for version.
    static QString releaseFileName(const QString &kind, const QString &version);

    Q_INVOKABLE void check();
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void install();
    // "Later": no banner for this version again; a newer one brings it back.
    Q_INVOKABLE void dismiss();
    // Install a specific version: lists the releases, then downloads one and its
    // .minisig, and checks one against the other; Ready when it holds.
    Q_INVOKABLE void listVersions();
    Q_INVOKABLE void installVersion(const QString &version);
    // Install from a file: what a downloaded release file is, checked against the
    // .minisig beside it ({ok, version, older, same, problem}); then useFile() copies
    // it to where downloads go, Ready.
    Q_INVOKABLE QVariantMap checkFile(const QString &path) const;
    Q_INVOKABLE void useFile(const QString &path);

signals:
    void changed();
    void progressChanged();
    void sourcesInUseChanged();
    void versionsChanged();
    // The new version is running and healthy: this copy should close now.
    void handedOver();

private:
    struct Download;

    struct SignedFile
    {
        Version version;
        QString name;
        qint64 size = 0;
        QByteArray sha256;
    };

    void setState(State state, const QString &problem = QString(), bool alert = false);
    // Where it was before a chosen version or file didn't work out.
    State restState() const;
    void startDownload(const std::shared_ptr<Download> &download);
    std::optional<SignedFile> signedRelease(const QString &path, const QByteArray &minisig, QString *why) const;
    UpdateFeed chosenFeed(const Version &version, const UpdateAsset &asset) const;
    QString refusedVersion(const Version &version) const;
    QString pathFor(const QString &name) const;
    void maybeCheck();
    void feedArrived(QNetworkReply *reply);
    void downloadFinished(QNetworkReply *reply, const std::shared_ptr<Download> &download);
    QString assetKind() const;
    QString downloadFolder() const;
    QString downloadedPath() const;
    bool alreadyDownloaded() const;
    QString refusedBecauseOfSource(const QString &folder) const;
    void installAppImage();
    void installPortable();
    void installSetup();
    void startNewCopy(const QString &program);
    void tidyUp();
    void newCopyConnected();
    void newCopySaid(const QByteArray &line);
    void handOverFailed(const QString &why);
    void handOverDone();
    void pretend(const QString &state);
    // Showing made-up states for screenshots: nothing is fetched, downloaded or installed.
    bool m_pretend = false;
    bool refusedWhilePretending();

    UpdaterSetup m_setup;
    std::unique_ptr<QSettings> m_settings;
    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    std::shared_ptr<Download> m_download;
    State m_state = Idle;
    QString m_problem;
    bool m_alert = false;
    std::optional<UpdateFeed> m_feed;
    double m_progress = 0;
    QStringList m_sourcesInUse;
    bool m_jobRunning = false;
    QVariantList m_versions;
    bool m_listing = false;
    QString m_versionsProblem;
    QPointer<QNetworkReply> m_listReply;

    // While a new AppImage starts.
    QLocalServer *m_server = nullptr;
    QPointer<QLocalSocket> m_newCopy;
    QTimer *m_handOverTimer = nullptr;
    QTimer *m_watchTimer = nullptr;
    qint64 m_newPid = 0;
    QString m_previous;   // appimage: the old file, kept until the new one is healthy
    QString m_newFolder;  // portable: the new app-<version> folder, removed if it isn't
};
