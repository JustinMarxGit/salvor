// SPDX-License-Identifier: GPL-3.0-or-later
#include "EngineClient.h"

#include "AppLog.h"
#include "AppSettings.h"
#include "EngineConnection.h"
#include "FormatCatalog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

EngineClient::EngineClient(QObject *parent) : QObject(parent)
{
    m_formatCategories = FormatCatalog::categories(FormatCatalog::builtIn());
    m_readOnly = AppSettings().readOnly();
    loadWrites();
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

QString EngineClient::commandLine() const
{
    return commandLineFor(enginePath(), qEnvironmentVariable("APPIMAGE"));
}

QString EngineClient::commandLineFor(const QString &engine, const QString &appImage)
{
    QString program = QDir::toNativeSeparators(engine);
    QString suffix;
#ifndef Q_OS_WIN
    // The engine inside an AppImage is in its mount, which goes when this copy closes;
    // the AppImage starts it itself with --engine (packaging/linux/AppRun).
    if (!appImage.isEmpty()) {
        program = appImage;
        suffix = QStringLiteral(" --engine");
    }
#else
    Q_UNUSED(appImage)
#endif
    // Quoted as the platform's shell needs it: anything past plain path characters.
#ifdef Q_OS_WIN
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_.\\\\:+@-]+$"));
#else
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_./:+@%=,-]+$"));
#endif
    if (!plain.match(program).hasMatch()) {
#ifdef Q_OS_WIN
        program = u'"' + program + u'"';
#else
        program = u'\'' + program.replace(u'\'', QStringLiteral("'\\''")) + u'\'';
#endif
    }
    return program + suffix;
}

bool EngineClient::commandLineMoves() const
{
    return AppSettings::underLauncher();
}

bool EngineClient::canElevate() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
#endif
}

QStringList EngineClient::imageNameFilters() const
{
    const QString ewf = m_info.value(QStringLiteral("libraries")).toMap().value(QStringLiteral("ewf")).toString();
    const bool e01 = !ewf.isEmpty() && ewf != QLatin1String("none");
    return {e01 ? tr("Disk images (*.img *.dd *.raw *.bin *.iso *.dsk *.001 *.E01 *.e01)")
                : tr("Disk images (*.img *.dd *.raw *.bin *.iso *.dsk *.001)"),
            tr("All files (*)")};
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
    connect(engine, &EngineConnection::logLine, this, &EngineClient::keepToolLog);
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
    QJsonObject params{{"protocol", 1}, {"build_id", QStringLiteral(SALVOR_BUILD_ID)}, {"read_only", m_readOnly}};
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
        // Changed while this engine was starting: the engine has to hold it too (sent
        // once it is Ready, which sendSafety waits for).
        if (info.value(QStringLiteral("read_only")).toBool() != m_readOnly)
            sendSafety();
        refreshSources();
        loadFormats();
    });
}

void EngineClient::setReadOnly(bool on)
{
    if (on == m_readOnly)
        return;
    m_readOnly = on;
    AppLog::write(on ? QStringLiteral("read-only mode on: nothing will be written to drives")
                     : QStringLiteral("read-only mode off"));
    emit readOnlyChanged();
    sendSafety();
}

