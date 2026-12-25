// SPDX-License-Identifier: GPL-3.0-or-later
// Version order, minisign signatures, the signed update feed, and the Updater itself
// against a release kept on disk (app/src/updater).
//
// Signatures are made two ways: here with libsodium in minisign's format, so the test
// runs everywhere, and with the real minisign tool when it is on the PATH (CI installs
// it), so the format is checked against the tool that signs releases.
//
// The hand-over tests install a "new version" that is this program again: a script
// that starts it (AppImage), or a copy of it in a zip (Windows portable). Started with
// --update-pipe and SALVOR_TEST_PRETEND=<how>, it reports healthy, reports a problem,
// exits, or says nothing, the way a new version could. The launcher test puts copies
// in app-<version> folders; started with --launched-as <file>, a copy writes down
// where it ran from and what it was given.
#include "Minisign.h"
#include "SameDrive.h"
#include "UpdateFeed.h"
#include "UpdateHealth.h"
#include "Updater.h"
#include "Version.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <sodium.h>

namespace {

const QString kReleases = QStringLiteral("https://github.com/JustinMarxGit/salvor/releases/download/");

struct TestKey
{
    MinisignKey key;
    QByteArray secret;  // libsodium's 64-byte secret key
};

TestKey makeKey()
{
    TestKey k;
    k.key.publicKey.resize(crypto_sign_PUBLICKEYBYTES);
    k.secret.resize(crypto_sign_SECRETKEYBYTES);
    crypto_sign_keypair(reinterpret_cast<unsigned char *>(k.key.publicKey.data()),
                        reinterpret_cast<unsigned char *>(k.secret.data()));
    k.key.keyId.resize(8);
    randombytes_buf(k.key.keyId.data(), 8);
    return k;
}

QByteArray rawSign(const QByteArray &data, const QByteArray &secret)
{
    QByteArray sig(crypto_sign_BYTES, '\0');
    crypto_sign_detached(reinterpret_cast<unsigned char *>(sig.data()), nullptr,
                         reinterpret_cast<const unsigned char *>(data.constData()),
                         static_cast<unsigned long long>(data.size()),
                         reinterpret_cast<const unsigned char *>(secret.constData()));
    return sig;
}

// A .minisig as minisign writes it; prehashed ("ED") unless legacy.
QByteArray minisig(const QByteArray &message, const TestKey &k, const QByteArray &trusted, bool legacy = false)
{
    QByteArray signedData = message;
    if (!legacy) {
        signedData.resize(crypto_generichash_BYTES_MAX);
        crypto_generichash(reinterpret_cast<unsigned char *>(signedData.data()), signedData.size(),
                           reinterpret_cast<const unsigned char *>(message.constData()),
                           static_cast<unsigned long long>(message.size()), nullptr, 0);
    }
    const QByteArray sig = rawSign(signedData, k.secret);
    const QByteArray global = rawSign(sig + trusted, k.secret);
    return "untrusted comment: signature from minisign secret key\n"
           + (QByteArray(legacy ? "Ed" : "ED") + k.key.keyId + sig).toBase64() + "\n"
           + "trusted comment: " + trusted + "\n" + global.toBase64() + "\n";
}

QJsonObject asset(const QString &name, const QString &url = QString())
{
    return QJsonObject{
        {"name", name},
        {"url", url.isEmpty() ? kReleases + QStringLiteral("v0.2.0/") + name : url},
        {"size", 41943040},
        {"sha256", QString(64, QLatin1Char('a'))},
    };
}

QJsonObject feedJson(const QJsonObject &assets = {{"linux-x86_64-appimage", asset("Salvor-0.2.0-x86_64.AppImage")}})
{
    return QJsonObject{
        {"format", 1},
        {"channel", "stable"},
        {"version", "0.2.0"},
        {"date", "2026-12-20T10:00:00Z"},
        {"notes", "https://github.com/JustinMarxGit/salvor/releases/tag/v0.2.0"},
        {"assets", assets},
    };
}

QByteArray envelope(const QByteArray &payload, const QByteArray &signature)
{
    return QJsonDocument(QJsonObject{{"feed", QString::fromUtf8(payload)},
                                     {"minisig", QString::fromUtf8(signature)}}).toJson();
}

QByteArray signedFeed(const QJsonObject &feed, const TestKey &k)
{
    const QByteArray payload = QJsonDocument(feed).toJson(QJsonDocument::Compact);
    return envelope(payload, minisig(payload, k, "salvor feed stable 0.2.0"));
}

bool writeFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(content) == content.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Releases kept in a folder and read through file:// addresses, laid out the way
// GitHub serves them: feeds/<channel>.json and releases/v<version>/<file>.
struct FakeRelease
{
    // Beside the test program, not in /tmp, which may not allow running programs.
    QTemporaryDir dir{QCoreApplication::applicationDirPath() + QStringLiteral("/updater-test-XXXXXX")};
    TestKey key = makeKey();

    QString releasesUrl() const { return QUrl::fromLocalFile(dir.path() + QStringLiteral("/releases/")).toString(); }
    QString feedUrl() const
    {
        return QUrl::fromLocalFile(dir.path() + QStringLiteral("/feeds/")).toString() + QStringLiteral("{channel}.json");
    }

    // A release with one AppImage; the server holds `served` instead when it's given.
    void publish(const QString &channel, const QString &version, const QByteArray &appImage,
                 const QByteArray &served = QByteArray())
    {
        publish(channel, version, QStringLiteral("linux-x86_64-appimage"),
                QStringLiteral("Salvor-%1-x86_64.AppImage").arg(version), appImage, served);
    }

