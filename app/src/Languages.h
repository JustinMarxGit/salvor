// SPDX-License-Identifier: GPL-3.0-or-later
// The language Salvor's window speaks (Settings → General → Language). Translations are
// built into the program as :/i18n/salvor_<code>.qm. English has one too: it holds the
// English forms of the words that change with a number, "1 file" and "2 files"
// (docs/translating.md).
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class Languages : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // [{ value, label }]: the system's language first (value ""), then each language
    // there's a translation for, named in that language.
    Q_PROPERTY(QVariantList options READ options NOTIFY changed)
    // The language in use, as a code ("en", "pt_BR").
    Q_PROPERTY(QString current READ current NOTIFY changed)
    // The system's own language, named in that language, and whether Salvor has it.
    Q_PROPERTY(QString systemName READ systemName CONSTANT)
    Q_PROPERTY(bool systemCovered READ systemCovered CONSTANT)

public:
    explicit Languages(QObject *parent = nullptr);

    static QString defaultFolder();
    // The codes there are translations for in a folder, English first.
    static QStringList available(const QString &folder = defaultFolder());
    // The code to use: for a choice, that language; for "" (the system's language), the
    // first of the wanted languages there's a translation for, matched with its region
    // ("pt_BR") and then without it ("pt"). English when nothing matches.
    static QString resolve(const QString &choice, const QStringList &wanted, const QStringList &have);
    // Puts a choice's translations into the application, in place of any put in before,
    // and returns the code in use. English's file always goes in first, so a translation
    // that hasn't caught up yet shows English where it has nothing.
    static QString install(const QString &choice, const QString &folder = defaultFolder());
    // A language's name in that language: "English", "Deutsch", "Português (Brasil)".
    static QString nativeName(const QString &code);

    QVariantList options() const;
    QString current() const;
    QString systemName() const;
    bool systemCovered() const;
    // Changes the language now: the window's words follow at once.
    Q_INVOKABLE void use(const QString &choice);

signals:
    void changed();
};