void EngineClient::sendSafety()
{
    // An engine still starting gets it with hello, and checks it then.
    if (!m_engine || m_state != Ready)
        return;
    m_engine->request(QStringLiteral("set_safety"), QJsonObject{{"read_only", m_readOnly}},
                      [](const QJsonObject &reply) {
        const QJsonObject error = reply.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty())
            AppLog::write(QStringLiteral("the engine didn't take read-only mode: %1")
                              .arg(error.value(QStringLiteral("message")).toString()));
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
    connect(elevated, &EngineConnection::logLine, this, &EngineClient::keepToolLog);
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
    const QJsonObject params = QJsonObject::fromVariantMap(withDrive({{QStringLiteral("path"), path}}));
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

QVariantMap EngineClient::chosenDisk(const QVariantMap &source) const
{
    const QJsonObject all = QJsonDocument::fromJson(AppSettings().diskOptions().toUtf8()).object();
    return all.value(tableKey(source)).toObject().toVariantMap();
}

void EngineClient::chooseDisk(const QVariantMap &source, const QVariantMap &options)
{
    // Only what differs from TestDisk's: a geometry with nothing in it, a sector size of
    // 0 and false flags are left out.
    QJsonObject kept;
    QJsonObject geometry;
    const QVariantMap given = options.value(QStringLiteral("geometry")).toMap();
    for (const QString &name : {QStringLiteral("cylinders"), QStringLiteral("heads"), QStringLiteral("sectors")}) {
        const qint64 n = given.value(name).toLongLong();
        if (n > 0)
            geometry.insert(name, n);
    }
    if (!geometry.isEmpty())
        kept.insert(QStringLiteral("geometry"), geometry);
    const qint64 sectorSize = options.value(QStringLiteral("sector_size")).toLongLong();
    if (sectorSize > 0)
        kept.insert(QStringLiteral("sector_size"), sectorSize);
    for (const QString &flag : {QStringLiteral("safe"), QStringLiteral("direct")}) {
        if (options.value(flag).toBool())
            kept.insert(flag, true);
    }
    AppSettings settings;
    QJsonObject all = QJsonDocument::fromJson(settings.diskOptions().toUtf8()).object();
    if (kept.isEmpty())
        all.remove(tableKey(source));
    else
        all.insert(tableKey(source), kept);
    settings.setDiskOptions(QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
    AppLog::write(kept.isEmpty() ? QStringLiteral("Disk options: back to TestDisk's for %1")
                                     .arg(source.value(QStringLiteral("path")).toString())
                                 : QStringLiteral("Disk options for %1: %2")
                                     .arg(source.value(QStringLiteral("path")).toString(),
                                          QString::fromUtf8(QJsonDocument(kept).toJson(QJsonDocument::Compact))));
}

QVariantMap EngineClient::withDrive(const QVariantMap &params) const
{
    const QVariantMap source = listedSource(params.value(QStringLiteral("path")).toString());
    QVariantMap with = params;
    if (!with.contains(QStringLiteral("table"))) {
        const QString table = chosenTable(source);
        if (!table.isEmpty())
            with.insert(QStringLiteral("table"), table);
    }
    if (!with.contains(QStringLiteral("disk"))) {
        const QVariantMap disk = chosenDisk(source);
        if (!disk.isEmpty())
            with.insert(QStringLiteral("disk"), disk);
    }
    return with;
}

QVariantMap EngineClient::scanDefaults(const QVariantMap &params) const
{
    QVariantMap with = withDrive(params);
    const AppSettings settings;
    if (!with.contains(QStringLiteral("log")))
        with.insert(QStringLiteral("log"), settings.toolLog());
    if (!with.contains(QStringLiteral("log_name")))
        with.insert(QStringLiteral("log_name"), settings.toolLogName());
    return with;
}

void EngineClient::answer(const QJSValue &callback, const QVariantMap &result, const QVariantMap &error)
{
    QJSEngine *js = qjsEngine(this);
    if (js && callback.isCallable())
        QJSValue(callback).call({js->toScriptValue(result), js->toScriptValue(error)});
}

void EngineClient::call(const QString &method, const QVariantMap &params, const QJSValue &callback)
{
    if (!m_engine || m_state != Ready) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("not_ready")},
                              {QStringLiteral("message"), m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem}});
        return;
    }
    // Every request that opens the drive reads it the way chosen for it (its table type
    // and Disk tools options); writing and putting back work on the drive as it is.
    const bool readsDrive = params.contains(QStringLiteral("path")) && method != QLatin1String("commit")
        && method != QLatin1String("undo");
    const QVariantMap sent = readsDrive ? withDrive(params) : params;
    m_engine->request(method, QJsonObject::fromVariantMap(sent), [this, callback](const QJsonObject &reply) {
        answer(callback, reply.value(QStringLiteral("result")).toObject().toVariantMap(),
               reply.value(QStringLiteral("error")).toObject().toVariantMap());
    });
}

// ---- pending changes, writes and undo ------------------------------------------------

void EngineClient::setPending(const QString &path, const QVariantMap &entry)
{
    if (m_pending.value(path).toMap() == entry)
        return;
    m_pending.insert(path, entry);
    emit pendingChanged();
}

void EngineClient::discardPending(const QString &path)
{
    if (m_pending.remove(path) > 0)
        emit pendingChanged();
}

QString EngineClient::backupFolder() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/backups");
}

