// SPDX-License-Identifier: GPL-3.0-or-later
// Identify files: PhotoRec's fidentify (salvor-engine fidentify --json) on files or
// folders the person picks, with what each one is, by what's inside it. It runs as the
// person, not through the admin engine: it only reads files they can read anyway. The
// results are a list model, filled as the lines come.
#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QElapsedTimer>
#include <QProcess>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class Identifier : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    // Files looked at, and of them: of no known type, broken (--check: the format's end
    // is missing), with more after the format's end, and that couldn't be read.
    Q_PROPERTY(int total READ total NOTIFY countsChanged)
    Q_PROPERTY(int unknown READ unknown NOTIFY countsChanged)
    Q_PROPERTY(int broken READ broken NOTIFY countsChanged)
    Q_PROPERTY(int extra READ extra NOTIFY countsChanged)
    Q_PROPERTY(int unreadable READ unreadable NOTIFY countsChanged)
    // Whether the last run checked whole files (--check) and read dates (--time).
    Q_PROPERTY(bool checked READ checked NOTIFY stateChanged)
    Q_PROPERTY(bool timed READ timed NOTIFY stateChanged)
    // How the last run ended: "", "finished", "stopped" or "failed" (with error).
    Q_PROPERTY(QString outcome READ outcome NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // all, unknown or problems (broken, empty or unreadable): the rows shown.
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)

public:
    enum Role {
        PathRole = Qt::UserRole + 1,
        NameRole,         // the path below the folder chosen
        ExtensionRole,    // "" when no type is known
        DescriptionRole,
        StateRole,        // whole, broken, extra, unknown, empty, unreadable, or "" (not checked)
        SizeRole,         // where the format says it ends (--check), else -1
        FileSizeRole,     // the file's size (--check), else -1
        TimeRole          // the date inside it (--time), or an invalid date
    };
    Q_ENUM(Role)

    explicit Identifier(QObject *parent = nullptr);
    ~Identifier() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool running() const { return m_process != nullptr; }
    int total() const { return int(m_rows.size()); }
    int unknown() const { return m_unknown; }
    int broken() const { return m_broken; }
    int extra() const { return m_extra; }
    int unreadable() const { return m_unreadable; }
    bool checked() const { return m_checked; }
    bool timed() const { return m_timed; }
    QString outcome() const { return m_outcome; }
    QString error() const { return m_error; }
    QString filter() const { return m_filter; }
    void setFilter(const QString &filter);

    // Looks at paths (files and folders; folders with everything in them). extensions
    // keeps to those formats (fidentify's +ext); empty for all. signatures is the
    // person's own photorec.sig text, so their own types are known too.
    Q_INVOKABLE void start(const QStringList &paths, bool check, bool time, const QStringList &extensions,
                           const QString &signatures = {});
    Q_INVOKABLE void stop();
    Q_INVOKABLE void clear();
    // The results as text, a line a file, as fidentify prints them, for copying.
    Q_INVOKABLE QString report() const;
    // The command line for the same check, for someone who wants to run it themselves.
    Q_INVOKABLE QString commandLine() const;

    // salvor-engine fidentify's arguments for a run (for tests).
    static QStringList arguments(const QStringList &paths, bool check, bool time, const QStringList &extensions);

signals:
    void stateChanged();
    void countsChanged();
    void filterChanged();
    void finished();

private:
    struct Row {
        QString path;
        QString name;
        QString extension;
        QString description;
        QString state;
        qint64 size = -1;
        qint64 fileSize = -1;
        QDateTime time;
    };
    void readLines();
    void addRow(const QByteArray &line);
    void flush();
    void rebuildShown();
    bool shows(const Row &row) const;
    void ended(const QString &outcome, const QString &error);
    QString relative(const QString &path) const;

    QProcess *m_process = nullptr;
    QByteArray m_buffer;
    QByteArray m_errors;
    QTimer m_flush;
    QList<Row> m_rows;
    QList<int> m_shown;    // indexes into m_rows
    qsizetype m_flushed = 0;  // rows already in m_shown's reckoning
    QStringList m_roots;   // folders the names are given below
    QStringList m_lastArgs;
    int m_unknown = 0;
    int m_broken = 0;
    int m_extra = 0;
    int m_unreadable = 0;
    bool m_checked = false;
    bool m_timed = false;
    bool m_stopping = false;
    QString m_outcome;
    QString m_error;
    QString m_filter = QStringLiteral("all");
};
