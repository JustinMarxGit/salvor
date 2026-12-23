// SPDX-License-Identifier: GPL-3.0-or-later
#include "EngineClient.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "EngineConnection.h"
#include "FormatCatalog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

EngineClient::EngineClient(QObject *parent) : QObject(parent)
{
    m_formatCategories = FormatCatalog::categories(FormatCatalog::builtIn());
    restart();
}

EngineClient::~EngineClient() = default;

QString EngineClient::enginePath()
{
#ifdef Q_OS_WIN
    const QString exe = QStringLiteral("salvor-engine.exe");
#else
    const QString exe = QStringLiteral("salvor-engine");
#endif
    const QString override = qEnvironmentVariable("SALVOR_ENGINE");
    if (!override.isEmpty())
        return override;
    const QDir appDir(QCoreApplication::applicationDirPath());
    const QStringList candidates{appDir.filePath(exe),
                                 appDir.filePath(QStringLiteral(SALVOR_ENGINE_RELATIVE_DIR) + u'/' + exe)};
    for (const QString &candidate : candidates) {
        if (QFileInfo(candidate).isExecutable())
            return QDir::cleanPath(candidate);
    }
#ifdef SALVOR_ENGINE_BUILD_PATH
    // Running from the build folder during development.
    if (QFileInfo(QStringLiteral(SALVOR_ENGINE_BUILD_PATH)).isExecutable())
        return QStringLiteral(SALVOR_ENGINE_BUILD_PATH);
#endif
    return QDir::cleanPath(candidates.first());
}

bool EngineClient::canElevate() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
#endif
}

void EngineClient::setState(State state, const QString &problem)
{
    m_state = state;
    m_problem = problem;
    emit stateChanged();
}

void EngineClient::restart()
{
    endJobs(tr("It stopped when Salvor's engine restarted."));
    if (m_engine) {
        m_engine->stop();
        m_engine->deleteLater();
    }
    m_admin = false;
    m_info.clear();
    m_drives.clear();
    m_volumes.clear();
    emit sourcesChanged();
    setState(Starting);
    auto *engine = new EngineConnection(EngineConnection::Mode::Plain, enginePath(), this);
    m_engine = engine;
    connect(engine, &EngineConnection::connected, this, [this, engine] { hello(engine, false); });
    connect(engine, &EngineConnection::message, this, &EngineClient::engineMessage);
    watchJobs(engine);
    connect(engine, &EngineConnection::failed, this, [this, engine](int, const QString &message) {
        if (engine != m_engine)
            return;
        endJobs(tr("Salvor's engine stopped, and this with it."));
        setState(Failed, message);
    });
    engine->start();
}

void EngineClient::hello(EngineConnection *connection, bool elevated)
{
    QJsonObject params{{"protocol", 1}, {"build_id", QStringLiteral(SALVOR_BUILD_ID)}};
    if (!connection->token().isEmpty())
        params.insert(QStringLiteral("token"), connection->token());
    connection->request(QStringLiteral("hello"), params, [this, connection, elevated](const QJsonObject &reply) {
        const QJsonObject error = reply.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty()) {
            // A stopped engine reports through EngineConnection::failed instead.
            if (error.value(QStringLiteral("code")).toString() == QStringLiteral("engine_stopped"))
                return;
            const QString message = error.value(QStringLiteral("message")).toString();
            if (error.value(QStringLiteral("code")).toString() == QStringLiteral("build_mismatch")
                && (connection == m_elevated || connection == m_engine)) {
                m_outdated = true;
                emit stateChanged();
            }
            if (elevated && connection == m_elevated) {
                m_elevated = nullptr;
                m_elevating = false;
                emit elevatingChanged();
                connection->stop();
                connection->deleteLater();
                emit adminFailed(message);
            } else if (connection == m_engine) {
                setState(Failed, message);
            }
            return;
        }
        const QVariantMap info = reply.value(QStringLiteral("result")).toObject().toVariantMap();
        if (elevated) {
            if (connection != m_elevated)
                return;
            m_elevated = nullptr;
            m_elevating = false;
            emit elevatingChanged();
            if (!info.value(QStringLiteral("admin")).toBool()) {
                connection->stop();
                connection->deleteLater();
                emit adminFailed(tr("The engine started, but without admin rights."));
                return;
            }
            // Swap in the elevated engine; the plain one leaves, with any job it ran
            // (none should: grantAdmin and startDeepScan wait for each other).
            endJobs(tr("It stopped when Salvor switched to admin access."));
            if (m_engine) {
                m_engine->stop();
                m_engine->deleteLater();
            }
            m_engine = connection;
        } else if (connection != m_engine) {
            return;
        }
        m_info = info;
        m_admin = info.value(QStringLiteral("admin")).toBool();
        AppLog::write(QStringLiteral("engine ready: TestDisk %1, %2, admin %3")
                          .arg(info.value(QStringLiteral("core")).toMap().value(QStringLiteral("version")).toString(),
                               info.value(QStringLiteral("os")).toString(),
                               m_admin ? QStringLiteral("yes") : QStringLiteral("no")));
        setState(Ready);
        refreshSources();
        loadFormats();
    });
}