// TestDisk's lines, into testdisk.log beside the backups, as Settings → Logging says.
void EngineClient::keepToolLog(const QString &tool, const QString &level, const QString &text)
{
    if (tool != QLatin1String("testdisk"))
        return;
    const AppSettings settings;
    const QString testdisk = m_info.value(QStringLiteral("core")).toMap().value(QStringLiteral("version")).toString();
    m_testdiskLog.write(level, text, settings.toolLog(), settings.debugLog(),
                        ToolLog::heading(QDateTime::currentDateTime(), QCoreApplication::applicationVersion(), testdisk));
}

// ---- writes, kept with their backups ---------------------------------------------------

// Each write as Activity lists it, without the commit's full reply: writes.json in the
// backups folder, newest last. Kept to the newest 50; their backup files stay.
static constexpr int WritesKept = 50;

static QString writesIndex(const QString &folder)
{
    return folder + QStringLiteral("/writes.json");
}

void EngineClient::loadWrites()
{
    QFile file(writesIndex(backupFolder()));
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonArray saved = QJsonDocument::fromJson(file.readAll()).array();
    m_writes.clear();
    for (const QJsonValue &value : saved) {
        QVariantMap write = value.toObject().toVariantMap();
        // A write whose backup has gone can't be undone: it isn't listed.
        if (!QFileInfo::exists(write.value(QStringLiteral("backup")).toString()))
            continue;
        write.insert(QStringLiteral("id"), ++m_lastWrite);
        m_writes << write;
    }
}

void EngineClient::saveWrites() const
{
    QJsonArray list;
    for (const QVariant &item : m_writes) {
        QVariantMap write = item.toMap();
        write.remove(QStringLiteral("id"));
        list.append(QJsonObject::fromVariantMap(write));
    }
    QSaveFile file(writesIndex(backupFolder()));
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(list).toJson()) < 0 || !file.commit())
        AppLog::write(QStringLiteral("couldn't save the list of writes in %1").arg(file.fileName()));
}

// The partitions the system kept in their old place after a write or undo, each with
// its start in bytes from the layout that was sent, so the app can name it as its list does.
static QVariantList keptWithStarts(const QVariant &kept, const QVariantList &layout)
{
    QVariantList out;
    for (const QVariant &item : kept.toList()) {
        QVariantMap one = item.toMap();
        for (const QVariant &part : layout) {
            const QVariantMap p = part.toMap();
            if (p.value(QStringLiteral("number")).toInt() == one.value(QStringLiteral("number")).toInt())
                one.insert(QStringLiteral("start"), p.value(QStringLiteral("start")));
        }
        out << one;
    }
    return out;
}

void EngineClient::addWrite(const QString &path, const QString &what, const QString &backup, const QVariantMap &result,
                            const QString &failed)
{
    QVariantMap write{{QStringLiteral("id"), ++m_lastWrite},
                      {QStringLiteral("path"), path},
                      {QStringLiteral("name"), QFileInfo(path).fileName()},
                      {QStringLiteral("what"), what},
                      {QStringLiteral("backup"), result.value(QStringLiteral("backup"), backup)},
                      {QStringLiteral("made"), QDateTime::currentMSecsSinceEpoch()},
                      {QStringLiteral("written"), result.value(QStringLiteral("written"))},
                      {QStringLiteral("reread"), result.value(QStringLiteral("reread"))},
                      {QStringLiteral("undone"), false}};
    if (!failed.isEmpty())
        write.insert(QStringLiteral("failed"), failed);
    m_writes << write;
    while (m_writes.size() > WritesKept)
        m_writes.removeFirst();
    saveWrites();
    emit writesChanged();
}