    void publish(const QString &channel, const QString &version, const QString &kind, const QString &name,
                 const QByteArray &content, const QByteArray &served = QByteArray())
    {
        const QString url = releasesUrl() + QStringLiteral("v%1/%2").arg(version, name);
        QVERIFY(writeFile(dir.path() + QStringLiteral("/releases/v%1/%2").arg(version, name),
                          served.isNull() ? content : served));
        // Every file with its .minisig, as the release workflow signs it.
        QVERIFY(writeFile(dir.path() + QStringLiteral("/releases/v%1/%2.minisig").arg(version, name),
                          minisig(content, key, QStringLiteral("salvor %1 %2").arg(version, name).toUtf8())));
        const QJsonObject asset{
            {"name", name},
            {"url", url},
            {"size", content.size()},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex())},
        };
        const QJsonObject feed{
            {"format", 1},
            {"channel", channel},
            {"version", version},
            {"date", "2026-12-20T10:00:00Z"},
            {"notes", "https://github.com/JustinMarxGit/salvor/releases/tag/v" + version},
            {"assets", QJsonObject{{kind, asset}}},
        };
        const QByteArray payload = QJsonDocument(feed).toJson(QJsonDocument::Compact);
        QVERIFY(writeFile(dir.path() + QStringLiteral("/feeds/%1.json").arg(channel),
                          envelope(payload, minisig(payload, key, "salvor feed"))));
    }

    // GitHub's list of releases (its releases API): [{tag, prerelease, draft, files}].
    void list(const QList<std::tuple<QString, bool, bool, QStringList>> &releases)
    {
        QJsonArray out;
        for (const auto &[tag, prerelease, draft, files] : releases) {
            QJsonArray assets;
            for (const QString &file : files) {
                const QString path = dir.path() + QStringLiteral("/releases/%1/%2").arg(tag, file);
                assets.append(QJsonObject{{"name", file}, {"size", QFileInfo::exists(path) ? QFileInfo(path).size() : 1000}});
            }
            out.append(QJsonObject{{"tag_name", tag}, {"prerelease", prerelease}, {"draft", draft},
                                   {"published_at", "2026-12-20T10:00:00Z"},
                                   {"html_url", "https://github.com/JustinMarxGit/salvor/releases/tag/" + tag},
                                   {"assets", assets}});
        }
        QVERIFY(writeFile(dir.path() + QStringLiteral("/releases.json"), QJsonDocument(out).toJson()));
    }

    UpdaterSetup setup(const QString &installed, const QString &appImage = QString()) const
    {
        UpdaterSetup s;
        s.keys = {key.key};
        s.feedUrl = feedUrl();
        s.releasesUrl = releasesUrl();
        s.listUrl = QUrl::fromLocalFile(dir.path() + QStringLiteral("/releases.json")).toString();
        s.installed = Version::parse(installed).value_or(Version());
        s.kind = appImage.isEmpty() ? QStringLiteral("other") : QStringLiteral("appimage");
        s.appImage = appImage;
        s.settingsFile = dir.path() + QStringLiteral("/settings.ini");
        s.handOverSeconds = 8;
        return s;
    }
};

// How the engine names a whole drive: /dev/sdb, \\.\PhysicalDrive1.
QString driveSource(const QString &drive)
{
#if defined(Q_OS_WIN)
    return QStringLiteral("\\\\.\\") + drive;
#else
    return QStringLiteral("/dev/") + drive;
#endif
}

// A "new AppImage" that starts this test program as the new version.
QByteArray pretendAppImage()
{
    return "#!/bin/sh\nexec '" + QFile::encodeName(QCoreApplication::applicationFilePath()) + "' \"$@\"\n";
}

// How the next new version started will behave.
struct Pretend
{
    explicit Pretend(const QByteArray &how) { qputenv("SALVOR_TEST_PRETEND", how); }
    ~Pretend() { qunsetenv("SALVOR_TEST_PRETEND"); }
};

} // namespace

class UpdaterTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(sodium_init() >= 0);
        // Salvor's log goes to Qt's test folders, not the real one.
        QStandardPaths::setTestModeEnabled(true);
    }

    void versionOrder()
    {
        const QStringList ascending = {
            "0.0.1", "0.1.0-test.1", "0.1.0-test.2", "0.1.0-test.10", "0.1.0", "0.1.1-alpha",
            "0.1.1-alpha.1", "0.1.1-alpha.beta", "0.1.1-beta", "0.1.1-beta.2", "0.1.1-beta.11",
            "0.1.1-rc.1", "0.1.1", "0.10.0", "1.0.0", "v1.0.1",
        };
        for (qsizetype i = 0; i < ascending.size(); ++i) {
            const auto a = Version::parse(ascending.at(i));
            QVERIFY2(a, qPrintable(ascending.at(i)));
            for (qsizetype j = 0; j < ascending.size(); ++j) {
                const auto b = Version::parse(ascending.at(j));
                QCOMPARE(a->compare(*b) < 0, i < j);
                QCOMPARE(a->compare(*b) == 0, i == j);
            }
        }
        QCOMPARE(Version::parse("v0.1.0-test.2+build.5")->toString(), QStringLiteral("0.1.0-test.2"));
        QVERIFY(Version::parse("0.1.0-test.2")->isPrerelease());
        QVERIFY(!Version::parse("0.1.0")->isPrerelease());
        for (const char *bad : {"1.0", "01.0.0", "1.0.0-", "1.0.0-01", "1.0.0-test..1", "abc", "1.0.0 beta", ""})
            QVERIFY2(!Version::parse(QString::fromLatin1(bad)), bad);
    }

    void minisignAccepts()
    {
        const TestKey k = makeKey();
        const QByteArray message = "the feed";
        for (bool legacy : {false, true}) {
            const MinisignResult r = verifyMinisign(message, minisig(message, k, "trusted words", legacy), {k.key});
            QVERIFY2(r.ok, qPrintable(r.error));
            QCOMPARE(r.trustedComment, QStringLiteral("trusted words"));
            QCOMPARE(r.keyId, k.key.keyId);
        }
        // The backup key is accepted as well as the main one.
        const TestKey backup = makeKey();
        QVERIFY(verifyMinisign(message, minisig(message, backup, "t"), {k.key, backup.key}).ok);
        // Windows line ends.
        QVERIFY(verifyMinisign(message, minisig(message, k, "t").replace("\n", "\r\n"), {k.key}).ok);
    }

    void minisignRefuses()
    {
        const TestKey k = makeKey();
        const TestKey other = makeKey();
        const QByteArray message = "the feed";
        const QByteArray sig = minisig(message, k, "trusted words");
        QVERIFY(!verifyMinisign("the feed!", sig, {k.key}).ok);
        QVERIFY(verifyMinisign(message, sig, {other.key}).error.contains(QStringLiteral("doesn't trust")));
        // Same key id, different key: the signature doesn't hold.
        MinisignKey impostor = other.key;
        impostor.keyId = k.key.keyId;
        QVERIFY(!verifyMinisign(message, sig, {impostor}).ok);
        QByteArray changedComment = sig;
        changedComment.replace("trusted words", "trusted wordz");
        QCOMPARE(verifyMinisign(message, changedComment, {k.key}).error,
                 QStringLiteral("the signature's trusted comment was changed"));
        QVERIFY(!verifyMinisign(message, "", {k.key}).ok);
        QVERIFY(!verifyMinisign(message, sig.left(sig.size() / 2), {k.key}).ok);
        QVERIFY(!verifyMinisign(message, sig, {}).ok);
    }

    void minisignTool()
    {
        const QString tool = QStandardPaths::findExecutable(QStringLiteral("minisign"));
        if (tool.isEmpty())
            QSKIP("minisign isn't installed");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pub = dir.filePath("key.pub");
        const QString sec = dir.filePath("key.sec");
        const QString file = dir.filePath("feed.json");
        QByteArray output;
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setProcessChannelMode(QProcess::MergedChannels);
            p.start(tool, args);
            const bool ok = p.waitForFinished(30000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
            output = p.readAll();
            return ok;
        };
        // minisign 2 makes post-quantum (SLH-DSA) keys unless told -E; Salvor's keys are
        // Ed25519, which every version makes and checks. Signing follows the key's kind.
        QVERIFY(run({"-v"}));
        // "minisign 2.0.1": the major version is the number before the first dot.
        const QRegularExpressionMatch major = QRegularExpression(QStringLiteral(R"((\d+)\.)")).match(QString::fromLatin1(output));
        const QStringList ed25519 = major.captured(1).toInt() >= 2 ? QStringList{"-E"} : QStringList{};
        QVERIFY2(run(QStringList{"-G"} + ed25519 + QStringList{"-W", "-p", pub, "-s", sec}), output.constData());
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray message = R"({"format":1,"channel":"stable","version":"0.2.0"})";
        f.write(message);
        f.close();
        QVERIFY2(run({"-S", "-s", sec, "-m", file, "-t", "salvor feed stable 0.2.0"}),
                 output.constData());

        QFile pubFile(pub), sigFile(file + ".minisig");
        QVERIFY2(pubFile.open(QIODevice::ReadOnly) && sigFile.open(QIODevice::ReadOnly),
                 qPrintable(QDir(dir.path()).entryList(QDir::Files).join(QLatin1Char(' '))));
        const auto key = parseMinisignKey(pubFile.readAll());
        QVERIFY(key);
        const QByteArray sig = sigFile.readAll();
        const MinisignResult r = verifyMinisign(message, sig, {*key});
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.trustedComment, QStringLiteral("salvor feed stable 0.2.0"));
        QVERIFY(!verifyMinisign(message + " ", sig, {*key}).ok);
    }

    // A feed made by tools/make_update_feed.py, as the release workflow makes one. CI
    // makes it with a throwaway key and sets SALVOR_TEST_FEED (the feed),
    // SALVOR_TEST_FEED_KEY (the .pub file) and SALVOR_TEST_FEED_RELEASES (the file://
    // address its assets were given under).
    void feedFromReleaseTool()
    {
        const QString path = qEnvironmentVariable("SALVOR_TEST_FEED");
        if (path.isEmpty())
            QSKIP("SALVOR_TEST_FEED isn't set (CI sets it)");
        const auto key = parseMinisignKey(readFile(qEnvironmentVariable("SALVOR_TEST_FEED_KEY")));
        QVERIFY(key);
        const QString releases = qEnvironmentVariable("SALVOR_TEST_FEED_RELEASES");
        const QString channel = QFileInfo(path).completeBaseName();
        QString error;
        const auto feed = readUpdateFeed(readFile(path), channel, {*key}, releases, &error);
        QVERIFY2(feed, qPrintable(error));
        QCOMPARE(feed->channel, channel);
        QVERIFY(feed->date.isValid());
        QVERIFY(!feed->assets.isEmpty());
        for (auto it = feed->assets.cbegin(); it != feed->assets.cend(); ++it) {
            const QByteArray content = readFile(it.value().url.toLocalFile());
            QCOMPARE(content.size(), it.value().size);
            QCOMPARE(QCryptographicHash::hash(content, QCryptographicHash::Sha256), it.value().sha256);
        }
    }

    void feedAccepted()
    {
        const TestKey k = makeKey();
        QString error;
        const auto feed = readUpdateFeed(signedFeed(feedJson(), k), "stable", {k.key}, kReleases, &error);
        QVERIFY2(feed, qPrintable(error));
        QCOMPARE(feed->version.toString(), QStringLiteral("0.2.0"));
        QCOMPARE(feed->date, QDateTime(QDate(2026, 12, 20), QTime(10, 0), QTimeZone::UTC));
        const UpdateAsset appimage = feed->assets.value("linux-x86_64-appimage");
        QCOMPARE(appimage.name, QStringLiteral("Salvor-0.2.0-x86_64.AppImage"));
        QCOMPARE(appimage.size, 41943040);
        QCOMPARE(appimage.sha256, QByteArray(32, char(0xaa)));
    }

    void feedRefused_data()
    {
        QTest::addColumn<QJsonObject>("feed");
        QTest::addColumn<QString>("channel");
        QTest::newRow("other channel") << feedJson() << "test";
        QJsonObject newer = feedJson();
        newer["format"] = 2;
        QTest::newRow("newer format") << newer << "stable";
        QJsonObject badVersion = feedJson();
        badVersion["version"] = "0.2";
        QTest::newRow("bad version") << badVersion << "stable";
        const QString name = "Salvor-0.2.0-x86_64.AppImage";
        const auto withAsset = [](const QJsonObject &a) { return feedJson({{"linux-x86_64-appimage", a}}); };
        QTest::newRow("other host") << withAsset(asset(name, "https://example.com/v0.2.0/" + name)) << "stable";
        QTest::newRow("other repo") << withAsset(asset(name, "https://github.com/someone/salvor/releases/download/v0.2.0/" + name)) << "stable";
        QTest::newRow("climbs out") << withAsset(asset(name, kReleases + "v0.2.0/../../../evil/" + name)) << "stable";
        QTest::newRow("not a tag") << withAsset(asset(name, kReleases + "feeds/" + name)) << "stable";
        QTest::newRow("name differs") << withAsset(asset(name, kReleases + "v0.2.0/Other.AppImage")) << "stable";
        QTest::newRow("path in name") << withAsset(asset("../" + name)) << "stable";
        QJsonObject badHash = asset(name);
        badHash["sha256"] = "abc";
        QTest::newRow("bad sha256") << withAsset(badHash) << "stable";
        QJsonObject noSize = asset(name);
        noSize["size"] = 0;
        QTest::newRow("no size") << withAsset(noSize) << "stable";
    }

    void feedRefused()
    {
        QFETCH(QJsonObject, feed);
        QFETCH(QString, channel);
        const TestKey k = makeKey();
        QString error;
        QVERIFY(!readUpdateFeed(signedFeed(feed, k), channel, {k.key}, kReleases, &error));
        QVERIFY(!error.isEmpty());
    }

    void feedSignatureChecked()
    {
        const TestKey k = makeKey();
        const TestKey other = makeKey();
        QString error;
        QVERIFY(!readUpdateFeed(signedFeed(feedJson(), other), "stable", {k.key}, kReleases, &error));
        QVERIFY(error.contains(QStringLiteral("signature")));
        // Changed after signing: a newer version, say.
        const QByteArray payload = QJsonDocument(feedJson()).toJson(QJsonDocument::Compact);
        QByteArray changed = payload;
        changed.replace("0.2.0", "9.9.9");
        QVERIFY(!readUpdateFeed(envelope(changed, minisig(payload, k, "t")), "stable", {k.key}, kReleases, &error));
        QVERIFY(!readUpdateFeed("not json", "stable", {k.key}, kReleases, &error));
        QVERIFY(!readUpdateFeed("{}", "stable", {k.key}, kReleases, &error));
    }

    void updaterChannel()
    {
        FakeRelease release;
        QVERIFY(release.dir.isValid());
        QCOMPARE(Updater(release.setup("0.1.0-test.1")).channel(), QStringLiteral("test"));
        Updater updater(release.setup("0.1.0"));
        QCOMPARE(updater.channel(), QStringLiteral("stable"));
        QCOMPARE(updater.state(), Updater::Idle);
        updater.setChannel(QStringLiteral("nightly"));
        QCOMPARE(updater.channel(), QStringLiteral("stable"));

        UpdaterSetup keyless = release.setup("0.1.0");
        keyless.keys.clear();
        QCOMPARE(Updater(keyless).state(), Updater::Disabled);
        UpdaterSetup off = release.setup("0.1.0");
        off.kind = QStringLiteral("off");
        QCOMPARE(Updater(off).state(), Updater::Disabled);
    }

    void updaterChecks()
    {
        FakeRelease release;
        Updater updater(release.setup("0.1.0"));
        // No feed yet on the channel: nothing released, which isn't a failed check.
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::UpToDate);
        QVERIFY2(updater.problem().contains(QStringLiteral("Nothing has been released")), qPrintable(updater.problem()));
        QVERIFY(!updater.attention());

        release.publish("stable", "0.1.0", "same");
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::UpToDate);
        QVERIFY(updater.lastChecked().isValid());
        QVERIFY(!updater.attention());

        release.publish("stable", "0.3.0", "newer");
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        QCOMPARE(updater.newVersion(), QStringLiteral("0.3.0"));
        QCOMPARE(updater.notes(), QUrl("https://github.com/JustinMarxGit/salvor/releases/tag/v0.3.0"));
        // Not an AppImage: it's pointed to, not downloaded.
        QVERIFY(!updater.canDownload());
        QVERIFY(updater.attention());
        updater.dismiss();
        QVERIFY(!updater.attention());

        // An older feed after a newer one was seen: refused.
        release.publish("stable", "0.2.0", "older");
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Failed);
        QVERIFY2(updater.problem().contains(QStringLiteral("already seen 0.3.0")), qPrintable(updater.problem()));

        // Signed by a key the app doesn't have.
        FakeRelease other;
        other.publish("stable", "0.4.0", "other");
        QVERIFY(QFile::remove(release.dir.filePath("feeds/stable.json")));
        QVERIFY(QFile::copy(other.dir.filePath("feeds/stable.json"), release.dir.filePath("feeds/stable.json")));
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Failed);
        QVERIFY2(updater.problem().contains(QStringLiteral("signature")), qPrintable(updater.problem()));
    }

    void updaterDownloads()
    {
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "old version"));
        release.publish("stable", "0.2.0", "new version");
        Updater updater(release.setup("0.1.0", appImage));
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        QVERIFY(updater.canDownload());

        // Never onto a drive being recovered from. (In a container the drive itself
        // isn't there to name, so this part needs a real computer.)
        const QSet<QString> drives = SameDrive::drivesOfFolder(release.dir.path());
        if (!drives.isEmpty() && !SameDrive::drivesOfSource(driveSource(*drives.begin())).isEmpty()) {
            updater.setSourcesInUse({driveSource(*drives.begin())});
            updater.download();
            QCOMPARE(updater.state(), Updater::Available);
            QVERIFY2(updater.problem().contains(QStringLiteral("recovering from")), qPrintable(updater.problem()));
            QVERIFY(updater.attention());
            updater.setSourcesInUse({});
        }

        updater.download();
        QTRY_COMPARE(updater.state(), Updater::Ready);
        QCOMPARE(readFile(release.dir.filePath("apps/.Salvor-0.2.0-x86_64.AppImage")), QByteArray("new version"));
        QVERIFY(!QFile::exists(release.dir.filePath("apps/.Salvor-0.2.0-x86_64.AppImage.part")));
        QCOMPARE(updater.progress(), 1.0);
        // Already there: a new check finds it.
        Updater again(release.setup("0.1.0", appImage));
        again.check();
        QTRY_COMPARE(again.state(), Updater::Ready);
    }

    void updaterRefusesWrongFile_data()
    {
        QTest::addColumn<QByteArray>("served");
        QTest::addColumn<QString>("why");
        QTest::newRow("changed") << QByteArray("new versioN") << "isn't the one";
        QTest::newRow("too big") << QByteArray("new version, and more") << "more than";
        QTest::newRow("too small") << QByteArray("new") << "isn't the one";
    }

    void updaterRefusesWrongFile()
    {
        QFETCH(QByteArray, served);
        QFETCH(QString, why);
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "old version"));
        release.publish("stable", "0.2.0", "new version", served);
        Updater updater(release.setup("0.1.0", appImage));
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        updater.download();
        QTRY_VERIFY(updater.state() != Updater::Downloading);
        QCOMPARE(updater.state(), Updater::Available);
        QVERIFY2(updater.problem().contains(why), qPrintable(updater.problem()));
        QVERIFY(updater.attention());
        QCOMPARE(QDir(release.dir.filePath("apps")).entryList(QDir::Files | QDir::Hidden), QStringList{"Salvor.AppImage"});
    }

    // Install a specific version: the releases there are for this channel and kind of
    // copy, each with its .minisig; drafts, and files without one, aren't offered.
    void versionsListed()
    {
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "version 0.2.0"));
        release.publish("stable", "0.1.0", "version 0.1.0");
        release.publish("test", "0.3.0-test.1", "version 0.3.0-test.1");
        release.publish("stable", "0.2.0", "version 0.2.0");
        const auto files = [](const QString &v) {
            const QString name = QStringLiteral("Salvor-%1-x86_64.AppImage").arg(v);
            return QStringList{name, name + ".minisig", QStringLiteral("Salvor-%1-windows-x64-portable.zip").arg(v)};
        };
        release.list({{"v0.3.0-test.1", true, false, files("0.3.0-test.1")},
                      {"v0.2.5", false, true, files("0.2.5")},
                      {"v0.2.0", false, false, files("0.2.0")},
                      {"v0.1.5", false, false, {"Salvor-0.1.5-x86_64.AppImage"}},
                      {"v0.1.0", false, false, files("0.1.0")},
                      {"feeds", false, false, {"stable.json"}}});
        Updater updater(release.setup("0.2.0", appImage));
        QVERIFY(updater.canChooseVersion());
        QVERIFY(updater.canGoBack());
        const auto versions = [&updater] {
            QStringList out;
            for (const QVariant &v : updater.versions())
                out << v.toMap().value("version").toString();
            return out;
        };
        updater.listVersions();
        QTRY_VERIFY(!updater.listing());
        QCOMPARE(versions(), (QStringList{"0.2.0", "0.1.0"}));
        QVERIFY(updater.versions().at(0).toMap().value("installed").toBool());
        QVERIFY(updater.versions().at(1).toMap().value("older").toBool());
        QCOMPARE(updater.versions().at(1).toMap().value("notes").toUrl(),
                 QUrl("https://github.com/JustinMarxGit/salvor/releases/tag/v0.1.0"));
        // Test builds as well on their channel.
        updater.setChannel("test");
        updater.listVersions();
        QTRY_VERIFY(!updater.listing());
        QCOMPARE(versions(), (QStringList{"0.3.0-test.1", "0.2.0", "0.1.0"}));
        QVERIFY(updater.versionsProblem().isEmpty());
    }

    // An older AppImage, chosen by hand: downloaded with its .minisig, checked, and
    // installed the usual way; the older copy won't offer this one straight back.
    void olderVersionInstalled()
    {
#if !defined(Q_OS_UNIX)
        QSKIP("AppImages are Linux only");
#else
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "version 0.2.0"));
        const QByteArray older = pretendAppImage();
        release.publish("stable", "0.1.0", older);
        release.list({{"v0.1.0", false, false, {"Salvor-0.1.0-x86_64.AppImage", "Salvor-0.1.0-x86_64.AppImage.minisig"}}});
        const Pretend pretend("healthy");
        Updater updater(release.setup("0.2.0", appImage));
        QSignalSpy handedOver(&updater, &Updater::handedOver);
        updater.listVersions();
        QTRY_COMPARE(updater.versions().size(), 1);
        updater.installVersion("0.1.0");
        QCOMPARE(updater.state(), Updater::Downloading);
        QTRY_COMPARE(updater.state(), Updater::Ready);
        QVERIFY2(updater.problem().isEmpty(), qPrintable(updater.problem()));
        QCOMPARE(updater.newVersion(), QStringLiteral("0.1.0"));
        QCOMPARE(readFile(release.dir.filePath("apps/.Salvor-0.1.0-x86_64.AppImage")), older);
        QVERIFY(updater.attention());
        updater.install();
        QTRY_COMPARE_WITH_TIMEOUT(handedOver.count(), 1, 15000);
        QCOMPARE(readFile(appImage), older);
        QSettings settings(release.dir.filePath("settings.ini"), QSettings::IniFormat);
        QCOMPARE(settings.value("updates/dismissed").toString(), QStringLiteral("0.2.0"));
