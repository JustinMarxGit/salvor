// SPDX-License-Identifier: GPL-3.0-or-later
// One running salvor-engine and the JSON Lines conversation with it (docs/protocol.md).
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

class QIODevice;
class QProcess;
class QLocalServer;
class QLocalSocket;
class QWinEventNotifier;

class EngineConnection : public QObject
{
    Q_OBJECT
public:
    // Plain: started as the user. Elevated: through pkexec (Linux) or UAC (Windows).
    enum class Mode { Plain, Elevated };
    using Callback = std::function<void(const QJsonObject &reply)>;

    EngineConnection(Mode mode, QString enginePath, QObject *parent = nullptr);
    ~EngineConnection() override;

    Mode mode() const { return m_mode; }
    // The one-time token hello must carry (elevated Windows broker only).
    QString token() const { return m_token; }

    void start();
    void request(const QString &method, const QJsonObject &params, Callback callback);
    // Asks the engine to exit, and makes sure it does.
    void stop();

signals:
    void connected();
    // The engine couldn't start, the user declined, or it exited.
    void failed(int code, const QString &message);
    // Something TestDisk would have shown in a window ("message" event).
    void message(const QString &text);
    // job_progress or job_finished (docs/protocol.md, "Jobs").
    void jobEvent(const QJsonObject &event);
    // A log line, with the program that wrote it: testdisk, photorec or salvor.
    void logLine(const QString &tool, const QString &level, const QString &text);

private:
    void attach(QIODevice *io);
    void readLines();
    void readErrors(bool finished);
    QString exitProblem(int code) const;
    void handleEvent(const QJsonObject &event);
    void fail(int code, const QString &message);
    void startProcess(const QString &program, const QStringList &arguments);
#ifdef Q_OS_WIN
    void startElevatedWindows();
    void acceptElevated(QLocalSocket *socket);
#endif

    Mode m_mode;
    QString m_enginePath;
    QString m_token;
    QProcess *m_process = nullptr;
    QIODevice *m_io = nullptr;
    QLocalServer *m_server = nullptr;
#ifdef Q_OS_WIN
    void *m_elevatedProcess = nullptr;  // HANDLE
    QWinEventNotifier *m_exitNotifier = nullptr;
    // A connection that arrived before UAC said which process it started.
    QLocalSocket *m_early = nullptr;
#endif
    QByteArray m_buffer;
    // What the process wrote to stderr: pkexec's own errors, and the reason a program
    // couldn't start at all, are only there. The first lines go to the log too.
    QByteArray m_errorBuffer;
    QStringList m_errors;
    int m_errorCount = 0;
    QHash<qint64, Callback> m_pending;
    qint64 m_nextId = 1;
    bool m_failed = false;
    bool m_stopping = false;
};