void EngineClient::grantAdmin()
{
    if (m_admin || m_elevating || m_state != Ready)
        return;
    if (jobRunning()) {
        // The admin engine replaces this one, which would stop the scan.
        emit adminFailed(tr("Wait for the search or the saving to finish, or stop it: switching to admin access "
                            "restarts Salvor's engine, which would stop it."));
        return;
    }
    if (m_outdated) {
        // The engine on disk is another build: it would ask for the password, then refuse.
        emit adminFailed(tr("Salvor was updated while it was open. Restart Salvor to use the new version."));
        return;
    }
    auto *elevated = new EngineConnection(EngineConnection::Mode::Elevated, enginePath(), this);
    m_elevated = elevated;
    m_elevating = true;
    emit elevatingChanged();
    connect(elevated, &EngineConnection::connected, this, [this, elevated] { hello(elevated, true); });
    connect(elevated, &EngineConnection::message, this, &EngineClient::engineMessage);
    watchJobs(elevated);
    connect(elevated, &EngineConnection::failed, this, [this, elevated](int, const QString &message) {
        if (elevated == m_engine) {
            endJobs(tr("Salvor's engine stopped, and this with it."));
            setState(Failed, message);
            return;
        }
        if (elevated != m_elevated)
            return;
        m_elevated = nullptr;
        m_elevating = false;
        emit elevatingChanged();
        elevated->deleteLater();
        emit adminFailed(message);
    });
    elevated->start();
}

void EngineClient::refreshSources()
{
    if (!m_engine || m_state != Ready)
        return;
    m_listing = true;
    emit sourcesChanged();
    EngineConnection *engine = m_engine;
    engine->request(QStringLiteral("list_sources"), {}, [this, engine](const QJsonObject &reply) {
        if (engine != m_engine)
            return;
        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
        m_drives = result.value(QStringLiteral("drives")).toArray().toVariantList();
        m_volumes = result.value(QStringLiteral("volumes")).toArray().toVariantList();
        m_listing = false;
        emit sourcesChanged();
    });
}

void EngineClient::openSource(const QString &path)
{
    if (!m_engine || m_state != Ready) {
        emit sourceFailed(path, m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem);
        return;
    }
    QJsonObject params{{"path", path}};
    const QString table = chosenTable(listedSource(path));
    if (!table.isEmpty())
        params.insert(QStringLiteral("table"), table);
    m_engine->request(QStringLiteral("open_source"), params, [this, path](const QJsonObject &reply) {
        const QJsonObject error = reply.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty())
            emit sourceFailed(path, error.value(QStringLiteral("message")).toString());
        else
            emit sourceOpened(path, reply.value(QStringLiteral("result")).toObject().toVariantMap());
    });
}

// ---- partition table types ---------------------------------------------------------

QString EngineClient::tableKey(const QVariantMap &source)
{
    const QString path = source.value(QStringLiteral("path")).toString();
    if (source.value(QStringLiteral("image")).toBool())
        return QStringLiteral("image\t") + QFileInfo(path).absoluteFilePath();
    const QString size = QString::number(source.value(QStringLiteral("size")).toLongLong());
    const QString serial = source.value(QStringLiteral("serial")).toString();
    if (serial.isEmpty())
        return QStringLiteral("drive\t") + path + QLatin1Char('\t') + size;
    return QStringLiteral("drive\t") + source.value(QStringLiteral("model")).toString() + QLatin1Char('\t')
         + serial + QLatin1Char('\t') + size;
}