#endif
    }

    // A chosen version whose file isn't what its .minisig signed, or whose .minisig
    // is for another file, is deleted and refused.
    void chosenVersionChecked_data()
    {
        QTest::addColumn<QByteArray>("served");
        QTest::addColumn<QString>("signedAs");
        QTest::addColumn<QString>("why");
        QTest::newRow("changed") << QByteArray("version 0.1.O") << QString() << "signature was refused";
        QTest::newRow("another file") << QByteArray() << "Salvor-0.1.0-windows-x64-portable.zip" << "isn't for this kind";
        QTest::newRow("another version") << QByteArray() << "Salvor-0.0.9-x86_64.AppImage" << "is for Salvor-0.0.9";
    }

    void chosenVersionChecked()
    {
        QFETCH(QByteArray, served);
        QFETCH(QString, signedAs);
        QFETCH(QString, why);
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "version 0.2.0"));
        release.publish("stable", "0.1.0", "version 0.1.0", served);
        const QString name = "Salvor-0.1.0-x86_64.AppImage";
        if (!signedAs.isEmpty()) {
            const QString version = signedAs.section('-', 1, 1);
            QVERIFY(writeFile(release.dir.filePath("releases/v0.1.0/" + name + ".minisig"),
                              minisig("version 0.1.0", release.key, QStringLiteral("salvor %1 %2").arg(version, signedAs).toUtf8())));
        }
        release.list({{"v0.1.0", false, false, {name, name + ".minisig"}}});
        Updater updater(release.setup("0.2.0", appImage));
        updater.listVersions();
        QTRY_COMPARE(updater.versions().size(), 1);
        updater.installVersion("0.1.0");
        QTRY_VERIFY(updater.state() != Updater::Downloading);
        QVERIFY(updater.state() != Updater::Ready);
        QVERIFY2(updater.problem().contains(why), qPrintable(updater.problem()));
        QVERIFY(updater.newVersion().isEmpty());
        QCOMPARE(QDir(release.dir.filePath("apps")).entryList(QDir::Files | QDir::Hidden), QStringList{"Salvor.AppImage"});
    }

    // On Windows the launcher starts the newest version there is, so an older one
    // isn't installed over a newer one; newer ones are.
    void windowsDoesntGoBack()
    {
        FakeRelease release;
        UpdaterSetup setup = release.setup("0.2.0");
        setup.kind = QStringLiteral("portable");
        setup.root = release.dir.filePath("portable");
        const QString zip = "Salvor-0.1.0-windows-x64-portable.zip";
        release.publish("stable", "0.1.0", "windows-x64-portable", zip, "zip 0.1.0");
        release.list({{"v0.1.0", false, false, {zip, zip + ".minisig"}}});
        Updater updater(setup);
        QVERIFY(updater.canChooseVersion());
        QVERIFY(!updater.canGoBack());
        updater.listVersions();
        QTRY_COMPARE(updater.versions().size(), 1);
        updater.installVersion("0.1.0");
        QVERIFY(updater.state() != Updater::Downloading);
        QVERIFY2(updater.problem().contains("can't go back"), qPrintable(updater.problem()));
        QVERIFY(!updater.checkFile(release.dir.filePath("releases/v0.1.0/" + zip)).value("ok").toBool());
    }

    // Install from a file: a release file downloaded by hand, with its .minisig beside
    // it, copied to where downloads go and then installed the usual way.
    void fromFile()
    {
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "version 0.2.0"));
        release.publish("test", "0.3.0-test.1", "version 0.3.0-test.1");
        // Renamed by the browser: the signed comment, not the name, says what it is.
        const QString downloaded = release.dir.filePath("Downloads/salvor(1).AppImage");
        QVERIFY(QDir().mkpath(release.dir.filePath("Downloads")));
        QVERIFY(QFile::copy(release.dir.filePath("releases/v0.3.0-test.1/Salvor-0.3.0-test.1-x86_64.AppImage"), downloaded));
        Updater updater(release.setup("0.2.0", appImage));

        QVariantMap info = updater.checkFile(downloaded);
        QVERIFY(!info.value("ok").toBool());
        QVERIFY2(info.value("problem").toString().contains("salvor(1).AppImage.minisig"), qPrintable(info.value("problem").toString()));
        QVERIFY(QFile::copy(release.dir.filePath("releases/v0.3.0-test.1/Salvor-0.3.0-test.1-x86_64.AppImage.minisig"),
                            downloaded + ".minisig"));
        info = updater.checkFile(downloaded);
        QVERIFY2(info.value("ok").toBool(), qPrintable(info.value("problem").toString()));
        QCOMPARE(info.value("version").toString(), QStringLiteral("0.3.0-test.1"));
        QVERIFY(!info.value("older").toBool());

        updater.useFile(downloaded);
        QCOMPARE(updater.state(), Updater::Ready);
        QCOMPARE(updater.newVersion(), QStringLiteral("0.3.0-test.1"));
        QCOMPARE(readFile(release.dir.filePath("apps/.Salvor-0.3.0-test.1-x86_64.AppImage")), QByteArray("version 0.3.0-test.1"));

        // Changed since it was signed: refused, and nothing is kept.
        Updater again(release.setup("0.2.0", appImage));
        QVERIFY(writeFile(downloaded, "version 0.3.0-test.I"));
        QVERIFY(!again.checkFile(downloaded).value("ok").toBool());
        again.useFile(downloaded);
        QVERIFY(again.state() != Updater::Ready);
        QVERIFY2(again.problem().contains("signature was refused"), qPrintable(again.problem()));
        // The one already running.
        release.publish("stable", "0.2.0", "version 0.2.0");
        const QString same = release.dir.filePath("releases/v0.2.0/Salvor-0.2.0-x86_64.AppImage");
        QVERIFY(updater.checkFile(same).value("same").toBool());
        QVERIFY(!updater.checkFile(same).value("ok").toBool());
    }

    void updaterHandsOver()
    {
#if !defined(Q_OS_UNIX)
        QSKIP("AppImages are Linux only");
#else
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "old version"));
        const QByteArray fresh = pretendAppImage();
        release.publish("stable", "0.2.0", fresh);
        const Pretend pretend("healthy");
        Updater updater(release.setup("0.1.0", appImage));
        QSignalSpy handedOver(&updater, &Updater::handedOver);
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        updater.download();
        QTRY_COMPARE(updater.state(), Updater::Ready);
        updater.install();
        QCOMPARE(updater.state(), Updater::Installing);
        QTRY_COMPARE_WITH_TIMEOUT(handedOver.count(), 1, 15000);
        QCOMPARE(readFile(appImage), fresh);
        QVERIFY(QFileInfo(appImage).isExecutable());
        QCOMPARE(QDir(release.dir.filePath("apps")).entryList(QDir::Files | QDir::Hidden), QStringList{"Salvor.AppImage"});