void EngineClient::writeChanges(const QVariantMap &params, const QString &what, const QJSValue &callback)
{
    const QString path = params.value(QStringLiteral("path")).toString();
    if (!m_engine || m_state != Ready) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("not_ready")},
                              {QStringLiteral("message"), m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem}});
        return;
    }
    // The backup: named after the drive and the time, in a folder only Salvor uses. The
    // engine makes it, and refuses one that's there already.
    const QString folder = backupFolder();
    if (!QDir().mkpath(folder)) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("backup_failed")},
                              {QStringLiteral("message"), tr("Salvor couldn't make its backup folder, %1. Nothing was written.").arg(folder)}});
        return;
    }
    QString name = QFileInfo(path).fileName();
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._ -]")), QStringLiteral("_"));
    if (name.isEmpty())
        name = QStringLiteral("drive");
    const QString stem = folder + QLatin1Char('/') + name + QLatin1Char(' ')
                       + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HHmmss"));
    QString backup = stem + QStringLiteral(".json");
    for (int n = 2; QFileInfo::exists(backup); ++n)
        backup = stem + QStringLiteral(" (%1).json").arg(n);

    QVariantMap sent = params;
    // Which pending entry the write is: the app's, not the engine's.
    const QString pendingKey = sent.take(QStringLiteral("pending")).toString();
    sent.insert(QStringLiteral("backup"), QDir::toNativeSeparators(backup));
    if (!sent.contains(QStringLiteral("drive"))) {
        // What finds the drive again for Undo, when its path has changed.
        const QVariantMap source = listedSource(path);
        QVariantMap drive;
        for (const char *key : {"model", "serial", "size"}) {
            const QString k = QString::fromLatin1(key);
            if (source.contains(k))
                drive.insert(k, source.value(k));
        }
        sent.insert(QStringLiteral("drive"), drive);
    }
    AppLog::write(QStringLiteral("writing %1 to %2 (%3 changes), backup %4")
                      .arg(what, path).arg(params.value(QStringLiteral("changes")).toList().size()).arg(backup));
    const QVariantList layout = params.value(QStringLiteral("layout")).toList();
    m_engine->request(QStringLiteral("commit"), QJsonObject::fromVariantMap(sent),
                      [this, callback, path, what, backup, layout, pendingKey](const QJsonObject &reply) {
        QVariantMap result = reply.value(QStringLiteral("result")).toObject().toVariantMap();
        if (result.contains(QStringLiteral("reread_kept")))
            result.insert(QStringLiteral("reread_kept"), keptWithStarts(result.value(QStringLiteral("reread_kept")), layout));
        const QVariantMap error = reply.value(QStringLiteral("error")).toObject().toVariantMap();
        if (error.isEmpty()) {
            AppLog::write(QStringLiteral("wrote %1 to %2: %3 bytes, re-read %4")
                              .arg(what, path).arg(result.value(QStringLiteral("written")).toLongLong())
                              .arg(result.value(QStringLiteral("reread")).toString()));
            addWrite(path, what, backup, result, {});
            discardPending(pendingKey.isEmpty() ? path : pendingKey);
        } else {
            const QString code = error.value(QStringLiteral("code")).toString();
            AppLog::write(QStringLiteral("writing %1 to %2 failed: %3 %4")
                              .arg(what, path, code, error.value(QStringLiteral("message")).toString()));
            // Part of it may have reached the drive: listed, so Undo can put back the
            // sectors saved before it started.
            if ((code == QStringLiteral("write_failed") || code == QStringLiteral("verify_failed"))
                && QFileInfo::exists(backup))
                addWrite(path, what, backup, result, code);
        }
        answer(callback, result, error);
    });
}

