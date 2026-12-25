// SPDX-License-Identifier: GPL-3.0-or-later
#include "EngineConnection.h"

#include "AppLog.h"

#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>

#include <utility>

#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

QString randomHex()
{
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toHex());
}

QJsonObject errorReply(const QString &code, const QString &message)
{
    return QJsonObject{{"error", QJsonObject{{"code", code}, {"message", message}}}};
}

} // namespace

EngineConnection::EngineConnection(Mode mode, QString enginePath, QObject *parent)
    : QObject(parent), m_mode(mode), m_enginePath(std::move(enginePath))
{
}

EngineConnection::~EngineConnection()
{
    // Quitting: give the engine a moment to leave cleanly. An elevated engine can't
    // be killed from here, so closing its input (end of file) is what stops it.
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_stopping = true;
        m_process->write("{\"id\":0,\"method\":\"shutdown\"}\n");
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(2000) && m_mode == Mode::Plain)
            m_process->kill();
    }
#ifdef Q_OS_WIN
    if (m_elevatedProcess)
        CloseHandle(static_cast<HANDLE>(m_elevatedProcess));
#endif
}

void EngineConnection::start()
{
#ifdef Q_OS_WIN
    if (m_mode == Mode::Elevated) {
        startElevatedWindows();
        return;
    }
    startProcess(m_enginePath, {QStringLiteral("serve")});
#else
    if (m_mode == Mode::Plain) {
        startProcess(m_enginePath, {QStringLiteral("serve")});
        return;
    }
    const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    if (pkexec.isEmpty()) {
        QTimer::singleShot(0, this, [this] {
            fail(127, tr("Salvor asks for admin access through polkit, and pkexec isn't installed. "
                         "Install polkit, or start Salvor as root."));
        });
        return;
    }
    // Root can't read the user's mount of an AppImage, so pkexec runs the AppImage
    // itself, which starts the engine when given --engine.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    if (!appImage.isEmpty())
        startProcess(pkexec, {appImage, QStringLiteral("--engine"), QStringLiteral("serve")});
    else
        startProcess(pkexec, {m_enginePath, QStringLiteral("serve")});
#endif
}

void EngineConnection::startProcess(const QString &program, const QStringList &arguments)
{
    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] { readErrors(false); });
#ifdef Q_OS_WIN
    m_process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    connect(m_process, &QProcess::started, this, [this] { attach(m_process); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail(-1, tr("Salvor's engine couldn't start: %1").arg(m_process->errorString()));
    });
    connect(m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        readErrors(true);
        if (m_stopping)
            return;
        AppLog::write(status == QProcess::CrashExit ? QStringLiteral("engine process crashed")
                                                    : QStringLiteral("engine process ended, exit code %1").arg(code));
        if (m_mode == Mode::Elevated && code == 126)
            fail(126, tr("Admin access was declined."));
        else if (status == QProcess::CrashExit)
            fail(code, tr("Salvor's engine stopped unexpectedly."));
        else
            fail(code, exitProblem(code));
    });
    AppLog::write(QStringLiteral("starting engine: %1 %2").arg(program, arguments.join(u' ')));
    m_process->start(program, arguments);
}

void EngineConnection::readErrors(bool finished)
{
    constexpr int kLinesKept = 50;
    constexpr qsizetype kLongestLine = 4096;
    if (!m_process)
        return;
    m_errorBuffer += m_process->readAllStandardError();
    for (;;) {
        qsizetype end = m_errorBuffer.indexOf('\n');
        if (end < 0 && (finished || m_errorBuffer.size() > kLongestLine))
            end = m_errorBuffer.size();
        if (end < 0 || m_errorBuffer.isEmpty())
            break;
        const QString line = QString::fromUtf8(m_errorBuffer.left(end)).trimmed();
        m_errorBuffer.remove(0, end + 1);
        if (line.isEmpty())
            continue;
        if (++m_errorCount <= kLinesKept) {
            m_errors.append(line);
            AppLog::write(QStringLiteral("engine stderr: %1").arg(line));
        } else if (m_errorCount == kLinesKept + 1) {
            AppLog::write(QStringLiteral("engine stderr: more lines, not logged"));
        }
    }
}