#endif
    }

    void updaterRollsBack_data()
    {
        QTest::addColumn<QByteArray>("how");
        QTest::newRow("reports a problem") << QByteArray("unhealthy");
        QTest::newRow("exits") << QByteArray("exits");
        QTest::newRow("says nothing") << QByteArray("silent");
    }

    void updaterRollsBack()
    {
#if !defined(Q_OS_UNIX)
        QSKIP("AppImages are Linux only");
#else
        QFETCH(QByteArray, how);
        FakeRelease release;
        const QString appImage = release.dir.filePath("apps/Salvor.AppImage");
        QVERIFY(writeFile(appImage, "old version"));
        release.publish("stable", "0.2.0", pretendAppImage());
        const Pretend pretend(how);
        Updater updater(release.setup("0.1.0", appImage));
        QSignalSpy handedOver(&updater, &Updater::handedOver);
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        updater.download();
        QTRY_COMPARE(updater.state(), Updater::Ready);
        updater.install();
        QTRY_COMPARE_WITH_TIMEOUT(updater.state(), Updater::Available, 15000);
        QCOMPARE(handedOver.count(), 0);
        QVERIFY(updater.rolledBack());
        QVERIFY(updater.attention());
        QVERIFY2(updater.problem().contains(QStringLiteral("didn't start properly")), qPrintable(updater.problem()));
        QCOMPARE(readFile(appImage), QByteArray("old version"));
        QCOMPARE(QDir(release.dir.filePath("apps")).entryList(QDir::Files | QDir::Hidden), QStringList{"Salvor.AppImage"});
        // Not offered again on its own: the banner stays away once seen.
        updater.dismiss();
        QVERIFY(!updater.attention());
#endif
    }

    void updaterPortable_data()
    {
        QTest::addColumn<QByteArray>("how");
        QTest::newRow("starts") << QByteArray("healthy");
        QTest::newRow("reports a problem") << QByteArray("unhealthy");
        QTest::newRow("exits") << QByteArray("exits");
    }

    // A portable Windows copy: the launcher, app-<version> folders and salvor.ini.
    void updaterPortable()
    {
#if !defined(Q_OS_WIN)
        QSKIP("portable copies with the launcher are for Windows");
#else
        QFETCH(QByteArray, how);
        FakeRelease release;
        const QString root = release.dir.filePath("Salvor");
        QVERIFY(writeFile(root + "/salvor.exe", "the launcher"));
        QVERIFY(writeFile(root + "/app-0.1.0/salvor.exe", "old version"));
        QVERIFY(writeFile(root + "/salvor.ini", ""));
        // The release's zip, as the release workflow makes it, with this program as the
        // new version.
        const QString top = release.dir.filePath("zip/Salvor-0.2.0-windows-x64");
        QVERIFY(writeFile(top + "/salvor.exe", "the launcher"));
        QVERIFY(QDir().mkpath(top + "/app-0.2.0"));
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), top + "/app-0.2.0/salvor.exe"));
        const QString zip = release.dir.filePath("portable.zip");
        QProcess tar;
        tar.start(qEnvironmentVariable("SystemRoot") + "\\System32\\tar.exe",
                  {"-a", "-c", "-f", QDir::toNativeSeparators(zip), "-C",
                   QDir::toNativeSeparators(release.dir.filePath("zip")), "Salvor-0.2.0-windows-x64"});
        QVERIFY(tar.waitForFinished(60000) && tar.exitCode() == 0);
        release.publish("stable", "0.2.0", "windows-x64-portable", "Salvor-0.2.0-windows-x64-portable.zip", readFile(zip));

        UpdaterSetup setup = release.setup("0.1.0");
        setup.kind = QStringLiteral("portable");
        setup.root = root;
        const Pretend pretend(how);
        Updater updater(setup);
        QSignalSpy handedOver(&updater, &Updater::handedOver);
        updater.check();
        QTRY_COMPARE(updater.state(), Updater::Available);
        QVERIFY(updater.canDownload());
        updater.download();
        QTRY_COMPARE(updater.state(), Updater::Ready);
        QVERIFY(QFile::exists(root + "/updates/Salvor-0.2.0-windows-x64-portable.zip"));
        updater.install();
        const QString fresh = root + "/app-0.2.0/salvor.exe";
        if (how == "healthy") {
            QTRY_COMPARE_WITH_TIMEOUT(handedOver.count(), 1, 20000);
            QVERIFY(QFile::exists(fresh));
            QVERIFY(!QFile::exists(root + "/updates/unpacked-0.2.0"));
            // Wait for it to close, so the folder can be removed afterwards. (QTRY_VERIFY
            // checks its expression again after the wait, so it must hold after removing.)
            const auto removed = [&fresh] { return QFile::remove(fresh) || !QFile::exists(fresh); };
            QTRY_VERIFY_WITH_TIMEOUT(removed(), 10000);
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(updater.state(), Updater::Available, 20000);
            QVERIFY(updater.rolledBack());
            QVERIFY2(updater.problem().contains(QStringLiteral("didn't start properly")), qPrintable(updater.problem()));
            QVERIFY(!QFile::exists(fresh));
        }
        QCOMPARE(readFile(root + "/app-0.1.0/salvor.exe"), QByteArray("old version"));
        QCOMPARE(readFile(root + "/salvor.exe"), QByteArray("the launcher"));
