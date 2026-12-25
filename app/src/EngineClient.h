// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of salvor-engine: starts it, asks for admin access when the user
// wants it, and turns replies into properties and signals for QML.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QJSValue>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "ToolLog.h"

class EngineConnection;

class EngineClient : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Engine)
    QML_SINGLETON
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool admin READ admin NOTIFY stateChanged)
    Q_PROPERTY(bool elevating READ elevating NOTIFY elevatingChanged)
    Q_PROPERTY(bool canElevate READ canElevate CONSTANT)
    // Why the engine isn't working, in plain words; empty when it is.
    Q_PROPERTY(QString problem READ problem NOTIFY stateChanged)
    // The engine on disk is from another build (Salvor was updated while open): only
    // starting Salvor again brings it back, so this stays set until then.
    Q_PROPERTY(bool outdated READ outdated NOTIFY stateChanged)
    // The hello reply: versions, platform, admin.
    Q_PROPERTY(QVariantMap info READ info NOTIFY stateChanged)
    // Open image's file types: EnCase images (.E01) too when the engine has libewf.
    Q_PROPERTY(QStringList imageNameFilters READ imageNameFilters NOTIFY stateChanged)
    Q_PROPERTY(QVariantList drives READ drives NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantList volumes READ volumes NOTIFY sourcesChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY sourcesChanged)
    // Jobs this session, oldest first (docs/protocol.md, "Jobs"). Each is a map: id
    // (the app's number), kind (deep-scan; save, saving found files; preview, one found
    // file to look at; copy, ntfs-deleted and file-list, from the Files tab;
    // partition-search, from the Partitions tab), path, params, state (starting, running,
    // stopping or finished), progress (the last job_progress), phases (those seen, in
    // order), found (a partition search's lines so far), finished (the job_finished) and
    // started (ms since the epoch).
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
    Q_PROPERTY(bool jobRunning READ jobRunning NOTIFY jobsChanged)
    // PhotoRec's file formats (list_formats), each with its categories; empty until
    // loadFormats() has an answer.
    Q_PROPERTY(QVariantList formats READ formats NOTIFY formatsChanged)
    Q_PROPERTY(QVariantList formatCategories READ formatCategories CONSTANT)
    // What would be written to each drive while the person looks elsewhere: the
    // Partitions tab's list once it differs from the table on the drive (by the drive's
    // path), and a repair staged on the Repair tab (by "<path>#repair"). Each entry is
    // the tab's own map ({path, name, what, changes, tab}: tab is where it's reviewed,
    // partitions when it doesn't say); the status bar lists them. Kept for this session
    // only.
    Q_PROPERTY(QVariantMap pending READ pending NOTIFY pendingChanged)
    // Writes this session, oldest first: {id, path, name, what, backup, made (ms since the
    // epoch), result (commit's reply), undone}. Each has its Undo in Activity.
    Q_PROPERTY(QVariantList writes READ writes NOTIFY writesChanged)
    // Read-only mode (Settings → Safety), as the engine holds it: commit and undo are
    // refused there while it's on, whatever a button does. Starts from the saved
    // setting; Main.qml keeps it in step with AppSettings.readOnly.
    Q_PROPERTY(bool readOnly READ readOnly WRITE setReadOnly NOTIFY readOnlyChanged)
    // What to type to start salvor-engine from a terminal, for its command lines
    // (testdisk, photorec, fidentify): the AppImage with --engine, or the engine's own
    // path, quoted when it holds a space. Help → Command-line tools shows it.
    Q_PROPERTY(QString commandLine READ commandLine CONSTANT)
    // That path names this version's folder (app-<version> under the Windows
    // launcher), so it changes when Salvor updates.
    Q_PROPERTY(bool commandLineMoves READ commandLineMoves CONSTANT)
    // testdisk.log: TestDisk's own log, beside the backups (src/ToolLog.h).
    Q_PROPERTY(QString testdiskLog READ testdiskLog CONSTANT)

