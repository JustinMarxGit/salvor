// SPDX-License-Identifier: GPL-3.0-or-later
#include "Languages.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QTranslator>
#include <QVariantMap>

#include <memory>
#include <vector>

namespace {

const QString kEnglish = QStringLiteral("en");

// What install() put in, taken out again before the next language goes in.
std::vector<std::unique_ptr<QTranslator>> &installed()
{
    static std::vector<std::unique_ptr<QTranslator>> translators;
    return translators;
}

QString &inUse()
{
    static QString code = kEnglish;
    return code;
}

// Qt's own words in a language, where this copy of Qt has them: in Qt's translations folder,
// or beside the program as windeployqt puts them. "qt" covers Qt's base; the folder picker
// Salvor shows when the desktop has none of its own is in "qtdeclarative".
void installQt(const QString &code)
{
    const QLocale locale(code);
    for (const QString &folder : {QLibraryInfo::path(QLibraryInfo::TranslationsPath),
                                  QCoreApplication::applicationDirPath() + QStringLiteral("/translations")}) {
        bool any = false;
        for (const QString &catalogue : {QStringLiteral("qt"), QStringLiteral("qtdeclarative")}) {
            auto translator = std::make_unique<QTranslator>();
            if (translator->load(locale, catalogue, QStringLiteral("_"), folder)) {
                QCoreApplication::installTranslator(translator.get());
                installed().push_back(std::move(translator));
                any = true;
            }
        }
        if (any)
            return;
    }
}

} // namespace

Languages::Languages(QObject *parent) : QObject(parent) {}

QString Languages::defaultFolder()
{
    return QStringLiteral(":/i18n");
}

QStringList Languages::available(const QString &folder)
{
    static const QRegularExpression name(QStringLiteral("^salvor_([a-z]{2,3}(?:_[A-Z]{2})?)\\.qm$"));
    QStringList codes{kEnglish};
    const QStringList files = QDir(folder).entryList({QStringLiteral("salvor_*.qm")}, QDir::Files, QDir::Name);
    for (const QString &file : files) {
        const QRegularExpressionMatch match = name.match(file);
        if (match.hasMatch() && !codes.contains(match.captured(1)))
            codes.append(match.captured(1));
    }
    return codes;
}

QString Languages::resolve(const QString &choice, const QStringList &wanted, const QStringList &have)
{
    const QStringList asked = choice.isEmpty() ? wanted : QStringList{choice};
    for (QString code : asked) {
        // The system says "pt-BR"; the files say "pt_BR".
        code.replace(QLatin1Char('-'), QLatin1Char('_'));
        if (have.contains(code))
            return code;
        const QString language = code.section(QLatin1Char('_'), 0, 0);
        if (have.contains(language))
            return language;
    }
    return kEnglish;
}

QString Languages::install(const QString &choice, const QString &folder)
{
    for (const auto &translator : installed())
        QCoreApplication::removeTranslator(translator.get());
    installed().clear();

    const QString code = resolve(choice, QLocale::system().uiLanguages(), available(folder));
    // The last one put in is asked first, so the chosen language goes in after English.
    QStringList files{kEnglish};
    if (code != kEnglish)
        files.append(code);
    for (const QString &file : files) {
        auto translator = std::make_unique<QTranslator>();
        if (translator->load(QStringLiteral("salvor_%1.qm").arg(file), folder)) {
            QCoreApplication::installTranslator(translator.get());
            installed().push_back(std::move(translator));
        }
    }
    if (code != kEnglish)
        installQt(code);
    inUse() = code;
    return code;
}

QString Languages::nativeName(const QString &code)
{
    // Qt names plain English "American English", after the region it assumes.
    if (code == kEnglish)
        return QStringLiteral("English");
    const QLocale locale(code);
    QString name = locale.language() == QLocale::C ? code : locale.nativeLanguageName();
    if (code.contains(QLatin1Char('_')) && !locale.nativeTerritoryName().isEmpty())
        name += QStringLiteral(" (%1)").arg(locale.nativeTerritoryName());
    if (!name.isEmpty())
        name[0] = name[0].toUpper();
    return name;
}

QVariantList Languages::options() const
{
    QVariantList list{QVariantMap{{QStringLiteral("value"), QString()},
                                  {QStringLiteral("label"), tr("The system's language")}}};
    for (const QString &code : available())
        list.append(QVariantMap{{QStringLiteral("value"), code}, {QStringLiteral("label"), nativeName(code)}});
    return list;
}

QString Languages::current() const
{
    return inUse();
}

QString Languages::systemName() const
{
    const QStringList wanted = QLocale::system().uiLanguages();
    if (wanted.isEmpty())
        return nativeName(kEnglish);
    QString code = wanted.constFirst();
    code.replace(QLatin1Char('-'), QLatin1Char('_'));
    // The language alone: "English", not "English (South Africa)".
    return nativeName(code.section(QLatin1Char('_'), 0, 0));
}

bool Languages::systemCovered() const
{
    // The system's first language: the ones after it are only what it falls back to.
    const QStringList wanted = QLocale::system().uiLanguages();
    if (wanted.isEmpty())
        return true;
    QString first = wanted.constFirst();
    first.replace(QLatin1Char('-'), QLatin1Char('_'));
    const QString code = resolve(QString(), {first}, available());
    return code.section(QLatin1Char('_'), 0, 0) == first.section(QLatin1Char('_'), 0, 0);
}

void Languages::use(const QString &choice)
{
    install(choice);
    if (QQmlEngine *engine = qmlEngine(this))
        engine->retranslate();
    emit changed();
}
