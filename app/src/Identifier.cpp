// SPDX-License-Identifier: GPL-3.0-or-later
#include "Identifier.h"

#include "AppLog.h"
#include "EngineClient.h"

#include <QCollator>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

// How often new results reach the list while a run goes on.
constexpr int kFlushMs = 150;
// stderr kept for the message when a run fails.
constexpr qsizetype kMaxErrors = 16 * 1024;

QString plain(const QString &path)
{
    return QDir::fromNativeSeparators(path);
}

// Writes or removes the person's own signatures where fidentify looks for them: in
// HOME as .photorec.sig, and on Windows in USERPROFILE as photorec.sig. Returns the
// folder, which the run uses as HOME, USERPROFILE and its working folder.
QString signaturesFolder(const QString &signatures)
{
    const QString folder = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                               .filePath(QStringLiteral("identify"));
    QDir().mkpath(folder);
    for (const QString &name : {QStringLiteral(".photorec.sig"), QStringLiteral("photorec.sig")}) {
        const QString path = QDir(folder).filePath(name);
        if (signatures.trimmed().isEmpty()) {
            QFile::remove(path);
            continue;
        }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(signatures.toUtf8()) < 0 || !file.commit())
            AppLog::write(QStringLiteral("couldn't write your own signatures for Identify files to %1").arg(path));
    }
    return folder;
}

} // namespace

Identifier::Identifier(QObject *parent) : QAbstractListModel(parent)
{
    m_flush.setInterval(kFlushMs);
    connect(&m_flush, &QTimer::timeout, this, &Identifier::flush);
}

Identifier::~Identifier()
{
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
}

int Identifier::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_shown.size());
}

QVariant Identifier::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_shown.size())
        return {};
    const Row &row = m_rows.at(m_shown.at(index.row()));
    switch (role) {
    case PathRole: return row.path;
    case Qt::DisplayRole:
    case NameRole: return row.name;
    case ExtensionRole: return row.extension;
    case DescriptionRole: return row.description;
    case StateRole: return row.state;
    case SizeRole: return double(row.size);
    case FileSizeRole: return double(row.fileSize);
    case TimeRole: return row.time;
    default: return {};
    }
}

QHash<int, QByteArray> Identifier::roleNames() const
{
    return {{PathRole, "path"}, {NameRole, "name"}, {ExtensionRole, "extension"},
            {DescriptionRole, "description"}, {StateRole, "verdict"}, {SizeRole, "size"},
            {FileSizeRole, "fileSize"}, {TimeRole, "time"}};
}

void Identifier::setFilter(const QString &filter)
{
    if (filter == m_filter)
        return;
    m_filter = filter;
    rebuildShown();
    emit filterChanged();
}

QStringList Identifier::arguments(const QStringList &paths, bool check, bool time, const QStringList &extensions)
{
    QStringList args{QStringLiteral("fidentify"), QStringLiteral("--json")};
    if (check)
        args << QStringLiteral("--check");
    if (time)
        args << QStringLiteral("--time");
    for (QString extension : extensions) {
        extension = extension.trimmed();
        while (extension.startsWith(u'.') || extension.startsWith(u'+'))
            extension.remove(0, 1);
        if (!extension.isEmpty() && !args.contains(u'+' + extension))
            args << u'+' + extension;
    }
    for (const QString &path : paths)
        args << QDir::toNativeSeparators(path);
    return args;
}

