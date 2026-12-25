// SPDX-License-Identifier: GPL-3.0-or-later
#include "UserGuide.h"

#include <QFile>
#include <QRegularExpression>
#include <QVariantMap>

UserGuide::UserGuide(QObject *parent) : QObject(parent) {}

QStringList UserGuide::files()
{
    return {
        QStringLiteral("README.md"),
        QStringLiteral("guided-recovery.md"),
        QStringLiteral("overview.md"),
        QStringLiteral("partitions.md"),
        QStringLiteral("files.md"),
        QStringLiteral("deep-scan.md"),
        QStringLiteral("repair.md"),
        QStringLiteral("create-image.md"),
        QStringLiteral("disk-tools.md"),
        QStringLiteral("fix-a-video.md"),
        QStringLiteral("settings.md"),
    };
}

QString UserGuide::read(const QString &file, const QString &folder)
{
    if (!files().contains(file))
        return {};
    QFile f(folder + QLatin1Char('/') + file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

QVariantList UserGuide::pages() const
{
    QVariantList out;
    for (const QString &file : files()) {
        QString title;
        const QString text = read(file);
        for (const QString &line : text.split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("# "))) {
                title = plain(line.mid(2).trimmed());
                break;
            }
        }
        // The front page is titled for GitHub ("Salvor user guide"); in the window's list,
        // under "User guide", it's where to begin.
        if (file == QLatin1String("README.md"))
            title = tr("Start here");
        // start: where to begin; tabs: one page per tab, in the tabs' order; more: the rest.
        const qsizetype at = files().indexOf(file);
        const QString group = at < 2 ? QStringLiteral("start") : at < 9 ? QStringLiteral("tabs") : QStringLiteral("more");
        out.append(QVariantMap{{QStringLiteral("file"), file}, {QStringLiteral("title"), title},
                               {QStringLiteral("group"), group}});
    }
    return out;
}

QVariantList UserGuide::blocks(const QString &file, const QString &mono, const QString &link) const
{
    return parse(read(file), mono, link);
}

QString UserGuide::pageFor(const QString &view, const QString &tab)
{
    if (view == QLatin1String("guide"))
        return QStringLiteral("guided-recovery.md");
    if (view == QLatin1String("source")) {
        const QString page = tab + QStringLiteral(".md");
        if (files().contains(page))
            return page;
    }
    return QStringLiteral("README.md");
}

namespace {

QString escaped(QChar c)
{
    switch (c.unicode()) {
    case '&': return QStringLiteral("&amp;");
    case '<': return QStringLiteral("&lt;");
    case '>': return QStringLiteral("&gt;");
    case '"': return QStringLiteral("&quot;");
    default: return QString(c);
    }
}

// Characters a backslash can stand before (CommonMark's ASCII punctuation).
bool escapable(QChar c)
{
    return c.unicode() < 128 && c.isPrint() && !c.isLetterOrNumber() && !c.isSpace();
}

} // namespace

QString UserGuide::styled(const QString &text, const QString &mono, const QString &link,
                          QStringList *problems, QStringList *links)
{
    QString out;
    bool bold = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\\') && i + 1 < text.size() && escapable(text.at(i + 1))) {
            out += escaped(text.at(++i));
        } else if (c == QLatin1Char('`')) {
            const qsizetype end = text.indexOf(QLatin1Char('`'), i + 1);
            if (end < 0) {
                if (problems)
                    problems->append(QStringLiteral("a ` with no closing one"));
                out += escaped(c);
                continue;
            }
            // Short code (a file name, a pattern) stays on one line; a long command still
            // breaks at its spaces, or it would run past the column.
            const bool together = end - i - 1 <= 32;
            QString code;
            for (qsizetype j = i + 1; j < end; ++j)
                code += together && text.at(j) == QLatin1Char(' ') ? QStringLiteral("&nbsp;") : escaped(text.at(j));
            out += QStringLiteral("<span style=\"font-family:'%1'\">%2</span>").arg(mono, code);
            i = end;
        } else if (text.mid(i, 2) == QLatin1String("**")) {
            // SemiBold, the boldest Plex Salvor bundles: <b> asks for 700, which FreeType
            // would fake by thickening SemiBold.
            out += bold ? QStringLiteral("</span>") : QStringLiteral("<span style=\"font-weight:600\">");
            bold = !bold;
            ++i;
        } else if (c == QLatin1Char('*') || c == QLatin1Char('_')) {
            // Single * and _ are emphasis in Markdown, which the pages don't use: written
            // as they are, but reported, so a page doesn't show stray marks.
            if (c == QLatin1Char('*') && problems)
                problems->append(QStringLiteral("a single * (write \\* for a star)"));
            out += escaped(c);
        } else if (c == QLatin1Char('[')) {
            const qsizetype middle = text.indexOf(QLatin1String("]("), i + 1);
            const qsizetype end = middle < 0 ? -1 : text.indexOf(QLatin1Char(')'), middle + 2);
            if (end < 0) {
                if (problems)
                    problems->append(QStringLiteral("a [ that isn't a link (write \\[)"));
                out += escaped(c);
                continue;
            }
            const QString target = text.mid(middle + 2, end - middle - 2);
            if (links)
                links->append(target);
            QString href;
            for (const QChar t : target)
                href += escaped(t);
            // Rich text takes a link's colour from its own style, not from the Text item.
            const QString style = link.isEmpty() ? QString() : QStringLiteral(" style=\"color:%1\"").arg(link);
            out += QStringLiteral("<a href=\"%1\"%2>%3</a>")
                       .arg(href, style, styled(text.mid(i + 1, middle - i - 1), mono, link, problems, links));
            i = end;
        } else if (c == QLatin1Char('<')) {
            if (problems && QRegularExpression(QStringLiteral("^</?[A-Za-z]")).match(text.mid(i, 3)).hasMatch())
                problems->append(QStringLiteral("HTML (%1…)").arg(text.mid(i, 12)));
            out += escaped(c);
        } else {
            out += escaped(c);
        }
    }
    if (bold) {
        if (problems)
            problems->append(QStringLiteral("a ** with no closing one"));
        out += QStringLiteral("</span>");
    }
    return out;
}

