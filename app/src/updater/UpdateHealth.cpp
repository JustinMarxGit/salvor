// SPDX-License-Identifier: GPL-3.0-or-later
#include "UpdateHealth.h"

#include "AppLog.h"

#include <QLocalSocket>

namespace {
constexpr int kConnectMs = 5000;
}

UpdateHealth::UpdateHealth(const QString &pipe, const QString &version, QObject *parent)
    : QObject(parent), m_socket(new QLocalSocket(this))
{
    m_socket->connectToServer(pipe);
    if (!m_socket->waitForConnected(kConnectMs)) {
        AppLog::write(QStringLiteral("update: couldn't reach the copy that started this one (%1)")
                          .arg(m_socket->errorString()));
        return;
    }
    send("hello " + version.toUtf8());
}

void UpdateHealth::windowShown()
{
    m_window = true;
    reportIfHealthy();
}

void UpdateHealth::engineReady()
{
    m_engine = true;
    reportIfHealthy();
}

void UpdateHealth::engineFailed(const QString &why)
{
    if (m_done)
        return;
    m_done = true;
    // One line: the reason can't break the protocol.
    send("unhealthy engine: " + QString(why).replace(QLatin1Char('\n'), QLatin1Char(' ')).toUtf8());
}

void UpdateHealth::reportIfHealthy()
{
    if (m_done || !m_window || !m_engine)
        return;
    m_done = true;
    AppLog::write(QStringLiteral("update: this version started properly"));
    send("healthy");
}

void UpdateHealth::send(const QByteArray &line)
{
    if (m_socket->state() != QLocalSocket::ConnectedState)
        return;
    m_socket->write(line + '\n');
    m_socket->flush();
}
