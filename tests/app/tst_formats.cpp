// SPDX-License-Identifier: GPL-3.0-or-later
// Deep scan → File types: every format salvor-engine lists finds its categories in the
// catalog built into the app (resources/format-categories.json), by extension and
// description, the way the app looks them up.
#include "FormatCatalog.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QtTest>

class FormatsTest : public QObject
{
    Q_OBJECT

    static QByteArray catalog()
    {
        QFile file(QStringLiteral(SALVOR_FORMAT_CATALOG));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private slots:
    void categoriesAreListed()
    {
        const QVariantList categories = FormatCatalog::categories(catalog());
        QCOMPARE(categories.size(), 16);
        QCOMPARE(categories.first().toMap().value(QStringLiteral("id")).toString(), QStringLiteral("photos"));
    }

    void formatsFindTheirCategories()
    {
        const QJsonArray formats{
            QJsonObject{{"index", 0}, {"extension", "jpg"}, {"description", "JPG picture"}, {"default", true}},
            // sit is two formats: a Mikron image and a StuffIt archive.
            QJsonObject{{"index", 1}, {"extension", "sit"}, {"description", "Mikron image"}, {"default", true}},
            QJsonObject{{"index", 2}, {"extension", "riff"}, {"description", "RIFF audio/video: wav, cdr, avi"}, {"default", true}},
            QJsonObject{{"index", 3}, {"extension", "new"}, {"description", "A format this app doesn't know"}, {"default", false}},
            QJsonObject{{"index", 4}, {"extension", "DB"}, {"description", QJsonValue::Null}, {"default", true}},
        };
        const QVariantList annotated = FormatCatalog::annotate(formats, catalog());
        QCOMPARE(annotated.size(), 5);
        auto categories = [&](int i) { return annotated.at(i).toMap().value(QStringLiteral("categories")).toStringList(); };
        QCOMPARE(categories(0), QStringList{QStringLiteral("photos")});
        QCOMPARE(categories(1), QStringList{QStringLiteral("photos")});
        QCOMPARE(categories(2), (QStringList{QStringLiteral("video"), QStringLiteral("audio"), QStringLiteral("design")}));
        QCOMPARE(categories(3), QStringList{QStringLiteral("other")});
        QCOMPARE(categories(4), QStringList{QStringLiteral("other")});
        // A missing description becomes empty text, for the list.
        QCOMPARE(annotated.at(4).toMap().value(QStringLiteral("description")).toString(), QString());
        QCOMPARE(annotated.at(0).toMap().value(QStringLiteral("index")).toInt(), 0);
    }

    // The engine's own list, as the app gets it: nothing may fall through to "other"
    // unless the catalog put it there.
    void everyEngineFormatIsPlaced()
    {
#ifndef SALVOR_ENGINE_PATH
        QSKIP("built without the engine");
#else
        QProcess engine;
        engine.start(QStringLiteral(SALVOR_ENGINE_PATH), {QStringLiteral("serve")});
        QVERIFY2(engine.waitForStarted(10000), qPrintable(engine.errorString()));
        engine.write("{\"id\":1,\"method\":\"hello\",\"params\":{\"protocol\":1}}\n"
                     "{\"id\":2,\"method\":\"list_formats\"}\n");
        QJsonArray formats;
        QByteArray buffer;
        QElapsedTimer timer;
        timer.start();
        while (formats.isEmpty() && timer.elapsed() < 20000) {
            engine.waitForReadyRead(1000);
            buffer += engine.readAllStandardOutput();
            qsizetype end;
            while ((end = buffer.indexOf('\n')) >= 0) {
                const QJsonObject message = QJsonDocument::fromJson(buffer.left(end)).object();
                buffer.remove(0, end + 1);
                if (message.value(QStringLiteral("id")).toInt() == 2)
                    formats = message.value(QStringLiteral("result")).toObject().value(QStringLiteral("formats")).toArray();
            }
        }
        engine.closeWriteChannel();
        engine.waitForFinished(10000);
        QVERIFY(formats.size() > 300);

        const QByteArray data = catalog();
        QSet<QString> placedInOther;
        for (const QJsonValue &value : QJsonDocument::fromJson(data).object().value(QStringLiteral("formats")).toArray()) {
            const QJsonObject format = value.toObject();
            if (format.value(QStringLiteral("categories")).toArray() == QJsonArray{QStringLiteral("other")})
                placedInOther.insert(format.value(QStringLiteral("extension")).toString());
        }
        const QVariantList annotated = FormatCatalog::annotate(formats, data);
        QCOMPARE(annotated.size(), formats.size());
        for (const QVariant &value : annotated) {
            const QVariantMap format = value.toMap();
            const QStringList categories = format.value(QStringLiteral("categories")).toStringList();
            const QString extension = format.value(QStringLiteral("extension")).toString();
            if (categories == QStringList{QStringLiteral("other")})
                QVERIFY2(placedInOther.contains(extension),
                         qPrintable(QStringLiteral("%1 (%2) isn't in the catalog")
                                        .arg(extension, format.value(QStringLiteral("description")).toString())));
        }
#endif
    }
};

QTEST_GUILESS_MAIN(FormatsTest)
#include "tst_formats.moc"