void EngineClient::undoWrite(int id, const QJSValue &callback)
{
    int at = -1;
    for (int i = 0; i < m_writes.size(); ++i) {
        if (m_writes.at(i).toMap().value(QStringLiteral("id")).toInt() == id)
            at = i;
    }
    if (at < 0 || m_writes.at(at).toMap().value(QStringLiteral("undone")).toBool()) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("bad_params")},
                              {QStringLiteral("message"), tr("That write has been undone already.")}});
        return;
    }
    if (!m_engine || m_state != Ready) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("not_ready")},
                              {QStringLiteral("message"), m_problem.isEmpty() ? tr("Salvor's engine is still starting.") : m_problem}});
        return;
    }
    const QVariantMap write = m_writes.at(at).toMap();
    QString path = write.value(QStringLiteral("path")).toString();
    const QString backup = write.value(QStringLiteral("backup")).toString();
    QFile file(backup);
    QJsonObject saved;
    if (file.open(QIODevice::ReadOnly))
        saved = QJsonDocument::fromJson(file.readAll()).object();
    if (saved.value(QStringLiteral("salvor_backup")).toInt() != 1 || !saved.value(QStringLiteral("changes")).isArray()) {
        answer(callback, {}, {{QStringLiteral("code"), QStringLiteral("read_failed")},
                              {QStringLiteral("message"), tr("Salvor couldn't read the backup, %1. Nothing was changed.").arg(backup)}});
        return;
    }
    // The drive by its serial number and size, if its path now names another one (or
    // none). The engine still checks the drive holds what was written before it undoes.
    const QJsonObject drive = saved.value(QStringLiteral("drive")).toObject();
    const QString serial = drive.value(QStringLiteral("serial")).toString();
    if (!serial.isEmpty() && listedSource(path).value(QStringLiteral("serial")).toString() != serial) {
        for (const QVariant &item : std::as_const(m_drives)) {
            const QVariantMap listed = item.toMap();
            if (listed.value(QStringLiteral("serial")).toString() == serial
                && listed.value(QStringLiteral("size")).toLongLong() == drive.value(QStringLiteral("size")).toInteger())
                path = listed.value(QStringLiteral("path")).toString();
        }
    }
    QJsonObject params{{"path", path}, {"changes", saved.value(QStringLiteral("changes"))}};
    if (saved.contains(QStringLiteral("size")))
        params.insert(QStringLiteral("size"), saved.value(QStringLiteral("size")));
    // The table as the system numbered it before the write (older backups have none):
    // what the system is told after undo when a partition on the drive is in use.
    if (saved.value(QStringLiteral("layout_before")).isArray())
        params.insert(QStringLiteral("layout"), saved.value(QStringLiteral("layout_before")));
    const QVariantList layout = saved.value(QStringLiteral("layout_before")).toArray().toVariantList();
    AppLog::write(QStringLiteral("undoing %1 on %2 from %3").arg(write.value(QStringLiteral("what")).toString(), path, backup));
    m_engine->request(QStringLiteral("undo"), params, [this, callback, id, path, layout](const QJsonObject &reply) {
        QVariantMap result = reply.value(QStringLiteral("result")).toObject().toVariantMap();
        const QVariantMap error = reply.value(QStringLiteral("error")).toObject().toVariantMap();
        if (result.contains(QStringLiteral("reread_kept")))
            result.insert(QStringLiteral("reread_kept"), keptWithStarts(result.value(QStringLiteral("reread_kept")), layout));
        if (error.isEmpty()) {
            for (QVariant &item : m_writes) {
                QVariantMap w = item.toMap();
                if (w.value(QStringLiteral("id")).toInt() == id) {
                    w.insert(QStringLiteral("undone"), true);
                    // How the system took the table put back, for the Partitions tab.
                    for (const char *key : {"reread", "reread_message", "reread_kept"}) {
                        const QString k = QString::fromLatin1(key);
                        if (result.contains(k))
                            w.insert(QStringLiteral("undo_") + k, result.value(k));
                    }
                    item = w;
                }
            }
            saveWrites();
            emit writesChanged();
            emit writeUndone(id, path);
        }
        AppLog::write(error.isEmpty() ? QStringLiteral("undone, re-read %1").arg(result.value(QStringLiteral("reread")).toString())
                                      : QStringLiteral("undo failed: %1 %2").arg(error.value(QStringLiteral("code")).toString(),
                                                                                error.value(QStringLiteral("message")).toString()));
        answer(callback, result, error);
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
                       // The newest lines only: a Deeper Search can find thousands.
                       {QStringLiteral("found"), job.found.mid(qMax(0, job.found.size() - 12))},
                       {QStringLiteral("foundCount"), job.found.size()},
                       {QStringLiteral("places"), job.places},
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
    return startJob(QStringLiteral("copy_files"), QStringLiteral("copy"), withDrive(params));
}

int EngineClient::findNtfsDeleted(const QVariantMap &params)
{
    return startJob(QStringLiteral("ntfs_deleted"), QStringLiteral("ntfs-deleted"), withDrive(params));
}

int EngineClient::saveFileList(const QVariantMap &params)
{
    return startJob(QStringLiteral("save_file_list"), QStringLiteral("file-list"), withDrive(params));
}

int EngineClient::searchPartitions(const QVariantMap &params)
{
    return startJob(QStringLiteral("search_partitions"), QStringLiteral("partition-search"), withDrive(params));
}

int EngineClient::stageRepair(const QVariantMap &params)
{
    return startJob(QStringLiteral("stage_repair"), QStringLiteral("repair"), withDrive(params));
}

int EngineClient::createImage(const QVariantMap &params)
{
    return startJob(QStringLiteral("create_image"), QStringLiteral("image"), withDrive(params));
}

int EngineClient::fixVideo(const QVariantMap &params)
{
    return startJob(QStringLiteral("fix_video"), QStringLiteral("fix-video"), params);
}

void EngineClient::controlJob(int id, const QString &action)
{
    Job *job = this->job(id);
    if (!job || job->state != QStringLiteral("running") || !job->engine)
        return;
    job->engine->request(QStringLiteral("job_control"), QJsonObject{{"job", job->engineJob}, {"action", action}}, nullptr);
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
    else if (kind == QStringLiteral("partition-search"))
        AppLog::write(QStringLiteral("partition search of %1, depth %2").arg(path).arg(params.value(QStringLiteral("depth")).toInt()));
    else if (kind == QStringLiteral("repair"))
        AppLog::write(QStringLiteral("staging %1 on %2").arg(params.value(QStringLiteral("action")).toString(), path));
    else if (kind == QStringLiteral("image"))
        AppLog::write(QStringLiteral("imaging %1 into %2%3").arg(path, destination,
                          params.value(QStringLiteral("resume")).toBool() ? QStringLiteral(", carried on") : QString()));
    else if (kind == QStringLiteral("fix-video"))
        AppLog::write(QStringLiteral("fixing the video %1 into %2%3").arg(params.value(QStringLiteral("file")).toString(), destination,
                          params.contains(QStringLiteral("reference"))
                              ? QStringLiteral(", start borrowed from ") + params.value(QStringLiteral("reference")).toString()
                              : QString()));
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
            // A partition search sends the lines found since the last progress.
            job.found << event.value(QStringLiteral("found")).toArray().toVariantList();
            addPlaces(job, event.value(QStringLiteral("found_parts")).toArray());
            job.progress = event.toVariantMap();
            job.progress.remove(QStringLiteral("map"));
            job.progress.remove(QStringLiteral("map_types"));
            job.progress.remove(QStringLiteral("newest"));
            job.progress.remove(QStringLiteral("saved"));
            job.progress.remove(QStringLiteral("found"));
            job.progress.remove(QStringLiteral("found_parts"));
            const QString phase = event.value(QStringLiteral("phase")).toString();
            if (!phase.isEmpty() && (job.phases.isEmpty() || job.phases.constLast() != phase))
                job.phases << phase;
            jobsUpdated();
        } else {
            if (event.value(QStringLiteral("found")).isArray())
                job.found = event.value(QStringLiteral("found")).toArray().toVariantList();
            // The finished search lists every find again: the places start over from it.
            QVariantMap finished = event.toVariantMap();
            if (event.value(QStringLiteral("found_parts")).isArray()) {
                job.places.clear();
                job.placeAt.clear();
                addPlaces(job, event.value(QStringLiteral("found_parts")).toArray());
                finished.remove(QStringLiteral("found_parts"));
            }
            finishJob(job, finished);
        }
        return;
    }
}

