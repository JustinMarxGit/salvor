// SPDX-License-Identifier: GPL-3.0-or-later
// Salvor: data recovery built on TestDisk and PhotoRec.
#include "AppLog.h"
#include "AppSettings.h"
#include "ButtonKeys.h"
#include "Desktop.h"
#include "EngineClient.h"
#include "Languages.h"
#include "UpdateHealth.h"
#include "Updater.h"
#if defined(Q_OS_WIN)
#include "WindowsShell.h"
#endif

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include <cstdio>

int main(int argc, char *argv[])
{
    // QML's compiled-code cache would be written to disk next to the user's
    // profile; Salvor writes nothing it doesn't have to.
    qputenv("QML_DISABLE_DISK_CACHE", "1");
#if defined(Q_OS_WIN)
    WindowsShell::setAppId();
#endif

    QGuiApplication app(argc, argv);
    // Enter presses the focused button, as Space does.
    app.installEventFilter(new ButtonKeys(&app));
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
    // Given by the copy that installed this version: report back once it's running.
    QCommandLineOption updatePipe(QStringLiteral("update-pipe"), QStringLiteral("Report to an updating copy."),
                                  QStringLiteral("name"));
    updatePipe.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(updatePipe);
    // For package checks: the engine this copy would start, and whether it's there.
    QCommandLineOption enginePath(QStringLiteral("engine-path"), QStringLiteral("Print the engine's path and quit."));
    enginePath.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(enginePath);
    parser.process(app);
    if (parser.isSet(enginePath)) {
        const QString path = EngineClient::enginePath();
        fprintf(stdout, "%s\n", qPrintable(QDir::toNativeSeparators(path)));
        return QFileInfo(path).isExecutable() ? 0 : 1;
    }
    AppLog::captureQtMessages();
    AppLog::write(QStringLiteral("Salvor %1 starting (build %2, Qt %3)")
                      .arg(QStringLiteral(SALVOR_VERSION), QStringLiteral(SALVOR_BUILD_ID), QLatin1String(qVersion())));
    UpdateHealth *health = parser.isSet(updatePipe)
                               ? new UpdateHealth(parser.value(updatePipe), QStringLiteral(SALVOR_VERSION), &app)
                               : nullptr;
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

    // Before the window loads, so it's in the chosen language from the start.
    AppLog::write(QStringLiteral("language: %1").arg(Languages::install(AppSettings().language())));

    // Salvor draws its own controls; Basic is the style that leaves them alone.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QQmlApplicationEngine engine;
    // The reason (a missing QML module, say) is in the Qt messages logged just before.
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] {
        AppLog::write(QStringLiteral("the window couldn't be loaded"));
        QCoreApplication::exit(1);
    }, Qt::QueuedConnection);
    engine.loadFromModule("Salvor", "Main");

#if defined(Q_OS_WIN)
    WindowsShell::setRelaunch(qobject_cast<QWindow *>(engine.rootObjects().value(0)));
#endif
    // The new version takes over: this copy closes.
    QObject::connect(engine.singletonInstance<Updater *>("Salvor", "Updater"), &Updater::handedOver, &app,
                     &QCoreApplication::quit, Qt::QueuedConnection);
    // Healthy means the window has drawn and the engine has answered.
    if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0)); window && health) {
        QObject::connect(window, &QQuickWindow::frameSwapped, health, &UpdateHealth::windowShown,
                         Qt::SingleShotConnection);
        auto *client = engine.singletonInstance<EngineClient *>("Salvor", "Engine");
        const auto engineState = [client, health] {
            if (client->state() == EngineClient::Ready)
                health->engineReady();
            else if (client->state() == EngineClient::Failed)
                health->engineFailed(client->problem());
        };
        QObject::connect(client, &EngineClient::stateChanged, health, engineState);
        engineState();
    }

    // Development aid: SALVOR_DEV_KEYS="Tab,Down,Right" presses those keys (QKeySequence
    // names, one every 200 ms from SALVOR_DEV_KEYS_DELAY ms, default 1000), to check
    // keyboard behaviour in screenshots.
    const QStringList keys = qEnvironmentVariable("SALVOR_DEV_KEYS").split(QLatin1Char(','), Qt::SkipEmptyParts);
    const int keysDelay = qEnvironmentVariableIsSet("SALVOR_DEV_KEYS_DELAY")
                              ? qEnvironmentVariableIntValue("SALVOR_DEV_KEYS_DELAY") : 1000;
    for (qsizetype i = 0; i < keys.size(); ++i) {
        QTimer::singleShot(keysDelay + 200 * int(i), Qt::PreciseTimer, &app, [&engine, name = keys.at(i)] {
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
            const QKeyCombination key = QKeySequence::fromString(name.trimmed())[0];
            if (!window || key.key() == Qt::Key_unknown)
                return;
            QKeyEvent press(QEvent::KeyPress, key.key(), key.keyboardModifiers());
            QKeyEvent release(QEvent::KeyRelease, key.key(), key.keyboardModifiers());
            QGuiApplication::sendEvent(window, &press);
            QGuiApplication::sendEvent(window, &release);
            // Where focus went, after anything the key queued has run.
            QTimer::singleShot(150, window, [window, name] {
                QQuickItem *item = window->activeFocusItem();
                AppLog::write(QStringLiteral("dev key %1: focus on %2 \"%3\"")
                                  .arg(name, item ? QString::fromLatin1(item->metaObject()->className()) : QStringLiteral("nothing"),
                                       item ? item->property("text").toString().left(40) + QStringLiteral(" #") + item->property("index").toString() : QString()));
            });
        });
    }

    // Development aid: SALVOR_SCREENSHOT=file.png saves the window once it has
    // settled (SALVOR_SCREENSHOT_DELAY ms, default 3000), then quits. Other windows
    // open then, such as Qt's own folder picker, go beside it: file-2.png, ...
    const QString screenshot = qEnvironmentVariable("SALVOR_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        const int delay = qEnvironmentVariableIsSet("SALVOR_SCREENSHOT_DELAY")
                              ? qEnvironmentVariableIntValue("SALVOR_SCREENSHOT_DELAY") : 3000;
        // Exit codes: 0 saved, 2 no window, 3 nothing rendered, 4 couldn't write the file.
        QTimer::singleShot(delay, &app, [&engine, screenshot] {
            auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
            const QImage image = window ? window->grabWindow() : QImage();
            const int code = !window ? 2 : (image.isNull() ? 3 : (image.save(screenshot) ? 0 : 4));
            if (code != 0)
                AppLog::write(QStringLiteral("screenshot failed (%1)").arg(code));
            const QFileInfo first(screenshot);
            int n = 1;
            for (QWindow *other : QGuiApplication::topLevelWindows()) {
                auto *quick = qobject_cast<QQuickWindow *>(other);
                if (!quick || quick == window || !quick->isVisible())
                    continue;
                const QString name = first.dir().filePath(
                    QStringLiteral("%1-%2.%3").arg(first.completeBaseName()).arg(++n).arg(first.suffix()));
                quick->grabWindow().save(name);
            }
            QCoreApplication::exit(code);
        });
    }
    const int code = app.exec();
    if (code == 0 && Desktop::restartWanted())
        Desktop::startAgain();
    return code;
}