void Identifier::start(const QStringList &paths, bool check, bool time, const QStringList &extensions,
                       const QString &signatures)
{
    if (m_process || paths.isEmpty())
        return;
    beginResetModel();
    m_rows.clear();
    m_shown.clear();
    m_flushed = 0;
    m_unknown = m_broken = m_extra = m_unreadable = 0;
    endResetModel();
    emit countsChanged();

    m_roots.clear();
    for (const QString &path : paths) {
        const QFileInfo info(path);
        m_roots << plain(info.isDir() ? info.absoluteFilePath() : info.absolutePath());
    }
    m_checked = check;
    m_timed = time;
    m_outcome.clear();
    m_error.clear();
    m_stopping = false;
    m_buffer.clear();
    m_errors.clear();
    m_lastArgs = arguments(paths, check, time, extensions);

    const QString folder = signaturesFolder(signatures);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("HOME"), folder);
    env.insert(QStringLiteral("USERPROFILE"), QDir::toNativeSeparators(folder));
    env.remove(QStringLiteral("HOMEPATH"));

    m_process = new QProcess(this);
    m_process->setProgram(EngineClient::enginePath());
    m_process->setArguments(m_lastArgs);
    m_process->setProcessEnvironment(env);
    m_process->setWorkingDirectory(folder);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &Identifier::readLines);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        m_errors += m_process->readAllStandardError();
        if (m_errors.size() > kMaxErrors)
            m_errors = m_errors.right(kMaxErrors);
    });
    connect(m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        readLines();
        if (m_stopping)
            ended(QStringLiteral("stopped"), {});
        else if (status != QProcess::NormalExit)
            ended(QStringLiteral("failed"), tr("fidentify stopped unexpectedly."));
        else if (code != 0)
            ended(QStringLiteral("failed"), QString::fromLocal8Bit(m_errors).trimmed());
        else
            ended(QStringLiteral("finished"), {});
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            ended(QStringLiteral("failed"), tr("Salvor's engine couldn't start: %1").arg(m_process->errorString()));
    });
    AppLog::write(QStringLiteral("identify files: %1").arg(commandLine()));
    m_process->start();
    m_flush.start();
    emit stateChanged();
}

void Identifier::stop()
{
    if (!m_process)
        return;
    m_stopping = true;
    m_process->kill();
}

void Identifier::clear()
{
    if (m_process)
        return;
    beginResetModel();
    m_rows.clear();
    m_shown.clear();
    m_flushed = 0;
    m_unknown = m_broken = m_extra = m_unreadable = 0;
    endResetModel();
    m_outcome.clear();
    m_error.clear();
    emit countsChanged();
    emit stateChanged();
}

void Identifier::readLines()
{
    if (!m_process)
        return;
    m_buffer += m_process->readAllStandardOutput();
    qsizetype end;
    while ((end = m_buffer.indexOf('\n')) >= 0) {
        addRow(m_buffer.left(end));
        m_buffer.remove(0, end + 1);
    }
}

void Identifier::addRow(const QByteArray &line)
{
    if (line.trimmed().isEmpty())
        return;
    const QJsonObject object = QJsonDocument::fromJson(line).object();
    if (object.isEmpty()) {
        AppLog::write(QStringLiteral("identify files: a line that isn't JSON: %1").arg(QString::fromLocal8Bit(line.left(200))));
        return;
    }
    Row row;
    row.path = QDir::toNativeSeparators(object.value(QStringLiteral("file")).toString());
    row.name = relative(row.path);
    row.extension = object.value(QStringLiteral("extension")).toString();
    row.description = object.value(QStringLiteral("description")).toString();
    if (object.contains(QStringLiteral("size"))) {
        row.size = qint64(object.value(QStringLiteral("size")).toDouble());
        row.fileSize = qint64(object.value(QStringLiteral("file_size")).toDouble());
    }
    if (object.contains(QStringLiteral("time")))
        row.time = QDateTime::fromSecsSinceEpoch(qint64(object.value(QStringLiteral("time")).toDouble()));
    if (object.value(QStringLiteral("unreadable")).toBool()) {
        row.state = QStringLiteral("unreadable");
        ++m_unreadable;
    } else if (object.value(QStringLiteral("empty")).toBool()) {
        row.state = QStringLiteral("empty");
        ++m_unknown;
    } else if (row.extension.isEmpty()) {
        row.state = QStringLiteral("unknown");
        ++m_unknown;
    } else if (row.size == 0) {
        row.state = QStringLiteral("broken");
        ++m_broken;
    } else if (row.size > 0 && row.size < row.fileSize) {
        row.state = QStringLiteral("extra");
        ++m_extra;
    } else if (row.size > 0) {
        row.state = QStringLiteral("whole");
    }
    m_rows.append(row);
}

