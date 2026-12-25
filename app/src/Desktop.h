// SPDX-License-Identifier: GPL-3.0-or-later
// Small things QML can't do on its own: the clipboard, file URLs, opening the log.
#pragma once

#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class Desktop : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString buildId READ buildId CONSTANT)
    Q_PROPERTY(QString platform READ platform CONSTANT)
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
    // A drive or image named on the command line (salvor card.img), opened at start.
    Q_PROPERTY(QString startupPath READ startupPath CONSTANT)

public:
    explicit Desktop(QObject *parent = nullptr);

    QString version() const;
    QString buildId() const;
    QString platform() const;
    QString qtVersion() const;
    QString startupPath() const;
    // Set by main() from the command line, before QML creates the singleton.
    static void setStartupPath(const QString &path);

    Q_INVOKABLE void copyText(const QString &text) const;
    Q_INVOKABLE QString localPath(const QUrl &url) const;
    Q_INVOKABLE QString fileName(const QString &path) const;
    Q_INVOKABLE void openLog() const;
    Q_INVOKABLE void openLogFolder() const;
    Q_INVOKABLE void openFolder(const QString &folder) const;
    // Gives the application the main window's colours (its palette), so windows Salvor
    // doesn't draw itself, such as Qt's own folder picker where the desktop has none,
    // match it rather than mixing the desktop's colours with Salvor's.
    Q_INVOKABLE void shareColours(QObject *palette) const;
    Q_INVOKABLE QString homeFolder() const;
    // Where downloads usually land (the home folder if there's none).
    Q_INVOKABLE QString downloadsFolder() const;
    // A folder inside another, with the platform's separators.
    Q_INVOKABLE QString joinPath(const QString &folder, const QString &name) const;
    // The folder a file or folder is in.
    Q_INVOKABLE QString parentFolder(const QString &path) const;
    // Makes a folder and any folders above it that are missing; false if it can't.
    Q_INVOKABLE bool makeFolder(const QString &path) const;
    Q_INVOKABLE QUrl fileUrl(const QString &path) const;
    // Whether recovered files can go into a folder: exists, sameDrive (on the drive
    // being recovered from: safety rule 3), free and total bytes, volume (its name), fs
    // (its filesystem type), and problem, a sentence when the folder won't do.
    Q_INVOKABLE QVariantMap folderInfo(const QString &folder, const QString &source) const;
    static QVariantMap inspectFolder(const QString &folder, const QString &source);
    // Opens a file in the app the system uses for its type.
    Q_INVOKABLE void openFile(const QString &path) const;
    Q_INVOKABLE bool fileExists(const QString &path) const;
    // A file's size in bytes, or -1 when there's no such file.
    Q_INVOKABLE double fileSize(const QString &path) const;
    // A small text file's contents (photorec.cfg, photorec.sig), or "" when it can't be
    // read or is larger than 1 MiB.
    Q_INVOKABLE QString readText(const QString &path) const;
    // Writes text to path, whole or not at all.
    Q_INVOKABLE bool writeText(const QString &path, const QString &text) const;
    // Development aid for screenshots: SALVOR_DEV_<NAME> from the environment.
    Q_INVOKABLE QString devOption(const QString &name) const;
    // "Restart Salvor": once the window has closed (the usual question still comes first
    // if something is running), main() starts Salvor again from its file, which is the
    // new version when it was updated while open. False takes the wish back.
    Q_INVOKABLE void restartWhenClosed(bool restart) const;
    static bool restartWanted();
    // Starts a new copy, with the drive or image it opened at start: the Windows
    // launcher if there is one (it picks the newest version), the AppImage file, or
    // this program's file. False if it couldn't be started.
    static bool startAgain();
};
