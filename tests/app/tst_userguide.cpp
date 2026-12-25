// SPDX-License-Identifier: GPL-3.0-or-later
// The user guide (docs/guide, built in under :/guide): every page is built in and reads
// without problems, every link leads to a page, and each tab has its own page.
#include "UserGuide.h"

#include <QDir>
#include <QTest>

class UserGuideTest : public QObject
{
    Q_OBJECT

private slots:
    void everyPageIsBuiltIn()
    {
        // A page added to docs/guide is in the list, so the window shows it.
        const QStringList onDisk = QDir(QStringLiteral(SALVOR_GUIDE_DIR))
                                       .entryList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
        QStringList listed = UserGuide::files();
        listed.sort();
        QCOMPARE(listed, onDisk);
        for (const QString &file : UserGuide::files())
            QVERIFY2(!UserGuide::read(file).isEmpty(), qPrintable(file));
        QCOMPARE(UserGuide::files().first(), QStringLiteral("README.md"));
        QVERIFY(UserGuide::read(QStringLiteral("../CMakeLists.txt")).isEmpty());
    }

    void pagesRead_data()
    {
        QTest::addColumn<QString>("file");
        for (const QString &file : UserGuide::files())
            QTest::newRow(qPrintable(file)) << file;
    }
    void pagesRead()
    {
        QFETCH(QString, file);
        QStringList problems, links;
        const QVariantList blocks = UserGuide::parse(UserGuide::read(file), QStringLiteral("Mono"), QString(), &problems, &links);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
        QVERIFY(blocks.size() > 5);
        // One title, first.
        QCOMPARE(blocks.first().toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("h1"));
        int titles = 0;
        for (const QVariant &b : blocks)
            titles += b.toMap().value(QStringLiteral("kind")).toString() == QLatin1String("h1");
        QCOMPARE(titles, 1);
        for (const QString &link : std::as_const(links)) {
            QVERIFY2(UserGuide::files().contains(link) || link.startsWith(QLatin1String("https://")),
                     qPrintable(file + QStringLiteral(" links to ") + link));
        }
    }

    void frontPageListsEveryPage()
    {
        QStringList links;
        UserGuide::parse(UserGuide::read(QStringLiteral("README.md")), QString(), QString(), nullptr, &links);
        for (const QString &file : UserGuide::files().mid(1))
            QVERIFY2(links.contains(file), qPrintable(file));
    }

    void titles()
    {
        UserGuide guide;
        const QVariantList pages = guide.pages();
        QCOMPARE(pages.size(), UserGuide::files().size());
        QCOMPARE(pages.first().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("Start here"));
        const QVariantMap deep = pages.at(UserGuide::files().indexOf(QStringLiteral("deep-scan.md"))).toMap();
        QCOMPARE(deep.value(QStringLiteral("title")).toString(), QStringLiteral("Deep scan"));
        QCOMPARE(deep.value(QStringLiteral("group")).toString(), QStringLiteral("tabs"));
        QCOMPARE(pages.at(1).toMap().value(QStringLiteral("group")).toString(), QStringLiteral("start"));
        QCOMPARE(pages.last().toMap().value(QStringLiteral("group")).toString(), QStringLiteral("more"));
    }

    void pageForWhereYouAre()
    {
        // Theme.tabs' ids, each with its page.
        for (const char *tab : {"overview", "partitions", "files", "deep-scan", "repair", "create-image", "disk-tools"})
            QCOMPARE(UserGuide::pageFor(QStringLiteral("source"), QLatin1String(tab)), QLatin1String(tab) + QStringLiteral(".md"));
        QCOMPARE(UserGuide::pageFor(QStringLiteral("guide"), QStringLiteral("overview")), QStringLiteral("guided-recovery.md"));
        QCOMPARE(UserGuide::pageFor(QStringLiteral("pick"), QStringLiteral("files")), QStringLiteral("README.md"));
        QCOMPARE(UserGuide::pageFor(QStringLiteral("source"), QStringLiteral("nothing")), QStringLiteral("README.md"));
    }

