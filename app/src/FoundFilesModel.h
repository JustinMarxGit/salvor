// SPDX-License-Identifier: GPL-3.0-or-later
// The files a search found (found.jsonl, docs/protocol.md) as the found-files list
// shows them: filtered by kind and name, sorted, with the files chosen to save and the
// names they'll be saved under. It reads the list again as the search adds to it, and
// what has been saved from saved.jsonl, which the engine writes beside it. The files
// chosen and their new names are kept beside the list too (choices.json), so they're
// still there when the person comes back to the search.
#pragma once

#include <QAbstractListModel>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class FoundFilesModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    // found.jsonl. Setting it reads the list from the start.
    Q_PROPERTY(QString catalogue READ catalogue WRITE setCatalogue NOTIFY catalogueChanged)
    // Engine.formats (each with its categories) and Theme.savedTypes: each file's kind.
    Q_PROPERTY(QVariantList formats READ formats WRITE setFormats NOTIFY kindsChanged)
    Q_PROPERTY(QVariantMap savedTypes READ savedTypes WRITE setSavedTypes NOTIFY kindsChanged)
    // Which kind a file counts as when it could be more than one, first first: the
    // guide puts the kinds someone asked for first. Kinds left out follow in the usual
    // order (photos, video, audio, documents).
    Q_PROPERTY(QStringList kindOrder READ kindOrder WRITE setKindOrder NOTIFY kindsChanged)
    // Only files of one kind: photos, video, audio, documents or other; empty for all.
    Q_PROPERTY(QString kind READ kind WRITE setKind NOTIFY viewChanged)
    // Only files whose name has this in it, in any case.
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY viewChanged)
    // found (the order they were found in), name, size (biggest first), date (newest
    // first) or type.
    Q_PROPERTY(QString sort READ sort WRITE setSort NOTIFY viewChanged)
    Q_PROPERTY(int count READ count NOTIFY countsChanged)
    Q_PROPERTY(int total READ total NOTIFY countsChanged)
    Q_PROPERTY(double totalBytes READ totalBytes NOTIFY countsChanged)
    // Files in the list by kind: {photos, video, audio, documents, other}.
    Q_PROPERTY(QVariantMap kindCounts READ kindCounts NOTIFY countsChanged)
    Q_PROPERTY(int chosenCount READ chosenCount NOTIFY chosenChanged)
    Q_PROPERTY(double chosenBytes READ chosenBytes NOTIFY chosenChanged)
    // Every file shown is chosen (and some are shown).
    Q_PROPERTY(bool allShownChosen READ allShownChosen NOTIFY chosenChanged)
    Q_PROPERTY(int savedCount READ savedCount NOTIFY chosenChanged)

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,       // the name it will be saved under
        StemRole,       // that name without its extension
        ExtRole,        // its extension, as found: jpg
        FoundNameRole,  // PhotoRec's name: f0002048.jpg
        RenamedRole,
        SizeRole,
        DateRole,       // the date inside the file, or undefined
        KindRole,
        ChosenRole,
        BrokenRole,     // kept by "Keep partly recovered files"
        PreviewRole,    // a file URL of its thumbnail, or empty
        SavedAsRole,    // the name it was last saved under, or empty
        DamagedRole,    // the drive couldn't read all of it when it was saved
        SavedInRole,    // the folder it was last saved in, or empty
        RebuiltRole,    // put back together from pieces (deep_scan's rebuild): how, or an empty map
    };
    Q_ENUM(Role)

    static const QStringList kinds;

    explicit FoundFilesModel(QObject *parent = nullptr);
    ~FoundFilesModel() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString catalogue() const { return m_catalogue; }
    void setCatalogue(const QString &catalogue);
    QVariantList formats() const { return m_formats; }
    void setFormats(const QVariantList &formats);
    QVariantMap savedTypes() const { return m_savedTypes; }
    void setSavedTypes(const QVariantMap &types);
    QStringList kindOrder() const { return m_kindOrder; }
    void setKindOrder(const QStringList &order);
    QString kind() const { return m_kind; }
    void setKind(const QString &kind);
    QString search() const { return m_search; }
    void setSearch(const QString &search);
    QString sort() const { return m_sort; }
    void setSort(const QString &sort);
    int count() const { return int(m_shown.size()); }
    int total() const { return int(m_all.size()) - m_replacedCount; }
    double totalBytes() const { return m_totalBytes; }
    QVariantMap kindCounts() const;
    int chosenCount() const { return m_chosenCount; }
    double chosenBytes() const { return m_chosenBytes; }
    bool allShownChosen() const;
    int savedCount() const { return m_savedCount; }

    // Reads the lines the search has added since the last read, and the files saved.
    Q_INVOKABLE void refresh();
    // The row a file is shown in, by its id; -1 when it isn't shown.
    Q_INVOKABLE int rowOfId(int id) const;
    Q_INVOKABLE void setChosen(int row, bool chosen);
    // Chooses, or unchooses, every file shown.
    Q_INVOKABLE void chooseShown(bool chosen);
    Q_INVOKABLE void chooseNone();
    // The name a file is saved under, from the part before its extension; empty puts
    // back the name it was found with. Returns why a name won't do, or empty.
    Q_INVOKABLE QString rename(int row, const QString &stem);
    // Why a file can't have this name on Linux or Windows, or empty: the engine's own
    // rules (recover_found).
    Q_INVOKABLE static QString nameProblem(const QString &name);
    // The chosen files for recover_found: [{id, name}], name only when renamed.
    Q_INVOKABLE QVariantList chosenFiles() const;
    // After recover_found: its saved list ([{id, name, damaged}]) and the folder they
    // went to (saved.jsonl's lines give their own). Those files are marked and no
    // longer chosen.
    Q_INVOKABLE void markSaved(const QVariantList &saved, const QString &folder = QString());
    // Writes choices.json now rather than in a moment.
    Q_INVOKABLE void saveChoices();
    // A row as a map with the roles' names, for the preview.
    Q_INVOKABLE QVariantMap file(int row) const;