bool Identifier::shows(const Row &row) const
{
    if (m_filter == QStringLiteral("unknown"))
        return row.state == QStringLiteral("unknown") || row.state == QStringLiteral("empty");
    if (m_filter == QStringLiteral("problems"))
        return row.state == QStringLiteral("unknown") || row.state == QStringLiteral("empty")
               || row.state == QStringLiteral("broken") || row.state == QStringLiteral("unreadable");
    return true;
}

void Identifier::flush()
{
    if (m_flushed == m_rows.size())
        return;
    QList<int> added;
    for (qsizetype i = m_flushed; i < m_rows.size(); ++i) {
        if (shows(m_rows.at(i)))
            added.append(int(i));
    }
    m_flushed = m_rows.size();
    if (!added.isEmpty()) {
        beginInsertRows({}, int(m_shown.size()), int(m_shown.size() + added.size() - 1));
        m_shown.append(added);
        endInsertRows();
    }
    emit countsChanged();
}

void Identifier::rebuildShown()
{
    beginResetModel();
    m_shown.clear();
    for (qsizetype i = 0; i < m_flushed; ++i) {
        if (shows(m_rows.at(i)))
            m_shown.append(int(i));
    }
    endResetModel();
}

void Identifier::ended(const QString &outcome, const QString &error)
{
    if (!m_process)
        return;
    m_flush.stop();
    flush();
    // In the order they came (the order folders list them) while it runs; by name
    // once it's done, numbers in names counted as numbers (f2048 before f10240).
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(m_rows.begin(), m_rows.end(),
                     [&collator](const Row &a, const Row &b) { return collator.compare(a.name, b.name) < 0; });
    rebuildShown();
    m_process->deleteLater();
    m_process = nullptr;
    m_outcome = outcome;
    m_error = error;
    AppLog::write(QStringLiteral("identify files %1: %2 files, %3 unknown, %4 broken%5")
                      .arg(outcome).arg(m_rows.size()).arg(m_unknown).arg(m_broken)
                      .arg(error.isEmpty() ? QString() : QStringLiteral(" (") + error + u')'));
    emit stateChanged();
    emit finished();
}

QString Identifier::relative(const QString &path) const
{
    const QString file = plain(path);
    for (const QString &root : m_roots) {
        const QString prefix = root.endsWith(u'/') ? root : root + u'/';
        if (file.startsWith(prefix))
            return QDir::toNativeSeparators(file.mid(prefix.size()));
    }
    return QDir::toNativeSeparators(file);
}

QString Identifier::report() const
{
    QString text;
    for (const Row &row : m_rows) {
        text += row.path + QStringLiteral(": ");
        if (row.state == QStringLiteral("unreadable"))
            text += QStringLiteral("unreadable");
        else if (row.extension.isEmpty())
            text += QStringLiteral("unknown");
        else
            text += row.extension;
        if (row.size >= 0)
            text += QStringLiteral(" file_size=%1").arg(row.size)
                    + (row.size == row.fileSize ? QString() : QStringLiteral(" (of %1)").arg(row.fileSize));
        if (row.time.isValid())
            text += QStringLiteral(" time=") + row.time.toString(Qt::ISODate);
        text += u'\n';
    }
    return text;
}

QString Identifier::commandLine() const
{
    QStringList quoted;
    for (const QString &arg : m_lastArgs)
        quoted << (arg.contains(u' ') || arg.contains(u'"') ? u'"' + QString(arg).replace(u'"', QStringLiteral("\\\"")) + u'"' : arg);
    return QStringLiteral("salvor-engine ") + quoted.join(u' ');
}