public:
    enum State { Starting, Ready, Failed };
    Q_ENUM(State)

    explicit EngineClient(QObject *parent = nullptr);
    ~EngineClient() override;

    State state() const { return m_state; }
    bool admin() const { return m_admin; }
    bool elevating() const { return m_elevating; }
    bool canElevate() const;
    QString commandLine() const;
    bool commandLineMoves() const;
    QString problem() const { return m_problem; }
    bool outdated() const { return m_outdated; }
    QVariantMap info() const { return m_info; }
    QStringList imageNameFilters() const;
    QVariantList drives() const { return m_drives; }
    QVariantList volumes() const { return m_volumes; }
    bool listing() const { return m_listing; }
    QVariantList jobs() const;
    bool jobRunning() const;
    QVariantList formats() const { return m_formats; }
    QVariantList formatCategories() const { return m_formatCategories; }
    QVariantMap pending() const { return m_pending; }
    QVariantList writes() const { return m_writes; }
    bool readOnly() const { return m_readOnly; }
    void setReadOnly(bool on);

    Q_INVOKABLE void restart();
    Q_INVOKABLE void refreshSources();
    // Answers with sourceOpened or sourceFailed. A table type chosen for the drive is
    // used (chosenTable).
    Q_INVOKABLE void openSource(const QString &path);
    // The partition table type chosen for a drive or image on its Overview tab
    // (Change…), or "" for the one TestDisk works out. Deep scans, the TRIM check and
    // opening the drive all use it when their request doesn't say. source: a drive from
    // the list, or open_source's "source" (path, model, serial, size, image).
    Q_INVOKABLE QString chosenTable(const QVariantMap &source) const;
    // Chooses one; "" goes back to TestDisk's. Open the drive again to see it.
    Q_INVOKABLE void chooseTable(const QVariantMap &source, const QString &table);
    // How Salvor reads a drive, chosen on its Disk tools tab and kept like its table
    // type: {geometry: {cylinders, heads, sectors}, sector_size, safe, direct}, each
    // left out for what TestDisk works out (the protocol's "disk" param). Every request
    // for the drive carries it, opening the drive included. An empty map when none.
    Q_INVOKABLE QVariantMap chosenDisk(const QVariantMap &source) const;
    // Keeps options (only what differs from TestDisk's); an empty map forgets them.
    // Open the drive again to see it.
    Q_INVOKABLE void chooseDisk(const QVariantMap &source, const QVariantMap &options);
    // What a choice is remembered by: the drive's model, serial number and size (its
    // path and size when it has no serial number), or an image's path.
    static QString tableKey(const QVariantMap &source);
    Q_INVOKABLE void grantAdmin();
    Q_INVOKABLE void loadFormats();
    // Params as for deep_scan. The job appears in jobs at once; if the engine refuses
    // it, it leaves again and jobRefused says why. Returns the job's id, or 0 when it's
    // refused at once (jobRefused says why).
    Q_INVOKABLE int startDeepScan(const QVariantMap &params);
    // Params as for recover_found: saves files a search found. With preview, it's one
    // file saved into the search folder to look at, which the Activity panel leaves out.
    Q_INVOKABLE int saveFound(const QVariantMap &params, bool preview = false);
    // Files tab (docs/protocol.md): copy_files, ntfs_deleted and save_file_list, as jobs
    // of kind copy, ntfs-deleted and file-list. The drive's chosen table type is added.
    Q_INVOKABLE int copyFiles(const QVariantMap &params);
    Q_INVOKABLE int findNtfsDeleted(const QVariantMap &params);
    Q_INVOKABLE int saveFileList(const QVariantMap &params);
    Q_INVOKABLE void stopJob(int id);
    // Partitions tab: search_partitions as a job of kind partition-search. Its found
    // lines collect in the job's found.
    Q_INVOKABLE int searchPartitions(const QVariantMap &params);
    // Repair tab: stage_repair as a job of kind repair. Its job_finished holds the
    // changes to review; nothing is written.
    Q_INVOKABLE int stageRepair(const QVariantMap &params);
    // Create image tab: create_image as a job of kind image (a partition, or the whole
    // drive, copied to an image file; resume carries a stopped one on).
    Q_INVOKABLE int createImage(const QVariantMap &params);
    // Fix a video file: fix_video as a job of kind fix-video (a fixed copy of an MKV or
    // WebM video; no drive involved, so nothing of a drive's is added).
    Q_INVOKABLE int fixVideo(const QVariantMap &params);
    // TestDisk's keys while a partition search runs: "skip" (F) or "jump" (+).
    Q_INVOKABLE void controlJob(int id, const QString &action);
    // Keeps what would be written to a drive (pending), or forgets it.
    Q_INVOKABLE void setPending(const QString &path, const QVariantMap &entry);
    Q_INVOKABLE void discardPending(const QString &path);
    // Writes reviewed changes: commit with {path, changes, size}, the backup made in
    // backupFolder() and named after the drive and the time. what says what was written,
    // for Activity ("the partition table"). callback(result, error) as for call(). Once
    // written, it's added to writes and its pending entry goes: params' pending names it
    // (a key of pending; the drive's path when it doesn't say).
    Q_INVOKABLE void writeChanges(const QVariantMap &params, const QString &what, const QJSValue &callback);
    // Puts a write back from its backup file (undo). callback(result, error). A write
    // that failed part way is listed too ("failed": its error code), so its backup can
    // put back what reached the drive. Writes are kept in writes.json beside the
    // backups, so Undo outlasts a restart; a drive found again by its serial number
    // when its path has changed (/dev/sdb is /dev/sdc after a replug).
    Q_INVOKABLE void undoWrite(int id, const QJSValue &callback);
    // Where commits keep their backups: Salvor's data folder, never the drive written.
    Q_INVOKABLE QString backupFolder() const;
    QString testdiskLog() const { return m_testdiskLog.path(); }
    // A request that isn't a job (e.g. trim_check, list_dir; both get the drive's chosen
    // table type): callback(result, error), with error
    // {code, message} when it failed, and empty when it didn't.
    Q_INVOKABLE void call(const QString &method, const QVariantMap &params, const QJSValue &callback);
    // salvor-engine: beside the app, in its engine folder, or (in development) the
    // build's; SALVOR_ENGINE overrides it.
    static QString enginePath();
    // commandLine for an engine path and $APPIMAGE (empty when not an AppImage; Linux).
    static QString commandLineFor(const QString &engine, const QString &appImage);
    // The source as the drive list has it, or an image's path.
    QVariantMap listedSource(const QString &path) const;
    void loadWrites();
    void saveWrites() const;
    void addWrite(const QString &path, const QString &what, const QString &backup, const QVariantMap &result,
                  const QString &failed);
    // params with the drive's chosen table type and disk options, unless they say their
    // own (even null).
    QVariantMap withDrive(const QVariantMap &params) const;
    // A deep scan's params with the drive's table type and the log settings (Settings
    // → Logging), where they don't say otherwise.
    QVariantMap scanDefaults(const QVariantMap &params) const;
    // Takes a finished job off the list.
    Q_INVOKABLE void forgetJob(int id);

