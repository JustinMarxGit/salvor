// SPDX-License-Identifier: GPL-3.0-or-later
// Small things QML can't do on its own: the clipboard, file URLs, opening the log.
#pragma once

#include <QObject>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class Desktop : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString buildId READ buildId CONSTANT)
    Q_PROPERTY(QString platform READ platform CONSTANT)
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
    // A drive or image named on the command line (salvor card.img), opened at start.
    Q_PROPERTY(QString startupPath READ startupPath CONSTANT)

public:
    explicit Desktop(QObject *parent = nullptr);

    QString version() const;
    QString buildId() const;
    QString platform() const;
    QString qtVersion() const;
    QString startupPath() const;
    // Set by main() from the command line, before QML creates the singleton.
    static void setStartupPath(const QString &path);

    Q_INVOKABLE void copyText(const QString &text) const;
    Q_INVOKABLE QString localPath(const QUrl &url) const;
    Q_INVOKABLE QString fileName(const QString &path) const;
    Q_INVOKABLE void openLog() const;
    Q_INVOKABLE void openLogFolder() const;
    // Development aid for screenshots: SALVOR_DEV_<NAME> from the environment.
    Q_INVOKABLE QString devOption(const QString &name) const;
};
