// SPDX-License-Identifier: GPL-3.0-or-later
// Settings → defaults only; values for one drive live on that drive's tabs.
#pragma once

#include <QObject>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStringList>
#include <QtQml/qqmlregistration.h>
#include <memory>

class AppSettings : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // "system", "light" or "dark"
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY changed)
    // The window's language as a code ("de", "pt_BR"), or "" for the system's
    // (Languages, which puts it into use).
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY changed)
    // "guided" (What happened?) or "drives"
    Q_PROPERTY(QString startScreen READ startScreen WRITE setStartScreen NOTIFY changed)
    Q_PROPERTY(bool expertMode READ expertMode WRITE setExpertMode NOTIFY changed)
    Q_PROPERTY(bool debugLog READ debugLog WRITE setDebugLog NOTIFY changed)
    // Settings → Safety: nothing is written to any drive while it's on (the engine
    // refuses commit and undo, EngineClient::readOnly).
    Q_PROPERTY(bool readOnly READ readOnly WRITE setReadOnly NOTIFY changed)
    // Settings → Partition search: what each drive's search starts with (TestDisk's
    // Align, on, and Dump, off); a drive's own choice is in Partitions → Search options.
    Q_PROPERTY(bool partitionAlign READ partitionAlign WRITE setPartitionAlign NOTIFY changed)
    Q_PROPERTY(bool partitionDump READ partitionDump WRITE setPartitionDump NOTIFY changed)
    Q_PROPERTY(QStringList recentImages READ recentImages NOTIFY changed)
    // The folder the last deep scan saved into, offered for the next.
    Q_PROPERTY(QString recoveryFolder READ recoveryFolder WRITE setRecoveryFolder NOTIFY changed)
    // Where found files were last saved (Save found files), offered the next time.
    Q_PROPERTY(QString saveFolder READ saveFolder WRITE setSaveFolder NOTIFY changed)
    // Save found files to saveFolder without asking each time.
    Q_PROPERTY(bool saveAlways READ saveAlways WRITE setSaveAlways NOTIFY changed)
    // The file types a deep scan starts with, as photorec.cfg lines ("jpg,enable");
    // empty for PhotoRec's usual ones.
    Q_PROPERTY(QString scanFormats READ scanFormats WRITE setScanFormats NOTIFY changed)
    // What a deep scan's Checks start as: PhotoRec's Paranoid (0 no, 1 yes, the default,
    // 2 with brute force), keep partly recovered files (keep_corrupted) and low memory.
    Q_PROPERTY(int scanParanoid READ scanParanoid WRITE setScanParanoid NOTIFY changed)
    Q_PROPERTY(bool scanKeepCorrupted READ scanKeepCorrupted WRITE setScanKeepCorrupted NOTIFY changed)
    Q_PROPERTY(bool scanLowMemory READ scanLowMemory WRITE setScanLowMemory NOTIFY changed)
    // PhotoRec's own custom signatures, photorec.sig's text, given to every deep scan.
    Q_PROPERTY(QString signatures READ signatures WRITE setSignatures NOTIFY changed)
    // Create image: the part-made images to carry on, as JSON ([{drive, scope, file,
    // total}], app/qml/pages/image.mjs).
    Q_PROPERTY(QString imagesBegun READ imagesBegun WRITE setImagesBegun NOTIFY changed)
    // PhotoRec's own log beside what a scan saves: "append" (TestDisk's Append),
    // "create" or "none" (No Log); and its file name (TestDisk's /logname).
    Q_PROPERTY(QString toolLog READ toolLog WRITE setToolLog NOTIFY changed)
    Q_PROPERTY(QString toolLogName READ toolLogName WRITE setToolLogName NOTIFY changed)
    Q_PROPERTY(bool portable READ portable CONSTANT)
    Q_PROPERTY(QString logFile READ logFile CONSTANT)

