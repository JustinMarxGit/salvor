// SPDX-License-Identifier: GPL-3.0-or-later
// Help → User guide: the pages of docs/guide, built into the app as resources (:/guide),
// split into blocks the window draws in Salvor's own type (UserGuideDialog.qml).
//
// The pages use a small part of Markdown, and only that part is read: # ## ### headings,
// paragraphs on one line, "- " and "1. " list items, **bold**, `code`, [links](page.md)
// and backslash escapes. Anything else is reported as a problem (tests/app/tst_userguide).
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class UserGuide : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // In reading order: each {file, title, group: start | tabs | more}.
    Q_PROPERTY(QVariantList pages READ pages CONSTANT)

public:
    explicit UserGuide(QObject *parent = nullptr);

    static QString defaultFolder() { return QStringLiteral(":/guide"); }
    // The pages in reading order, README.md first.
    static QStringList files();
    // A page's text, "" when there is none.
    static QString read(const QString &file, const QString &folder = defaultFolder());

    QVariantList pages() const;

    // A page as blocks, each {kind: h1 | h2 | h3 | p | li | ol, number (ol), text (Qt's
    // rich text: code in the given monospaced font, links in the given colour), plain (for
    // screen readers)}.
    Q_INVOKABLE QVariantList blocks(const QString &file, const QString &mono, const QString &link) const;
    // The page that explains where the window is: view is Main.qml's ("guide", "source"…),
    // tab the tab on show; README.md otherwise.
    Q_INVOKABLE static QString pageFor(const QString &view, const QString &tab);

    // problems: what isn't in the part of Markdown read here; links: every link target.
    static QVariantList parse(const QString &markdown, const QString &mono, const QString &link = QString(),
                              QStringList *problems = nullptr, QStringList *links = nullptr);
    static QString styled(const QString &text, const QString &mono, const QString &link = QString(),
                          QStringList *problems = nullptr, QStringList *links = nullptr);
    static QString plain(const QString &text);
    // The links in a line of Markdown, in order: [{target, label}], the label as plain text.
    static QVariantList linksOf(const QString &text);
};