QVariantMap EngineClient::listedSource(const QString &path) const
{
    for (const QVariantList *list : {&m_drives, &m_volumes}) {
        for (const QVariant &item : *list) {
            const QVariantMap drive = item.toMap();
            if (drive.value(QStringLiteral("path")).toString() == path)
                return drive;
        }
    }
    return {{QStringLiteral("path"), path}, {QStringLiteral("image"), true}};
}

QString EngineClient::chosenTable(const QVariantMap &source) const
{
    const QJsonObject tables = QJsonDocument::fromJson(AppSettings().diskTables().toUtf8()).object();
    return tables.value(tableKey(source)).toString();
}

void EngineClient::chooseTable(const QVariantMap &source, const QString &table)
{
    AppSettings settings;
    QJsonObject tables = QJsonDocument::fromJson(settings.diskTables().toUtf8()).object();
    if (table.isEmpty())
        tables.remove(tableKey(source));
    else
        tables.insert(tableKey(source), table);
    settings.setDiskTables(QString::fromUtf8(QJsonDocument(tables).toJson(QJsonDocument::Compact)));
    AppLog::write(table.isEmpty() ? QStringLiteral("Partition table type: back to TestDisk's for %1")
                                       .arg(source.value(QStringLiteral("path")).toString())
                                 : QStringLiteral("Partition table type: %1 chosen for %2")
                                       .arg(table, source.value(QStringLiteral("path")).toString()));
}

QVariantMap EngineClient::withTable(const QVariantMap &params) const
{
    if (params.contains(QStringLiteral("table")))
        return params;
    const QString table = chosenTable(listedSource(params.value(QStringLiteral("path")).toString()));
    if (table.isEmpty())
        return params;
    QVariantMap with = params;
    with.insert(QStringLiteral("table"), table);
    return with;
}

QVariantMap EngineClient::scanDefaults(const QVariantMap &params) const
{
    QVariantMap with = withTable(params);
    const AppSettings settings;
    if (!with.contains(QStringLiteral("log")))
        with.insert(QStringLiteral("log"), settings.toolLog());
    if (!with.contains(QStringLiteral("log_name")))
        with.insert(QStringLiteral("log_name"), settings.toolLogName());
    return with;
}

void EngineClient::call(const QString &method, const QVariantMap &params, const QJSValue &callback)
{
    const auto answer = [this, callback](const QVariantMap &result, const QVariantMap &error) {
        QJSEngine *js = qjsEngine(this);
        if (js && callback.isCallable())
            QJSValue(callback).call({js->toScriptValue(result), js->toScriptValue(error)});
    };
    if (!m_engine || m_state != Ready) {
        answer({}, {{QStringLiteral("code"), QStringLiteral("not_ready")},
                    {QStringLiteral("message"), m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem}});
        return;
    }
    const QVariantMap sent = method == QLatin1String("trim_check") || method == QLatin1String("list_dir")
        ? withTable(params) : params;
    m_engine->request(method, QJsonObject::fromVariantMap(sent), [answer](const QJsonObject &reply) {
        answer(reply.value(QStringLiteral("result")).toObject().toVariantMap(),
               reply.value(QStringLiteral("error")).toObject().toVariantMap());
    });
}

// ---- jobs ---------------------------------------------------------------------------

void EngineClient::loadFormats()
{
    if (!m_formats.isEmpty() || m_loadingFormats || !m_engine || m_state != Ready)
        return;
    m_loadingFormats = true;
    m_engine->request(QStringLiteral("list_formats"), {}, [this](const QJsonObject &reply) {
        m_loadingFormats = false;
        const QJsonArray formats = reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("formats")).toArray();
        if (formats.isEmpty()) {
            AppLog::write(QStringLiteral("the engine listed no file formats: %1")
                              .arg(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString()));
            return;
        }
        m_formats = FormatCatalog::annotate(formats, FormatCatalog::builtIn());
        emit formatsChanged();
    });
}