QString UserGuide::plain(const QString &text)
{
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\\') && i + 1 < text.size() && escapable(text.at(i + 1))) {
            out += text.at(++i);
        } else if (c == QLatin1Char('`')) {
            const qsizetype end = text.indexOf(QLatin1Char('`'), i + 1);
            if (end < 0) {
                out += c;
                continue;
            }
            out += text.mid(i + 1, end - i - 1);
            i = end;
        } else if (text.mid(i, 2) == QLatin1String("**")) {
            ++i;
        } else if (c == QLatin1Char('[')) {
            const qsizetype middle = text.indexOf(QLatin1String("]("), i + 1);
            const qsizetype end = middle < 0 ? -1 : text.indexOf(QLatin1Char(')'), middle + 2);
            if (end < 0) {
                out += c;
                continue;
            }
            out += plain(text.mid(i + 1, middle - i - 1));
            i = end;
        } else {
            out += c;
        }
    }
    return out;
}

QVariantList UserGuide::linksOf(const QString &text)
{
    QVariantList out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('\\') && i + 1 < text.size() && escapable(text.at(i + 1))) {
            ++i;
        } else if (c == QLatin1Char('`')) {
            const qsizetype end = text.indexOf(QLatin1Char('`'), i + 1);
            if (end >= 0)
                i = end;
        } else if (c == QLatin1Char('[')) {
            const qsizetype middle = text.indexOf(QLatin1String("]("), i + 1);
            const qsizetype end = middle < 0 ? -1 : text.indexOf(QLatin1Char(')'), middle + 2);
            if (end < 0)
                continue;
            out.append(QVariantMap{{QStringLiteral("target"), text.mid(middle + 2, end - middle - 2)},
                                   {QStringLiteral("label"), plain(text.mid(i + 1, middle - i - 1))}});
            i = end;
        }
    }
    return out;
}

QVariantList UserGuide::parse(const QString &markdown, const QString &mono, const QString &link,
                              QStringList *problems, QStringList *links)
{
    static const QRegularExpression heading(QStringLiteral("^(#{1,3}) (.+)$"));
    static const QRegularExpression numbered(QStringLiteral("^(\\d+)\\. (.+)$"));
    QVariantList out;
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    QString previous;
    for (qsizetype n = 0; n < lines.size(); ++n) {
        QString line = lines.at(n);
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        const auto block = [&](const QString &kind, const QString &text, int number = 0) {
            QStringList found;
            QVariantMap b{{QStringLiteral("kind"), kind},
                          {QStringLiteral("text"), styled(text, mono, link, &found, links)},
                          {QStringLiteral("plain"), plain(text)}};
            const QVariantList inside = linksOf(text);
            if (!inside.isEmpty())
                b.insert(QStringLiteral("links"), inside);
            if (number > 0)
                b.insert(QStringLiteral("number"), number);
            out.append(b);
            if (problems) {
                for (const QString &p : std::as_const(found))
                    problems->append(QStringLiteral("line %1: %2").arg(n + 1).arg(p));
            }
        };
        if (line.trimmed().isEmpty()) {
            previous.clear();
            continue;
        }
        // A line that follows another without a blank between would join it in Markdown;
        // the pages keep each paragraph and item on one line.
        const bool item = line.startsWith(QLatin1String("- ")) || numbered.match(line).hasMatch();
        if (!previous.isEmpty() && !item && problems)
            problems->append(QStringLiteral("line %1: a paragraph over more than one line").arg(n + 1));
        previous = line;
        if (const auto m = heading.match(line); m.hasMatch()) {
            block(QStringLiteral("h%1").arg(m.captured(1).size()), m.captured(2).trimmed());
        } else if (line.startsWith(QLatin1String("- "))) {
            block(QStringLiteral("li"), line.mid(2).trimmed());
        } else if (const auto m = numbered.match(line); m.hasMatch()) {
            block(QStringLiteral("ol"), m.captured(2).trimmed(), m.captured(1).toInt());
        } else {
            static const QRegularExpression other(QStringLiteral("^(\\s|#|>|\\||```|~~~|!\\[|\\* |\\+ |---|===)"));
            if (problems && other.match(line).hasMatch())
                problems->append(QStringLiteral("line %1: Markdown the guide window doesn't show (%2)")
                                     .arg(n + 1).arg(line.left(12)));
            block(QStringLiteral("p"), line.trimmed());
        }
    }
    return out;
}