#endif
    }

    // The Windows launcher starts the newest app-<version> folder that has a program,
    // passes its command line on, and skips the version that didn't start properly.
    void launcher()
    {
#if !defined(Q_OS_WIN)
        QSKIP("the launcher is for Windows");
#else
        const QTemporaryDir dir(QCoreApplication::applicationDirPath() + QStringLiteral("/launcher-test-XXXXXX"));
        const QString root = dir.filePath("Salvor");
        QVERIFY(QDir().mkpath(root));
        QVERIFY(QFile::copy(QStringLiteral(SALVOR_LAUNCHER_PATH), root + "/salvor.exe"));
        const auto addVersion = [&root](const QString &version) {
            QDir().mkpath(root + "/app-" + version);
            return QFile::copy(QCoreApplication::applicationFilePath(), root + "/app-" + version + "/salvor.exe");
        };
        for (const char *version : {"0.2.0", "0.9.0", "0.10.0-test.9", "0.10.0-test.10"})
            QVERIFY(addVersion(QString::fromLatin1(version)));
        // Not versions it can start: no program, a name that isn't a version, a file.
        QVERIFY(QDir().mkpath(root + "/app-1.0.0"));
        QVERIFY(writeFile(root + "/app-junk/salvor.exe", "not a program"));
        QVERIFY(writeFile(root + "/app-2.0.0", "a file"));
        QVERIFY(writeFile(root + "/salvor.exe.old", "a replaced launcher"));

        const QString report = dir.filePath("report.txt");
        const auto launch = [&root, &report]() -> QStringList {
            QFile::remove(report);
            QProcess launcher;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("SALVOR_LAUNCHER_WAIT"), QStringLiteral("1"));
            launcher.setProcessEnvironment(env);
            launcher.start(root + "/salvor.exe", {"--launched-as", report, "two words", "plain"});
            if (!launcher.waitForFinished(30000) || launcher.exitStatus() != QProcess::NormalExit)
                return {QStringLiteral("the launcher didn't finish")};
            // The program's own exit code comes back through the launcher.
            if (launcher.exitCode() != 7)
                return {QStringLiteral("exit code %1").arg(launcher.exitCode())};
            return QString::fromUtf8(readFile(report)).split(QLatin1Char('\n'));
        };
        const auto ranFrom = [&root](const QString &version) {
            return QStringList{QFileInfo(root + "/app-" + version + "/salvor.exe").canonicalFilePath(), "two words", "plain"};
        };

        QCOMPARE(launch(), ranFrom("0.10.0-test.10"));
        QVERIFY(!QFile::exists(root + "/salvor.exe.old"));
        // Portable copies keep the updater's settings in salvor.ini, as QSettings writes it.
        QVERIFY(writeFile(root + "/salvor.ini", "[updates]\r\nfailedVersions=0.10.0-test.10\r\n"));
        QCOMPARE(launch(), ranFrom("0.10.0-test.9"));
        QVERIFY(writeFile(root + "/salvor.ini", "[updates]\r\nfailedVersions=0.10.0-test.10 0.10.0-test.9\r\n"));
        QCOMPARE(launch(), ranFrom("0.9.0"));
        // A release comes after its own test builds.
        QVERIFY(addVersion("0.10.0"));
        QCOMPARE(launch(), ranFrom("0.10.0"));
        // The failed version is still started when it's the only one left.
        for (const char *version : {"0.2.0", "0.9.0", "0.10.0-test.9", "0.10.0"})
            QVERIFY(QDir(root + "/app-" + QString::fromLatin1(version)).removeRecursively());
        QCOMPARE(launch(), ranFrom("0.10.0-test.10"));