public:
    // Keys are "Group/name". Not "general": QSettings writes that group as [%General] in
    // an INI file and reads it back as "General", so it would be lost on restart.
    explicit AppSettings(QObject *parent = nullptr);
    // Tests give their own store.
    explicit AppSettings(std::unique_ptr<QSettings> settings, QObject *parent = nullptr);

    // A salvor.ini beside the program makes this a portable copy: settings and logs
    // stay beside it, so a USB stick carries everything.
    static bool portableMode();
    // The folder the user sees: for a Windows copy with the launcher, the one holding
    // salvor.exe and the app-<version> folders; otherwise the program's own folder.
    static QString installRoot();
    // This program runs from app-<version> under the Windows launcher.
    static bool underLauncher();
    // The environment for starting a copy of Salvor from its file: without the AppImage
    // variables, and without anything pointing into this copy's AppImage mount, which
    // goes away when this copy closes. The new copy mounts itself afresh.
    static QProcessEnvironment freshEnvironment();
    // The settings store: salvor.ini for a portable copy, otherwise the system's own.
    static std::unique_ptr<QSettings> openSettings();

    QString theme() const;
    void setTheme(const QString &theme);
    QString language() const;
    // "" or a code as translation files name them; anything else is refused.
    void setLanguage(const QString &code);
    QString startScreen() const;
    void setStartScreen(const QString &screen);
    bool expertMode() const;
    void setExpertMode(bool on);
    bool debugLog() const;
    void setDebugLog(bool on);
    bool readOnly() const;
    void setReadOnly(bool on);
    bool partitionAlign() const;
    void setPartitionAlign(bool on);
    bool partitionDump() const;
    void setPartitionDump(bool on);
    QStringList recentImages() const;
    QString recoveryFolder() const;
    void setRecoveryFolder(const QString &folder);
    QString saveFolder() const;
    void setSaveFolder(const QString &folder);
    bool saveAlways() const;
    void setSaveAlways(bool on);
    QString scanFormats() const;
    void setScanFormats(const QString &cfg);
    int scanParanoid() const;
    void setScanParanoid(int level);
    bool scanKeepCorrupted() const;
    void setScanKeepCorrupted(bool on);
    bool scanLowMemory() const;
    void setScanLowMemory(bool on);
    QString signatures() const;
    void setSignatures(const QString &text);
    QString imagesBegun() const;
    void setImagesBegun(const QString &json);
    // Places chosen for searches instead of Salvor's own folder (SearchFolders), newest
    // first, so the searches kept there are found and tidied too.
    QStringList searchPlaces() const;
    void setSearchPlaces(const QStringList &places);
    // Scans that save every file, as SearchFolders notes them to carry on later: a JSON
    // array, newest first.
    QString scanNotes() const;
    void setScanNotes(const QString &json);
    // Partition table types chosen for drives and images (Overview → Change…), so every
    // tab reads a drive the same way, now and next time: a JSON object of type ids by
    // EngineClient::tableKey.
    QString toolLog() const;
    void setToolLog(const QString &mode);
    QString toolLogName() const;
    // A name ending in .log, without a folder; anything else is refused.
    void setToolLogName(const QString &name);
    // Whether a log file name will do: ends in .log, has no folder, nothing Windows
    // refuses in a name (: < > " | ? *), 100 bytes at most (the engine's own rule for
    // log_name).
    Q_INVOKABLE static bool goodLogName(const QString &name);
    QString diskTables() const;
    void setDiskTables(const QString &json);
    // Disk tools' choices per drive, as JSON keyed like diskTables (EngineClient::chooseDisk).
    QString diskOptions() const;
    void setDiskOptions(const QString &json);
    Q_INVOKABLE void addRecentImage(const QString &path);
    Q_INVOKABLE void forgetRecentImage(const QString &path);
    bool portable() const { return portableMode(); }
    QString logFile() const;

signals:
    void changed();

private:
    void set(const QString &key, const QVariant &value);
    std::unique_ptr<QSettings> m_settings;
};
