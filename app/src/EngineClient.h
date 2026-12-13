// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of salvor-engine: starts it, asks for admin access when the user
// wants it, and turns replies into properties and signals for QML.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QJSValue>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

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
    // The hello reply: versions, platform, admin.
    Q_PROPERTY(QVariantMap info READ info NOTIFY stateChanged)
    Q_PROPERTY(QVariantList drives READ drives NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantList volumes READ volumes NOTIFY sourcesChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY sourcesChanged)
    // Jobs this session, oldest first (docs/protocol.md, "Jobs"). Each is a map: id
    // (the app's number), kind (deep-scan; save, saving found files; preview, one found
    // file to look at), path, params, state (starting, running, stopping or finished),
    // progress (the last job_progress), phases (those seen, in order), finished (the
    // job_finished) and started (ms since the epoch).
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
    Q_PROPERTY(bool jobRunning READ jobRunning NOTIFY jobsChanged)
    // PhotoRec's file formats (list_formats), each with its categories; empty until
    // loadFormats() has an answer.
    Q_PROPERTY(QVariantList formats READ formats NOTIFY formatsChanged)
    Q_PROPERTY(QVariantList formatCategories READ formatCategories CONSTANT)

public:
    enum State { Starting, Ready, Failed };
    Q_ENUM(State)

    explicit EngineClient(QObject *parent = nullptr);
    ~EngineClient() override;

    State state() const { return m_state; }
    bool admin() const { return m_admin; }
    bool elevating() const { return m_elevating; }
    bool canElevate() const;
    QString problem() const { return m_problem; }
    QVariantMap info() const { return m_info; }
    QVariantList drives() const { return m_drives; }
    QVariantList volumes() const { return m_volumes; }
    bool listing() const { return m_listing; }
    QVariantList jobs() const;
    bool jobRunning() const;
    QVariantList formats() const { return m_formats; }
    QVariantList formatCategories() const { return m_formatCategories; }

    Q_INVOKABLE void restart();
    Q_INVOKABLE void refreshSources();
    // Answers with sourceOpened or sourceFailed.
    Q_INVOKABLE void openSource(const QString &path);
    Q_INVOKABLE void grantAdmin();
    Q_INVOKABLE void loadFormats();
    // Params as for deep_scan. The job appears in jobs at once; if the engine refuses
    // it, it leaves again and jobRefused says why. Returns the job's id, or 0 when it's
    // refused at once (jobRefused says why).
    Q_INVOKABLE int startDeepScan(const QVariantMap &params);
    // Params as for recover_found: saves files a search found. With preview, it's one
    // file saved into the search folder to look at, which the Activity panel leaves out.
    Q_INVOKABLE int saveFound(const QVariantMap &params, bool preview = false);
    Q_INVOKABLE void stopJob(int id);
    // A request that isn't a job (e.g. trim_check): callback(result, error), with error
    // {code, message} when it failed, and empty when it didn't.
    Q_INVOKABLE void call(const QString &method, const QVariantMap &params, const QJSValue &callback);
    // salvor-engine: beside the app, in its engine folder, or (in development) the
    // build's; SALVOR_ENGINE overrides it.
    static QString enginePath();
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
        qint64 started = 0;
        bool stopWanted = false;
    };

    int startJob(const QString &method, const QString &kind, const QVariantMap &params);
    void watchJobs(EngineConnection *engine);
    void jobEvent(EngineConnection *engine, const QJsonObject &event);
    void finishJob(Job &job, const QVariantMap &finished);
    // Ends every job still going: the engine they ran on has gone.
    void endJobs(const QString &message);
    Job *job(int id);
    static QVariantMap jobMap(const Job &job);
    void jobsUpdated();
    EngineConnection *connectEngine(int mode);
    void hello(EngineConnection *connection, bool elevated);
    void setState(State state, const QString &problem = {});

    QPointer<EngineConnection> m_engine;
    QPointer<EngineConnection> m_elevated;
    State m_state = Starting;
    bool m_admin = false;
    bool m_elevating = false;
    bool m_listing = false;
    QString m_problem;
    QVariantMap m_info;
    QVariantList m_drives;
    QVariantList m_volumes;
    QList<Job> m_jobs;
    QVariantList m_jobList;  // m_jobs for QML, made again on each change
    int m_lastJob = 0;
    QVariantList m_formats;
    QVariantList m_formatCategories;
    bool m_loadingFormats = false;
};