#endif
    }

    void sameDrive()
    {
        // Image files aren't drives.
        QVERIFY(SameDrive::drivesOfSource(QCoreApplication::applicationFilePath()).isEmpty());
        QVERIFY(SameDrive::sourceUnder(QDir::homePath(), {QStringLiteral("card.img")}).isEmpty());
        const QString folder = QCoreApplication::applicationDirPath();
        const QSet<QString> drives = SameDrive::drivesOfFolder(folder);
        if (drives.isEmpty())
            QSKIP("the build folder isn't on a local drive here");
        const QString drive = *drives.begin();
        const QString source = driveSource(drive);
        if (SameDrive::drivesOfSource(source).isEmpty())
            QSKIP("the drive isn't there to name (a container, say)");
        QCOMPARE(SameDrive::drivesOfSource(source), QSet<QString>{drive});
        QCOMPARE(SameDrive::sourceUnder(folder + QStringLiteral("/not/made/yet"), {QStringLiteral("card.img"), source}), source);
    }
};

// As a new version in the hand-over tests: tst_updater --update-pipe <name>, with
// SALVOR_TEST_PRETEND=<how>.
static int pretendNewVersion(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    const QByteArray how = qgetenv("SALVOR_TEST_PRETEND");
    if (how == "exits")
        return 1;
    UpdateHealth health(QString::fromLocal8Bit(argv[2]), QStringLiteral("0.2.0"));
    if (how == "healthy") {
        health.windowShown();
        health.engineReady();
    } else if (how == "unhealthy") {
        health.engineFailed(QStringLiteral("the engine isn't there"));
    }
    // "silent" waits to be stopped, as a new version that hangs would.
    QTimer::singleShot(how == "healthy" ? 2000 : 60000, &app, &QCoreApplication::quit);
    return app.exec();
}

// As a version the launcher starts: tst_updater --launched-as <file> <arguments...>.
static int reportLaunch(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    QStringList lines{QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath()};
    lines += arguments.mid(3);
    return writeFile(arguments.at(2), lines.join(QLatin1Char('\n')).toUtf8()) ? 7 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 3 && qstrcmp(argv[1], "--update-pipe") == 0 && qEnvironmentVariableIsSet("SALVOR_TEST_PRETEND"))
        return pretendNewVersion(argc, argv);
    if (argc >= 3 && qstrcmp(argv[1], "--launched-as") == 0)
        return reportLaunch(argc, argv);
    QCoreApplication app(argc, argv);
    UpdaterTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}

#include "tst_updater.moc"