void EngineClient::watchJobs(EngineConnection *engine)
{
    connect(engine, &EngineConnection::jobEvent, this, [this, engine](const QJsonObject &event) {
        jobEvent(engine, event);
    });
}

EngineClient::Job *EngineClient::job(int id)
{
    for (Job &job : m_jobs) {
        if (job.id == id)
            return &job;
    }
    return nullptr;
}

QVariantMap EngineClient::jobMap(const Job &job)
{
    return QVariantMap{{QStringLiteral("id"), job.id},
                       {QStringLiteral("kind"), job.kind},
                       {QStringLiteral("job"), job.engineJob},
                       {QStringLiteral("path"), job.path},
                       {QStringLiteral("params"), job.params},
                       {QStringLiteral("state"), job.state},
                       {QStringLiteral("progress"), job.progress},
                       {QStringLiteral("phases"), job.phases},
                       {QStringLiteral("finished"), job.finished},
                       {QStringLiteral("map"), job.map},
                       {QStringLiteral("mapTypes"), job.mapTypes},
                       {QStringLiteral("newest"), job.newest},
                       {QStringLiteral("saved"), job.saved},
                       {QStringLiteral("started"), job.started}};
}

void EngineClient::jobsUpdated()
{
    m_jobList.clear();
    for (const Job &job : std::as_const(m_jobs))
        m_jobList << jobMap(job);
    emit jobsChanged();
}

QVariantList EngineClient::jobs() const
{
    return m_jobList;
}

bool EngineClient::jobRunning() const
{
    for (const Job &job : m_jobs) {
        if (job.state != QStringLiteral("finished"))
            return true;
    }
    return false;
}

int EngineClient::startDeepScan(const QVariantMap &params)
{
    return startJob(QStringLiteral("deep_scan"), QStringLiteral("deep-scan"), scanDefaults(params));
}

int EngineClient::saveFound(const QVariantMap &params, bool preview)
{
    return startJob(QStringLiteral("recover_found"), preview ? QStringLiteral("preview") : QStringLiteral("save"), params);
}

int EngineClient::copyFiles(const QVariantMap &params)
{
    return startJob(QStringLiteral("copy_files"), QStringLiteral("copy"), withTable(params));
}

int EngineClient::findNtfsDeleted(const QVariantMap &params)
{
    return startJob(QStringLiteral("ntfs_deleted"), QStringLiteral("ntfs-deleted"), withTable(params));
}

int EngineClient::saveFileList(const QVariantMap &params)
{
    return startJob(QStringLiteral("save_file_list"), QStringLiteral("file-list"), withTable(params));
}

int EngineClient::startJob(const QString &method, const QString &kind, const QVariantMap &params)
{
    const QString path = params.value(QStringLiteral("path")).toString();
    if (!m_engine || m_state != Ready) {
        emit jobRefused(path, m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem, kind, 0, params);
        return 0;
    }
    if (m_elevating) {
        emit jobRefused(path, tr("Salvor is asking for admin access. Try again once that's done."), kind, 0, params);
        return 0;
    }
    Job job;
    job.id = ++m_lastJob;
    job.kind = kind;
    job.engine = m_engine;
    job.path = path;
    job.params = params;
    job.state = QStringLiteral("starting");
    job.started = QDateTime::currentMSecsSinceEpoch();
    m_jobs.append(job);
    jobsUpdated();
    const QString destination = params.value(QStringLiteral("destination")).toString();
    if (kind == QStringLiteral("deep-scan"))
        AppLog::write(QStringLiteral("deep scan of %1 into %2, %3")
                          .arg(path, destination, params.value(QStringLiteral("save"), QStringLiteral("everything")).toString()));
    else if (kind == QStringLiteral("copy"))
        AppLog::write(QStringLiteral("copying %1 items from %2 into %3")
                          .arg(params.value(QStringLiteral("items")).toList().size()).arg(path, destination));
    else if (kind == QStringLiteral("ntfs-deleted"))
        AppLog::write(QStringLiteral("looking for deleted NTFS files on %1").arg(path));
    else if (kind == QStringLiteral("file-list"))
        AppLog::write(QStringLiteral("listing every file on %1 into %2").arg(path, params.value(QStringLiteral("file")).toString()));
    else
        AppLog::write(QStringLiteral("%1 of %2 found files from %3 into %4")
                          .arg(kind).arg(params.value(QStringLiteral("files")).toList().size()).arg(path, destination));

    const int id = job.id;
    EngineConnection *engine = m_engine;
    engine->request(method, QJsonObject::fromVariantMap(params), [this, id, engine](const QJsonObject &reply) {
        Job *started = this->job(id);
        if (!started)
            return;
        const QJsonObject error = reply.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty()) {
            const QString path = started->path;
            const QString kind = started->kind;
            const QVariantMap params = started->params;
            m_jobs.removeIf([id](const Job &j) { return j.id == id; });
            jobsUpdated();
            emit jobRefused(path, error.value(QStringLiteral("message")).toString(), kind, id, params);
            return;
        }
        started->engineJob = reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("job")).toInt();
        if (started->state == QStringLiteral("starting"))
            started->state = QStringLiteral("running");
        else if (started->stopWanted)
            engine->request(QStringLiteral("job_stop"), QJsonObject{{"job", started->engineJob}}, nullptr);
        jobsUpdated();
    });
    return id;
}

