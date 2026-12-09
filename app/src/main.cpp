// SPDX-License-Identifier: GPL-3.0-or-later
// Salvor: data recovery built on TestDisk and PhotoRec.
#include "Desktop.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

int main(int argc, char *argv[])
{
    // QML's compiled-code cache would be written to disk next to the user's
    // profile; Salvor writes nothing it doesn't have to.
    qputenv("QML_DISABLE_DISK_CACHE", "1");

    QGuiApplication app(argc, argv);
    QGuiApplication::setOrganizationName(QStringLiteral("Salvor"));
    QGuiApplication::setApplicationName(QStringLiteral("Salvor"));
    QGuiApplication::setApplicationVersion(QStringLiteral(SALVOR_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("salvor"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/qt/qml/Salvor/resources/icons/salvor-256.png")));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Data recovery built on TestDisk and PhotoRec."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("source"),
                                 QStringLiteral("A drive or image file to open, e.g. /dev/sdb or card.img."),
                                 QStringLiteral("[source]"));
    parser.process(app);
    if (!parser.positionalArguments().isEmpty()) {
        const QString source = parser.positionalArguments().constFirst();
        // Devices are passed through as given; files become absolute paths.
        const bool device = source.startsWith(QStringLiteral("/dev/")) || source.startsWith(QStringLiteral("\\\\.\\"));
        Desktop::setStartupPath(device ? source : QDir::toNativeSeparators(QDir::current().absoluteFilePath(source)));
    }

    const QString fonts = QStringLiteral(":/qt/qml/Salvor/resources/fonts/");
    for (const char *face : {"IBMPlexSans-Regular", "IBMPlexSans-Medium", "IBMPlexSans-SemiBold",
                             "IBMPlexMono-Regular", "IBMPlexMono-Medium", "IBMPlexMono-SemiBold"})
        QFontDatabase::addApplicationFont(fonts + QLatin1String(face) + QStringLiteral(".ttf"));

    // Salvor draws its own controls; Basic is the style that leaves them alone.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Salvor", "Main");

    // Development aid: SALVOR_SCREENSHOT=file.png saves the window once it has
    // settled (SALVOR_SCREENSHOT_DELAY ms, default 3000), then quits.
    const QString screenshot = qEnvironmentVariable("SALVOR_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        const int delay = qEnvironmentVariableIsSet("SALVOR_SCREENSHOT_DELAY")
                              ? qEnvironmentVariableIntValue("SALVOR_SCREENSHOT_DELAY") : 3000;
        QTimer::singleShot(delay, &app, [&engine, screenshot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0)))
                window->grabWindow().save(screenshot);
            QCoreApplication::quit();
        });
    }
    return app.exec();
}