signals:
    void catalogueChanged();
    void kindsChanged();
    void viewChanged();
    void countsChanged();
    void chosenChanged();

private:
    struct Entry
    {
        quint32 id = 0;
        QString name;     // as found
        QString ext;      // the part after the last dot, as found
        QString stem;     // the name chosen, without the extension; empty: as found
        QString preview;  // its thumbnail, from the search folder
        QString savedAs;
        QString savedIn;
        qint64 size = 0;
        qint64 time = 0;  // seconds since the epoch, 0 when unknown
        int format = -1;
        int kind = 0;     // in kinds
        bool chosen = false;
        bool broken = false;
        bool damaged = false;
        QVariantMap rebuilt;  // empty unless the scan rebuilt it from pieces
        // A file rebuilt from pieces takes the place of PhotoRec's file that starts
        // where it does (its first piece, and whatever followed it): that one isn't
        // shown or counted any more.
        bool replaced = false;
    };

    static QString foundStem(const Entry &entry);
    static QString nameOf(const Entry &entry);
    int kindOf(const Entry &entry) const;
    bool shows(const Entry &entry) const;
    bool before(int a, int b) const;
    void rebuild();
    void reclassify();
    void read(bool fromStart);
    void readFound(QFile &file);
    bool replace(quint32 id);
    void readSaved();
    void mark(const QVariantList &saved, const QString &folder, bool unchoose);
    void loadChoices();
    void choicesChanged();
    QString beside(const QString &name) const;

    QString m_catalogue;
    QString m_folder;
    qint64 m_offset = 0;
    qint64 m_savedOffset = 0;
    // How much of saved.jsonl choices.json had taken in when it was written: files saved
    // up to there and chosen again since stay chosen.
    qint64 m_choicesSaw = 0;
    // From choices.json, for files not read yet.
    QSet<quint32> m_wantChosen;
    QHash<quint32, QString> m_wantNames;
    bool m_choicesChanged = false;
    QTimer m_writeChoices;
    QList<Entry> m_all;
    QList<int> m_shown;  // indexes into m_all, in the order shown
    QHash<quint32, int> m_byId;
    // Files replaced by ones rebuilt, read before them (never, as the engine writes the
    // list, but a list may be read part way).
    QSet<quint32> m_toReplace;
    int m_replacedCount = 0;
    QVariantList m_formats;
    QHash<int, QStringList> m_categories;  // by format index
    QVariantMap m_savedTypes;
    QStringList m_kindOrder;
    QString m_kind;
    QString m_search;
    QString m_sort = QStringLiteral("found");
    QList<int> m_kindCounts;
    double m_totalBytes = 0;
    int m_chosenCount = 0;
    double m_chosenBytes = 0;
    int m_savedCount = 0;
};
