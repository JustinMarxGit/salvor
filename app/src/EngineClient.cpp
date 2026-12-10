// SPDX-License-Identifier: GPL-3.0-or-later
#include "EngineClient.h"

#include "AppLog.h"
#include "EngineConnection.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QStandardPaths>

EngineClient::EngineClient(QObject *parent) : QObject(parent)
{
    restart();
}

EngineClient::~EngineClient() = default;

QString EngineClient::enginePath() const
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
    connect(engine, &EngineConnection::failed, this, [this, engine](int, const QString &message) {
        if (engine == m_engine)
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
            // Swap in the elevated engine; the plain one leaves.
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
    });
}

void EngineClient::grantAdmin()
{
    if (m_admin || m_elevating || m_state != Ready)
        return;
    auto *elevated = new EngineConnection(EngineConnection::Mode::Elevated, enginePath(), this);
    m_elevated = elevated;
    m_elevating = true;
    emit elevatingChanged();
    connect(elevated, &EngineConnection::connected, this, [this, elevated] { hello(elevated, true); });
    connect(elevated, &EngineConnection::message, this, &EngineClient::engineMessage);
    connect(elevated, &EngineConnection::failed, this, [this, elevated](int, const QString &message) {
        if (elevated == m_engine) {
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
    m_engine->request(QStringLiteral("open_source"), {{"path", path}}, [this, path](const QJsonObject &reply) {
        const QJsonObject error = reply.value(QStringLiteral("error")).toObject();
        if (!error.isEmpty())
            emit sourceFailed(path, error.value(QStringLiteral("message")).toString());
        else
            emit sourceOpened(path, reply.value(QStringLiteral("result")).toObject().toVariantMap());
    });
}
