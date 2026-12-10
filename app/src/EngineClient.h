// SPDX-License-Identifier: GPL-3.0-or-later
// The app's side of salvor-engine: starts it, asks for admin access when the user
// wants it, and turns replies into properties and signals for QML.
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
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

    Q_INVOKABLE void restart();
    Q_INVOKABLE void refreshSources();
    // Answers with sourceOpened or sourceFailed.
    Q_INVOKABLE void openSource(const QString &path);
    Q_INVOKABLE void grantAdmin();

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

private:
    QString enginePath() const;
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
};