// A partition search's finds, grouped by what they are (filesystem, label, size): the
// same partition is often found more than once, at its start and at a backup boot sector.
void EngineClient::addPlaces(Job &job, const QJsonArray &parts)
{
    for (const QJsonValue &value : parts) {
        const QJsonObject part = value.toObject();
        const QString key = part.value(QStringLiteral("fs")).toString() + u'|'
                          + part.value(QStringLiteral("label")).toString() + u'|'
                          + QString::number(part.value(QStringLiteral("size")).toInteger());
        const bool listed = part.value(QStringLiteral("in_table")).toBool();
        if (job.placeAt.contains(key)) {
            QVariantMap place = job.places.at(job.placeAt.value(key)).toMap();
            place.insert(QStringLiteral("hits"), place.value(QStringLiteral("hits")).toInt() + 1);
            if (listed)
                place.insert(QStringLiteral("in_table"), true);
            job.places[job.placeAt.value(key)] = place;
        } else {
            job.placeAt.insert(key, job.places.size());
            job.places << QVariantMap{{QStringLiteral("fs"), part.value(QStringLiteral("fs")).toString()},
                                      {QStringLiteral("fs_name"), part.value(QStringLiteral("fs_name")).toString()},
                                      {QStringLiteral("label"), part.value(QStringLiteral("label")).toString()},
                                      {QStringLiteral("size"), part.value(QStringLiteral("size")).toDouble()},
                                      {QStringLiteral("start"), part.value(QStringLiteral("start")).toDouble()},
                                      {QStringLiteral("hits"), 1},
                                      {QStringLiteral("in_table"), listed}};
        }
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