signals:
    void stateChanged();
    void sourcesChanged();
    void elevatingChanged();
    void sourceOpened(const QString &path, const QVariantMap &result);
    void sourceFailed(const QString &path, const QString &message);
    // Admin access was declined or couldn't be obtained; the plain engine carries on.
    void adminFailed(const QString &message);
    // A message from TestDisk, for the Activity panel.
    void engineMessage(const QString &text);
    void jobsChanged();
    void formatsChanged();
    void pendingChanged();
    void writesChanged();
    void readOnlyChanged();
    // A write was undone just now (not one undone in an earlier session): its drive
    // holds the old table again.
    void writeUndone(int id, const QString &path);
    // A job didn't start: id is 0 when it never got one.
    void jobRefused(const QString &path, const QString &message, const QString &kind, int id, const QVariantMap &params);
    void jobEnded(const QVariantMap &job);

private:
    struct Job
    {
        int id = 0;
        int engineJob = 0;  // the engine's number, once it has replied
        QString kind;
        QPointer<EngineConnection> engine;
        QString path;
        QVariantMap params;
        QString state;
        QVariantMap progress;
        QStringList phases;
        QVariantMap finished;
        QVariantList map;     // the sector map, as last sent (it comes only when it changes)
        QVariantList mapTypes;  // the file types its numbers stand for
        QVariantList newest;  // the newest files, likewise
        QVariantMap saved;    // files saved so far by extension as saved, likewise
        QVariantList found;   // a partition search's lines, each job_progress adding its own
        // Its finds grouped by filesystem, size and label (Deeper Search finds one
        // partition several times): {fs, label, size, start, hits, in_table}.
        QVariantList places;
        QHash<QString, int> placeAt;
        qint64 started = 0;
        bool stopWanted = false;
    };

    int startJob(const QString &method, const QString &kind, const QVariantMap &params);
    void watchJobs(EngineConnection *engine);
    void keepToolLog(const QString &tool, const QString &level, const QString &text);
    void jobEvent(EngineConnection *engine, const QJsonObject &event);
    void finishJob(Job &job, const QVariantMap &finished);
    static void addPlaces(Job &job, const QJsonArray &parts);
    // Ends every job still going: the engine they ran on has gone.
    void endJobs(const QString &message);
    Job *job(int id);
    static QVariantMap jobMap(const Job &job);
    void jobsUpdated();
    // Answers a QML callback(result, error).
    void answer(const QJSValue &callback, const QVariantMap &result, const QVariantMap &error);
    EngineConnection *connectEngine(int mode);
    void hello(EngineConnection *connection, bool elevated);
    // Tells the engine read-only mode as it now stands (set_safety).
    void sendSafety();
    void setState(State state, const QString &problem = {});

    QPointer<EngineConnection> m_engine;
    QPointer<EngineConnection> m_elevated;
    State m_state = Starting;
    bool m_admin = false;
    bool m_elevating = false;
    bool m_listing = false;
    bool m_outdated = false;
    bool m_readOnly = false;
    QString m_problem;
    QVariantMap m_info;
    QVariantList m_drives;
    QVariantList m_volumes;
    QList<Job> m_jobs;
    QVariantList m_jobList;  // m_jobs for QML, made again on each change
    int m_lastJob = 0;
    QVariantMap m_pending;
    ToolLog m_testdiskLog{backupFolder() + QStringLiteral("/testdisk.log")};
    QVariantList m_writes;
    int m_lastWrite = 0;
    QVariantList m_formats;
    QVariantList m_formatCategories;
    bool m_loadingFormats = false;
};