// Why the engine's process ended, in words. pkexec exits with 127 when it got no
// authorisation, and so does a program that couldn't start at all (a library missing,
// say): what was written to stderr tells them apart.
QString EngineConnection::exitProblem(int code) const
{
    const QString errors = m_errors.join(u'\n');
    if (m_mode == Mode::Elevated && code == 127) {
        if (errors.isEmpty() || errors.contains(QLatin1String("authentication agent"), Qt::CaseInsensitive))
            return tr("Salvor didn't get admin access. If no password prompt appeared, no polkit "
                      "authentication agent is running on this desktop: start one, or run Salvor as root.");
        if (errors.contains(QLatin1String("Not authorized"), Qt::CaseInsensitive))
            return tr("Admin access was refused: this account may not run programs as root.");
        return tr("Salvor's engine couldn't start with admin rights: %1").arg(m_errors.constFirst());
    }
    if (!m_errors.isEmpty())
        return tr("Salvor's engine exited (code %1): %2").arg(code).arg(m_errors.constFirst());
    return tr("Salvor's engine exited (code %1).").arg(code);
}

#ifdef Q_OS_WIN
// The GUI stays unelevated (drag and drop from Explorer and mapped network drives
// keep working); only the engine runs as administrator, connected over a named pipe
// that only this user can open.
void EngineConnection::startElevatedWindows()
{
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    m_server->setMaxPendingConnections(1);
    if (!m_server->listen(QStringLiteral("salvor-") + randomHex())) {
        QTimer::singleShot(0, this, [this] {
            fail(-1, tr("Salvor couldn't open a channel to its engine: %1").arg(m_server->errorString()));
        });
        return;
    }
    m_token = randomHex();
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server->nextPendingConnection()) {
            if (m_elevatedProcess) {
                acceptElevated(socket);
            } else if (!m_early) {
                // ShellExecuteEx can process messages while the UAC prompt is up, so
                // the engine may connect before it returns: check it once it has.
                m_early = socket;
            } else {
                socket->abort();
                socket->deleteLater();
            }
        }
    });

    const std::wstring file = m_enginePath.toStdWString();
    const std::wstring parameters = QStringLiteral("serve --pipe \"%1\" --gui-pid %2 --token %3")
                                        .arg(m_server->fullServerName())
                                        .arg(GetCurrentProcessId())
                                        .arg(m_token)
                                        .toStdWString();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    AppLog::write(QStringLiteral("starting engine with admin rights: %1").arg(m_enginePath));
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        const DWORD error = GetLastError();
        QTimer::singleShot(0, this, [this, error] {
            if (error == ERROR_CANCELLED)
                fail(126, tr("Admin access was declined."));
            else
                fail(-1, tr("Windows couldn't start the engine with admin rights (error %1).").arg(error));
        });
        return;
    }
    m_elevatedProcess = info.hProcess;
    m_exitNotifier = new QWinEventNotifier(info.hProcess, this);
    connect(m_exitNotifier, &QWinEventNotifier::activated, this, [this] {
        m_exitNotifier->setEnabled(false);
        if (!m_stopping)
            fail(-1, tr("Salvor's engine stopped unexpectedly."));
    });
    if (QLocalSocket *early = std::exchange(m_early, nullptr))
        acceptElevated(early);
}

// Only the process UAC just started may be the engine: another program of the same
// user could connect to the pipe too.
void EngineConnection::acceptElevated(QLocalSocket *socket)
{
    ULONG pid = 0;
    if (m_io || !GetNamedPipeClientProcessId(reinterpret_cast<HANDLE>(socket->socketDescriptor()), &pid)
        || pid != GetProcessId(static_cast<HANDLE>(m_elevatedProcess))) {
        AppLog::write(QStringLiteral("refused a connection to the engine pipe from process %1").arg(pid));
        socket->abort();
        socket->deleteLater();
        return;
    }
    m_server->close();
    connect(socket, &QLocalSocket::disconnected, this, [this] {
        if (!m_stopping)
            fail(-1, tr("Salvor's engine stopped unexpectedly."));
    });
    attach(socket);
}
#endif