void EngineClient::stopJob(int id)
{
    Job *job = this->job(id);
    if (!job || (job->state != QStringLiteral("starting") && job->state != QStringLiteral("running")))
        return;
    // A job the engine hasn't numbered yet is stopped as soon as it is.
    if (job->state == QStringLiteral("starting"))
        job->stopWanted = true;
    else if (job->engine)
        job->engine->request(QStringLiteral("job_stop"), QJsonObject{{"job", job->engineJob}}, nullptr);
    job->state = QStringLiteral("stopping");
    jobsUpdated();
}

void EngineClient::forgetJob(int id)
{
    if (m_jobs.removeIf([id](const Job &j) { return j.id == id && j.state == QStringLiteral("finished"); }) > 0)
        jobsUpdated();
}

void EngineClient::jobEvent(EngineConnection *engine, const QJsonObject &event)
{
    const int number = event.value(QStringLiteral("job")).toInt();
    const QString kind = event.value(QStringLiteral("event")).toString();
    for (Job &job : m_jobs) {
        if (job.engine != engine || job.engineJob != number || job.state == QStringLiteral("finished"))
            continue;
        // The sector map and the newest files come only when they have changed: keep them.
        if (event.contains(QStringLiteral("map"))) {
            job.map = event.value(QStringLiteral("map")).toArray().toVariantList();
            job.mapTypes = event.value(QStringLiteral("map_types")).toArray().toVariantList();
        }
        if (event.contains(QStringLiteral("newest")))
            job.newest = event.value(QStringLiteral("newest")).toArray().toVariantList();
        if (event.contains(QStringLiteral("saved")))
            job.saved = event.value(QStringLiteral("saved")).toObject().toVariantMap();
        if (kind == QStringLiteral("job_progress")) {
            job.progress = event.toVariantMap();
            job.progress.remove(QStringLiteral("map"));
            job.progress.remove(QStringLiteral("map_types"));
            job.progress.remove(QStringLiteral("newest"));
            job.progress.remove(QStringLiteral("saved"));
            const QString phase = event.value(QStringLiteral("phase")).toString();
            if (!phase.isEmpty() && (job.phases.isEmpty() || job.phases.constLast() != phase))
                job.phases << phase;
            jobsUpdated();
        } else {
            finishJob(job, event.toVariantMap());
        }
        return;
    }
}

void EngineClient::finishJob(Job &job, const QVariantMap &finished)
{
    job.state = QStringLiteral("finished");
    job.finished = finished;
    const QVariantMap ended = jobMap(job);
    jobsUpdated();
    emit jobEnded(ended);
}

void EngineClient::endJobs(const QString &message)
{
    QList<QVariantMap> ended;
    for (Job &job : m_jobs) {
        if (job.state == QStringLiteral("finished"))
            continue;
        job.state = QStringLiteral("finished");
        job.finished = QVariantMap{{QStringLiteral("result"), QStringLiteral("failed")},
                                   {QStringLiteral("message"), message}};
        ended << jobMap(job);
    }
    if (ended.isEmpty())
        return;
    jobsUpdated();
    for (const QVariantMap &job : std::as_const(ended))
        emit jobEnded(job);
}
