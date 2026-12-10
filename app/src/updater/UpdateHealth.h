// SPDX-License-Identifier: GPL-3.0-or-later
// The new version's side of an update. The copy that installed it (the old app, or
// the Windows launcher) starts it with --update-pipe <name> and waits. The new
// version connects at once and says, one line each:
//   hello <version>
//   healthy             its window has drawn and its engine has answered
//   unhealthy <why>     something it needs didn't work
// Anything else, or silence, and the old version is put back (docs/updates.md).
#pragma once

#include <QObject>

class QLocalSocket;

class UpdateHealth : public QObject
{
    Q_OBJECT

public:
    UpdateHealth(const QString &pipe, const QString &version, QObject *parent = nullptr);

    void windowShown();
    void engineReady();
    void engineFailed(const QString &why);

private:
    void send(const QByteArray &line);
    void reportIfHealthy();

    QLocalSocket *m_socket = nullptr;
    bool m_window = false;
    bool m_engine = false;
    bool m_done = false;
};