// Events (docs/protocol.md): TestDisk's log lines and messages. Warnings, errors and
// lines marked keep (a partition search with Dump) always reach the log; the rest only
// with Settings → Logging → Debug detail.
void EngineConnection::handleEvent(const QJsonObject &event)
{
    const QString kind = event.value(QStringLiteral("event")).toString();
    const QString text = event.value(QStringLiteral("text")).toString();
    const QString who = m_mode == Mode::Elevated ? QStringLiteral("engine (admin)") : QStringLiteral("engine");
    if (kind == QStringLiteral("log")) {
        const QString level = event.value(QStringLiteral("level")).toString();
        if (level == QStringLiteral("warning") || level == QStringLiteral("error")
            || event.value(QStringLiteral("keep")).toBool())
            AppLog::write(QStringLiteral("%1 %2: %3").arg(who, level, text));
        else
            AppLog::debug(QStringLiteral("%1: %2").arg(who, text));
        emit logLine(event.value(QStringLiteral("tool")).toString(QStringLiteral("testdisk")), level, text);
    } else if (kind == QStringLiteral("message")) {
        AppLog::write(QStringLiteral("%1 message: %2").arg(who, text));
        emit message(text);
    } else if (kind == QStringLiteral("job_progress")) {
        emit jobEvent(event);
    } else if (kind == QStringLiteral("job_finished")) {
        AppLog::write(QStringLiteral("%1 job %2 finished: %3 %4")
                          .arg(who, QString::number(event.value(QStringLiteral("job")).toInt()),
                               event.value(QStringLiteral("result")).toString(),
                               event.value(QStringLiteral("message")).toString()).trimmed());
        emit jobEvent(event);
    } else {
        AppLog::debug(QStringLiteral("%1 sent an event Salvor doesn't know: %2").arg(who, kind));
    }
}

void EngineConnection::attach(QIODevice *io)
{
    m_io = io;
    connect(io, &QIODevice::readyRead, this, &EngineConnection::readLines);
    emit connected();
}

void EngineConnection::request(const QString &method, const QJsonObject &params, Callback callback)
{
    if (!m_io || m_failed) {
        if (callback)
            callback(errorReply(QStringLiteral("not_connected"), tr("Salvor's engine isn't running.")));
        return;
    }
    const qint64 id = m_nextId++;
    if (callback)
        m_pending.insert(id, std::move(callback));
    const QJsonObject message{{"id", id}, {"method", method}, {"params", params}};
    QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact);
    AppLog::debug(QStringLiteral("→ %1").arg(QString::fromUtf8(line)));
    line += '\n';
    m_io->write(line);
}

void EngineConnection::readLines()
{
    m_buffer += m_io->readAll();
    qsizetype end;
    while ((end = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(end);
        m_buffer.remove(0, end + 1);
        if (line.trimmed().isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) {
            AppLog::write(QStringLiteral("the engine sent a line that isn't JSON"));
            continue;
        }
        const QJsonObject message = doc.object();
        if (message.contains(QStringLiteral("event"))) {
            handleEvent(message);
            continue;
        }
        AppLog::debug(QStringLiteral("← %1").arg(QString::fromUtf8(line.left(2000))));
        const QJsonValue id = message.value(QStringLiteral("id"));
        if (id.isDouble()) {
            if (Callback callback = m_pending.take(id.toInteger()))
                callback(message);
        } else if (message.contains(QStringLiteral("error"))) {
            AppLog::write(QStringLiteral("engine error: %1").arg(QString::fromUtf8(line)));
        }
    }
}

void EngineConnection::fail(int code, const QString &message)
{
    if (m_failed)
        return;
    m_failed = true;
    AppLog::write(QStringLiteral("engine: %1").arg(message));
    const auto pending = std::exchange(m_pending, {});
    for (const Callback &callback : pending)
        callback(errorReply(QStringLiteral("engine_stopped"), message));
    emit failed(code, message);
}

void EngineConnection::stop()
{
    if (m_stopping)
        return;
    m_stopping = true;
    if (m_io && m_io->isOpen()) {
        m_io->write("{\"id\":0,\"method\":\"shutdown\"}\n");
        if (m_process)
            m_process->closeWriteChannel();
    }
    if (m_process && m_mode == Mode::Plain) {
        QProcess *process = m_process;
        QTimer::singleShot(3000, process, [process] {
            if (process->state() != QProcess::NotRunning)
                process->kill();
        });
    }
}