    void inlineMarks()
    {
        QStringList problems, links;
        const QString text = QStringLiteral("Press **Write** for `x<y & \\z` in [Files](files.md), \\* and a_b.");
        QCOMPARE(UserGuide::styled(text, QStringLiteral("IBM Plex Mono"), QStringLiteral("#A9430B"), &problems, &links),
                 QStringLiteral("Press <span style=\"font-weight:600\">Write</span> for <span style=\"font-family:'IBM Plex Mono'\">x&lt;y&nbsp;&amp;&nbsp;\\z</span> in "
                                "<a href=\"files.md\" style=\"color:#A9430B\">Files</a>, * and a_b."));
        QCOMPARE(UserGuide::plain(text), QStringLiteral("Press Write for x<y & \\z in Files, * and a_b."));
        QVERIFY(problems.isEmpty());
        QCOMPARE(links, QStringList{QStringLiteral("files.md")});
        // Bold and code inside a link's words.
        QCOMPARE(UserGuide::styled(QStringLiteral("[**Repair** `sdb1`](repair.md)"), QStringLiteral("M")),
                 QStringLiteral("<a href=\"repair.md\"><span style=\"font-weight:600\">Repair</span> <span style=\"font-family:'M'\">sdb1</span></a>"));
        // A long command still breaks at its spaces.
        QCOMPARE(UserGuide::styled(QStringLiteral("`photorec /log /d FOLDER/recup /cmd DRIVE search`"), QStringLiteral("M")),
                 QStringLiteral("<span style=\"font-family:'M'\">photorec /log /d FOLDER/recup /cmd DRIVE search</span>"));
    }

    void blocks()
    {
        const QVariantList b = UserGuide::parse(QStringLiteral("# Title\n\nOne **line**.\n\n## Part\n\n- an item\n- another\n\n1. first\n2. second\n\n### Small\r\n"),
                                                QStringLiteral("M"));
        QStringList kinds;
        for (const QVariant &v : b)
            kinds << v.toMap().value(QStringLiteral("kind")).toString();
        QCOMPARE(kinds, (QStringList{"h1", "p", "h2", "li", "li", "ol", "ol", "h3"}));
        QCOMPARE(b.at(1).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("One <span style=\"font-weight:600\">line</span>."));
        QCOMPARE(b.at(1).toMap().value(QStringLiteral("plain")).toString(), QStringLiteral("One line."));
        QCOMPARE(b.at(6).toMap().value(QStringLiteral("number")).toInt(), 2);
        QCOMPARE(b.at(7).toMap().value(QStringLiteral("plain")).toString(), QStringLiteral("Small"));
        QVERIFY(!b.at(1).toMap().contains(QStringLiteral("links")));
    }

    // A block's links, for Return and screen readers: target and plain label, in order,
    // not counting brackets that are escaped or in code.
    void links()
    {
        const QVariantList links = UserGuide::linksOf(QStringLiteral(
            "See [**Deep scan**](deep-scan.md), `[not](x.md)`, \\[no\\] and [the site](https://example.org)."));
        QCOMPARE(links.size(), 2);
        QCOMPARE(links.at(0).toMap().value(QStringLiteral("target")).toString(), QStringLiteral("deep-scan.md"));
        QCOMPARE(links.at(0).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Deep scan"));
        QCOMPARE(links.at(1).toMap().value(QStringLiteral("target")).toString(), QStringLiteral("https://example.org"));
        QCOMPARE(links.at(1).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("the site"));
        const QVariantList b = UserGuide::parse(QStringLiteral("- [Files](files.md): browse"), QStringLiteral("M"));
        QCOMPARE(b.first().toMap().value(QStringLiteral("links")).toList().size(), 1);
    }

    void problemsFound_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::newRow("emphasis") << QStringLiteral("A *word*.");
        QTest::newRow("table") << QStringLiteral("| a | b |");
        QTest::newRow("quote") << QStringLiteral("> said");
        QTest::newRow("fence") << QStringLiteral("```");
        QTest::newRow("image") << QStringLiteral("![a](b.png)");
        QTest::newRow("html") << QStringLiteral("A <b>word</b>.");
        QTest::newRow("open bold") << QStringLiteral("A **word.");
        QTest::newRow("open code") << QStringLiteral("A `word.");
        QTest::newRow("two lines") << QStringLiteral("One paragraph\nover two lines.");
        QTest::newRow("indented") << QStringLiteral("    code");
        QTest::newRow("star item") << QStringLiteral("* item");
        QTest::newRow("h4") << QStringLiteral("#### Deep");
    }
    void problemsFound()
    {
        QFETCH(QString, markdown);
        QStringList problems;
        UserGuide::parse(markdown, QStringLiteral("M"), QString(), &problems);
        QVERIFY2(!problems.isEmpty(), qPrintable(markdown));
    }
};

QTEST_GUILESS_MAIN(UserGuideTest)
#include "tst_userguide.moc"
